#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include "ReadBookYConfig.h"
#include "ReadBookYErrors.h"

namespace readbooky {

enum class HttpErrorKind : uint8_t {
  None = 0,
  HttpStatus,        // Real HTTP status (100..599) returned by server
  ConnectFailed,     // TCP/socket connect failure (e.g. ESP_ERR_HTTP_CONNECT)
  Timeout,           // Connection, header, or read timeout
  DnsFailed,         // Hostname DNS resolution failure
  TlsFailed,         // TLS handshake or certificate verification failure
  NoWifi,            // Wi-Fi disconnected or no IP
  ClockNotSynced,    // Wall clock not synced for TLS verification
  TransportOther,    // Write/read/peer-close/init failure before a valid HTTP response
  SecurityBlocked,   // Non-HTTPS URL or HTTPS->HTTP downgrade blocked
  ResponseTooLarge,  // Response exceeded safety cap
};

struct HttpRequestOptions {
  std::string requestId;  // Auto-generated (e.g. "R7K2M9") when empty
  uint32_t connectTimeoutMs = HTTP_CONNECT_TLS_TIMEOUT_MS;
  uint32_t responseTimeoutMs = HTTP_API_REQUEST_TIMEOUT_MS;
  ErrorCategory errorContext = ErrorCategory::Network;
};

struct HttpResponse {
  int statusCode = 0;  // Strictly 0 on transport failures (never -1); 100..599 only on real HTTP responses
  HttpErrorKind errorKind = HttpErrorKind::None;
  NetStage stage = NetStage::None;
  std::string requestId;
  uint32_t elapsedMs = 0;
  int espErr = 0;        // ESP-IDF esp_err_t code (0 == ESP_OK)
  int sockErrno = 0;     // Socket errno when available
  int tlsErr = 0;        // ESP-TLS error code (e.g. 0x8017 = ESP_ERR_MBEDTLS_SSL_SETUP_FAILED)
  int mbedtlsErr = 0;    // Underlying mbedTLS error code (e.g. -0x7F00 = MBEDTLS_ERR_SSL_ALLOC_FAILED)
  int tlsCertFlags = 0;  // Certificate verification flags when available
  MemoryTelemetry memBefore;
  MemoryTelemetry memAfter;
  std::string body;
  std::string error;
  ReadBookYError diagError;

  bool ok() const { return errorKind == HttpErrorKind::None && statusCode >= 200 && statusCode < 300; }
  bool isHttpResponse() const { return statusCode >= 100 && statusCode < 600; }
  bool isTransportFailure() const {
    return errorKind == HttpErrorKind::ConnectFailed || errorKind == HttpErrorKind::Timeout ||
           errorKind == HttpErrorKind::DnsFailed || errorKind == HttpErrorKind::TlsFailed ||
           errorKind == HttpErrorKind::NoWifi || errorKind == HttpErrorKind::TransportOther;
  }
};

using DownloadProgressCallback = std::function<void(uint64_t downloadedBytes, uint64_t totalBytes)>;

// Verified-HTTPS-only HTTP client for ReadBookY on XTEINK X4 Pro.
// Security invariants:
//  - Uses ESP-IDF `esp_http_client` with the platform CA bundle (`esp_crt_bundle_attach`).
//  - Verifies certificate chain, SNI, and hostname on every connection.
//  - Enforces a valid wall clock via `trustedtime` before TLS handshakes (fails closed).
//  - Rejects any non-HTTPS URL and any HTTPS -> HTTP redirect downgrade.
//  - Isolates `Authorization: Bearer <idToken>` and ReadBookY diagnostic headers strictly to
//    the ReadBookY API origin (`readbooky.social`).
class ReadBookYClient {
 public:
  // Routes mbedTLS allocations to Octal PSRAM first (falling back to internal DRAM) on ESP32-S3
  // so 16 KB+ TLS I/O buffers do not fail with ESP_ERR_MBEDTLS_SSL_SETUP_FAILED (0x8017) under
  // internal DRAM fragmentation. Safe to call repeatedly (idempotent std::call_once).
  static void configureTlsMemory();
  static bool isMbedtlsPsramEnabled();

  // Live resource & ground-truth Wi-Fi interface inspection.
  static MemoryTelemetry captureMemoryTelemetry();
  static int activeHttpClientCount();
  static WifiLinkSnapshot captureWifiSnapshot();
  static bool isWifiReady();

  // Records pre-crash diagnostic breadcrumb and serial/SD heap telemetry around network stages.
  static void recordNetworkTelemetry(const char* event, const std::string& requestId, const std::string& endpoint,
                                     NetStage stage, const std::string& result, const ReadBookYError* err = nullptr);

  // Verifies Wi-Fi connectivity, usable IP address, and trustworthy system clock for TLS verification.
  static bool ensureReadyForTls(std::string& errorOut, ReadBookYError* diagErrOut = nullptr,
                                const std::string& requestId = "", const std::string& endpoint = "");

  static bool isHttpsUrl(const std::string& url);
  static bool matchesApiOrigin(const std::string& url);

  // Tests verified TCP + TLS handshake + certificate validation to an HTTPS URL without sending auth or body.
  static bool probeTls(const std::string& httpsUrl, uint32_t& elapsedMsOut, ReadBookYError& diagErrOut,
                       const std::string& requestId = "");

  static HttpResponse getJson(const std::string& url, const std::string& bearerToken = "",
                              const HttpRequestOptions& opts = {});
  static HttpResponse postJson(const std::string& url, const std::string& jsonBody,
                               const std::string& bearerToken = "", const HttpRequestOptions& opts = {});

  // Streams a verified HTTPS file to `<destPath>.part` with HTTP `Range` resume when a matching
  // `.part` + `.part.meta` exists, verifies full streaming SHA-256 against `expectedSha256`,
  // and commits atomically via `Storage.replaceFile()`.
  static bool downloadFileResumable(const std::string& httpsUrl, const std::string& destPath,
                                    const std::string& expectedSha256, uint64_t expectedSize,
                                    std::string& errorOut, const DownloadProgressCallback& onProgress = nullptr,
                                    ReadBookYError* diagErrOut = nullptr, const std::string& requestId = "");

  // Computes lowercase hex SHA-256 of an SD file using streaming reads.
  static bool computeFileSha256(const std::string& path, std::string& hexOut);
};

}  // namespace readbooky
