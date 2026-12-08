#include "ReadBookYClient.h"

#ifdef ENABLE_READBOOKY

#include <ArduinoJson.h>
#include <HalMemory.h>
#include <HalStorage.h>
#include <HalSystem.h>
#include <Logging.h>
#include <Memory.h>
#include <TrustedTime.h>
#include <WiFi.h>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_netif.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <esp_tls_errors.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <mbedtls/platform.h>
#include <mbedtls/ssl.h>
#include <wolfssl/wolfcrypt/sha256.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "ReadBookYAuth.h"
#include "ReadBookYConfig.h"
#include "ReadBookYDiagnostics.h"
#include "ReadBookYJsonAlloc.h"
#include "ReadBookYLog.h"
#include "ReadBookYStorage.h"
#include "network/WifiPowerSaveGuard.h"

namespace readbooky {

namespace {

constexpr int MAX_HTTPS_REDIRECTS = 4;

std::once_flag gMbedtlsMemOnce;
std::atomic<bool> gMbedtlsPsramEnabled{false};
std::atomic<int> gActiveHttpClients{0};

void* rbyMbedtlsCalloc(const size_t n, const size_t size) {
  const size_t cnt = (n == 0) ? 1U : n;
  const size_t elem = (size == 0) ? 1U : size;
  if (cnt > (SIZE_MAX / elem)) return nullptr;
  void* p = heap_caps_calloc(cnt, elem, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!p) {
    p = heap_caps_calloc(cnt, elem, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  }
  return p;
}

void rbyMbedtlsFree(void* ptr) {
  if (ptr) heap_caps_free(ptr);
}

// Strict C++17 RAII wrapper guaranteeing 1:1 esp_http_client_close + cleanup on every exit path
// and maintaining an atomic live-client count to prove zero handle leaks.
class ScopedHttpClient {
 public:
  explicit ScopedHttpClient(const esp_http_client_config_t& cfg) {
    ReadBookYClient::configureTlsMemory();
    handle_ = esp_http_client_init(&cfg);
    if (handle_) {
      gActiveHttpClients.fetch_add(1, std::memory_order_acq_rel);
    }
  }
  ~ScopedHttpClient() { reset(); }
  ScopedHttpClient(const ScopedHttpClient&) = delete;
  ScopedHttpClient& operator=(const ScopedHttpClient&) = delete;

  void reset() {
    if (handle_) {
      esp_http_client_close(handle_);
      esp_http_client_cleanup(handle_);
      handle_ = nullptr;
      gActiveHttpClients.fetch_sub(1, std::memory_order_acq_rel);
    }
  }

  esp_http_client_handle_t get() const { return handle_; }
  explicit operator bool() const { return handle_ != nullptr; }

 private:
  esp_http_client_handle_t handle_ = nullptr;
};

const char* wlStatusToName(const wl_status_t st) {
  switch (st) {
    case WL_IDLE_STATUS:
      return "WL_IDLE_STATUS";
    case WL_NO_SSID_AVAIL:
      return "WL_NO_SSID_AVAIL";
    case WL_SCAN_COMPLETED:
      return "WL_SCAN_COMPLETED";
    case WL_CONNECTED:
      return "WL_CONNECTED";
    case WL_CONNECT_FAILED:
      return "WL_CONNECT_FAILED";
    case WL_CONNECTION_LOST:
      return "WL_CONNECTION_LOST";
    case WL_DISCONNECTED:
      return "WL_DISCONNECTED";
    case WL_STOPPED:
      return "WL_STOPPED";
    case WL_NO_SHIELD:
      return "WL_NO_SHIELD";
    default:
      return "WL_UNKNOWN";
  }
}

std::string formatIp4(const uint32_t addr) {
  if (addr == 0U) return "";
  const IPAddress ip(addr);
  return std::string(ip.toString().c_str());
}

uint64_t monotonicMs() { return static_cast<uint64_t>(esp_timer_get_time() / 1000LL); }

uint32_t elapsedSinceMs(const uint64_t startMs) {
  const uint64_t now = monotonicMs();
  const uint64_t diff = (now >= startMs) ? (now - startMs) : 0ULL;
  return diff > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(diff);
}

// Writes unmistakable diagnostic lines directly to the always-on ESP-IDF console
// (same transport as ESP_LOGE("HTTP_CLIENT", ...)), avoiding HWCDC TX drops on S3.
void rbyDlLog(const char* fmt, ...) {
  char buf[224];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  esp_rom_printf("%s\n", buf);
}

bool checkPreflightMemoryForTls(const MemoryTelemetry& mem, ReadBookYError& errOut, const std::string& endpoint,
                                const std::string& reqId) {
  const bool psramTls = mem.mbedtlsUsingPsram;
  const bool lowInternal =
      psramTls ? (mem.internalFreeBytes < 16384U || mem.largestInternalBlockBytes < 8192U)
               : (mem.internalFreeBytes < 40960U || mem.largestInternalBlockBytes < 20480U);
  const bool lowPsram = psramTls && (mem.psramFreeBytes < 65536U);
  if (!lowInternal && !lowPsram) return true;

  char detailBuf[128];
  snprintf(detailBuf, sizeof(detailBuf), "Low heap before TLS (int=%uKB maxBlk=%uKB psram=%uKB)",
           static_cast<unsigned>(mem.internalFreeBytes / 1024U),
           static_cast<unsigned>(mem.largestInternalBlockBytes / 1024U),
           static_cast<unsigned>(mem.psramFreeBytes / 1024U));
  errOut = makeError(ErrorCode::TlsAllocFailed, NetStage::TlsSetup, endpoint, reqId, 0, 0, detailBuf, ESP_ERR_NO_MEM, 0,
                     ESP_ERR_MBEDTLS_SSL_SETUP_FAILED, 0);
  errOut.mbedtlsErr = MBEDTLS_ERR_SSL_ALLOC_FAILED;
  errOut.internalFreeBytes = mem.internalFreeBytes;
  errOut.largestInternalBlockBytes = mem.largestInternalBlockBytes;
  errOut.psramFreeBytes = mem.psramFreeBytes;
  errOut.timestampSec = ReadBookYLog::currentTrustedTimeSec();
  errOut.uptimeMs = ReadBookYLog::currentUptimeMs();
  return false;
}

std::string extractOrigin(const std::string& url) {
  const size_t schemeEnd = url.find("://");
  if (schemeEnd == std::string::npos) return "";
  const size_t hostStart = schemeEnd + 3;
  const size_t pathStart = url.find('/', hostStart);
  std::string origin = pathStart == std::string::npos ? url : url.substr(0, pathStart);
  for (char& c : origin) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return origin;
}

std::string extractHost(const std::string& url) {
  const size_t schemeEnd = url.find("://");
  if (schemeEnd == std::string::npos) return "";
  size_t hostStart = schemeEnd + 3;
  const size_t authorityEnd = url.find_first_of("/?#", hostStart);
  std::string authority =
      authorityEnd == std::string::npos ? url.substr(hostStart) : url.substr(hostStart, authorityEnd - hostStart);
  const size_t atPos = authority.rfind('@');
  if (atPos != std::string::npos) {
    authority = authority.substr(atPos + 1);
  }
  const size_t colonPos = authority.find(':');
  if (colonPos != std::string::npos) {
    authority = authority.substr(0, colonPos);
  }
  for (char& c : authority) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return authority;
}

std::string toLowerHex(const uint8_t* bytes, const size_t len) {
  static constexpr char kHexChars[] = "0123456789abcdef";
  std::string out;
  out.resize(len * 2);
  for (size_t i = 0; i < len; ++i) {
    out[i * 2] = kHexChars[(bytes[i] >> 4) & 0x0F];
    out[i * 2 + 1] = kHexChars[bytes[i] & 0x0F];
  }
  return out;
}

struct HeaderCapture {
  std::string location;
  std::string contentRange;
};

esp_err_t captureHeadersEventHandler(esp_http_client_event_t* evt) {
  if (!evt || evt->event_id != HTTP_EVENT_ON_HEADER || !evt->user_data) return ESP_OK;
  auto* cap = static_cast<HeaderCapture*>(evt->user_data);
  if (evt->header_key && evt->header_value) {
    if (strcasecmp(evt->header_key, "Location") == 0) {
      cap->location = evt->header_value;
    } else if (strcasecmp(evt->header_key, "Content-Range") == 0) {
      cap->contentRange = evt->header_value;
    }
  }
  return ESP_OK;
}

// Single source of truth for verified HTTPS esp_http_client configuration shared across
// Firebase Auth (sign-in & refresh), ReadBooky device API, and GCS signed downloads.
// Preserves esp_crt_bundle_attach, SNI, hostname verification, and manual HTTPS-only redirects.
void configureVerifiedHttps(esp_http_client_config_t& cfg, const char* url, const esp_http_client_method_t method,
                            HeaderCapture* headers, const int rxBufSize, const int txBufSize,
                            const uint32_t connectTimeoutMs) {
  cfg = {};
  cfg.url = url;
  cfg.method = method;
  cfg.timeout_ms = static_cast<int>(connectTimeoutMs > 0 ? connectTimeoutMs : HTTP_CONNECT_TLS_TIMEOUT_MS);
  cfg.crt_bundle_attach = esp_crt_bundle_attach;  // Platform CA bundle: chain + SNI + hostname verification
  cfg.skip_cert_common_name_check = false;
  cfg.disable_auto_redirect = true;  // Manually enforce HTTPS-only redirects & Bearer/header origin isolation
  cfg.event_handler = captureHeadersEventHandler;
  cfg.user_data = headers;
  cfg.buffer_size = rxBufSize;
  cfg.buffer_size_tx = txBufSize;
}

void attachReadBookyDiagHeaders(esp_http_client_handle_t client, const std::string& requestId) {
  if (!client) return;
  if (!requestId.empty()) {
    esp_http_client_set_header(client, HEADER_REQUEST_ID, requestId.c_str());
  }
  const std::string devId = READBOOKY_AUTH.deviceId();
  if (!devId.empty()) {
    esp_http_client_set_header(client, HEADER_DEVICE_ID, devId.c_str());
  }
  esp_http_client_set_header(client, HEADER_FIRMWARE_VERSION, READBOOKY_FIRMWARE_VERSION);
  esp_http_client_set_header(client, HEADER_HARDWARE, OTA_DEVICE_ID);
}

HttpErrorKind mapErrorCodeToHttpKind(const ErrorCode code) {
  switch (code) {
    case ErrorCode::WifiDisconnected:
    case ErrorCode::WifiNoIp:
    case ErrorCode::WifiNoInternet:
      return HttpErrorKind::NoWifi;
    case ErrorCode::DnsFailed:
      return HttpErrorKind::DnsFailed;
    case ErrorCode::ClockUntrusted:
    case ErrorCode::NtpSyncFailed:
      return HttpErrorKind::ClockNotSynced;
    case ErrorCode::TlsHandshakeFailed:
    case ErrorCode::TlsCertVerifyFailed:
    case ErrorCode::TlsSetupFailed:
    case ErrorCode::TlsAllocFailed:
      return HttpErrorKind::TlsFailed;
    case ErrorCode::SecurityBlocked:
      return HttpErrorKind::SecurityBlocked;
    case ErrorCode::TcpConnectTimeout:
    case ErrorCode::HttpRequestTimeout:
    case ErrorCode::HttpResponseTimeout:
    case ErrorCode::DownloadTimeout:
      return HttpErrorKind::Timeout;
    case ErrorCode::TcpConnectFailed:
      return HttpErrorKind::ConnectFailed;
    case ErrorCode::ResponseTooLarge:
      return HttpErrorKind::ResponseTooLarge;
    default:
      return HttpErrorKind::TransportOther;
  }
}

void classifyTransportFailure(esp_http_client_handle_t client, const esp_err_t espErr, const NetStage stage,
                              const std::string& endpoint, const std::string& requestId, const uint32_t elapsedMs,
                              const bool isDownload, HttpResponse& res) {
  res.statusCode = 0;  // Never leak -1 as an HTTP status on transport errors
  res.stage = stage;
  res.elapsedMs = elapsedMs;
  res.requestId = requestId;
  res.espErr = static_cast<int>(espErr);
  res.sockErrno = client ? esp_http_client_get_errno(client) : 0;

  int mbedtlsErr = 0;
  int certFlags = 0;
  const esp_err_t lastTls =
      client ? esp_http_client_get_and_clear_last_tls_error(client, &mbedtlsErr, &certFlags) : ESP_OK;
  res.tlsErr = static_cast<int>(lastTls);
  res.mbedtlsErr = mbedtlsErr;
  res.tlsCertFlags = certFlags;

  const WifiLinkSnapshot wifiSnap = ReadBookYClient::captureWifiSnapshot();
  const MemoryTelemetry memNow = ReadBookYClient::captureMemoryTelemetry();

  const bool isTlsSetupErr =
      (lastTls == ESP_ERR_MBEDTLS_SSL_SETUP_FAILED || lastTls == ESP_ERR_MBEDTLS_SSL_CONFIG_DEFAULTS_FAILED ||
       lastTls == ESP_ERR_MBEDTLS_CTR_DRBG_SEED_FAILED || lastTls == ESP_ERR_MBEDTLS_SSL_SET_HOSTNAME_FAILED ||
       lastTls == ESP_ERR_MBEDTLS_SSL_CONF_ALPN_PROTOCOLS_FAILED ||
       lastTls == ESP_ERR_MBEDTLS_SSL_TICKET_SETUP_FAILED);
  const bool isTlsAllocErr =
      (mbedtlsErr == MBEDTLS_ERR_SSL_ALLOC_FAILED || espErr == ESP_ERR_NO_MEM ||
       (lastTls == ESP_ERR_MBEDTLS_SSL_SETUP_FAILED &&
        (mbedtlsErr == MBEDTLS_ERR_SSL_ALLOC_FAILED ||
         (!memNow.mbedtlsUsingPsram && memNow.largestInternalBlockBytes < 20480U))));

  TransportFailureInfo info;
  info.stage = stage;
  info.wifiConnected = isWifiAssociated(wifiSnap);
  info.hasValidIp = hasUsableWifiNetwork(wifiSnap);
  info.isDownload = isDownload;
  info.dnsFailed = (lastTls == ESP_ERR_ESP_TLS_CANNOT_RESOLVE_HOSTNAME);
  info.certVerifyFailed =
      (certFlags != 0 || lastTls == ESP_ERR_MBEDTLS_CERT_PARTLY_OK || lastTls == ESP_ERR_MBEDTLS_X509_CRT_PARSE_FAILED);
  info.tlsAllocFailed = isTlsAllocErr;
  info.tlsSetupFailed = (!info.tlsAllocFailed && isTlsSetupErr);
  info.tlsFailed =
      (!info.certVerifyFailed && !info.tlsAllocFailed && !info.tlsSetupFailed &&
       (lastTls == ESP_ERR_MBEDTLS_SSL_HANDSHAKE_FAILED || lastTls == ESP_ERR_ESP_TLS_SERVER_HANDSHAKE_TIMEOUT ||
        lastTls >= ESP_ERR_MBEDTLS_CERT_PARTLY_OK || mbedtlsErr != 0));
  info.timedOut =
      (lastTls == ESP_ERR_ESP_TLS_CONNECTION_TIMEOUT || lastTls == ESP_ERR_ESP_TLS_SERVER_HANDSHAKE_TIMEOUT ||
       espErr == ESP_ERR_HTTP_READ_TIMEOUT || espErr == ESP_ERR_HTTP_EAGAIN || espErr == ESP_ERR_HTTP_CONNECTING ||
       res.sockErrno == ETIMEDOUT || res.sockErrno == EAGAIN || res.sockErrno == EWOULDBLOCK);
  info.connectFailed = (espErr == ESP_ERR_HTTP_CONNECT || lastTls == ESP_ERR_ESP_TLS_FAILED_CONNECT_TO_HOST ||
                        lastTls == ESP_ERR_ESP_TLS_CANNOT_CREATE_SOCKET || res.sockErrno == ECONNREFUSED ||
                        res.sockErrno == EHOSTUNREACH || res.sockErrno == ENETUNREACH);

  // Refine stage when open() failed specifically at DNS, TLS setup, or TLS handshake.
  NetStage effectiveStage = stage;
  if (info.dnsFailed) {
    effectiveStage = NetStage::Dns;
  } else if (info.tlsAllocFailed || info.tlsSetupFailed) {
    effectiveStage = NetStage::TlsSetup;
  } else if (info.certVerifyFailed || info.tlsFailed) {
    effectiveStage = NetStage::TlsHandshake;
  }
  res.stage = effectiveStage;

  // Handshake timeout should be classified as connect/TLS timeout rather than generic TLS failure.
  if (lastTls == ESP_ERR_ESP_TLS_SERVER_HANDSHAKE_TIMEOUT) {
    info.tlsFailed = false;
    info.timedOut = true;
    res.stage = NetStage::TlsHandshake;
  }

  const ErrorCode code = classifyTransportFailureInfo(info);
  res.errorKind = mapErrorCodeToHttpKind(code);
  res.diagError = makeError(code, res.stage, endpoint, requestId, 0, elapsedMs, "", res.espErr, res.sockErrno,
                            res.tlsErr, res.tlsCertFlags);
  res.diagError.mbedtlsErr = res.mbedtlsErr;
  res.diagError.internalFreeBytes = memNow.internalFreeBytes;
  res.diagError.largestInternalBlockBytes = memNow.largestInternalBlockBytes;
  res.diagError.psramFreeBytes = memNow.psramFreeBytes;
  res.diagError.timestampSec = ReadBookYLog::currentTrustedTimeSec();
  res.diagError.uptimeMs = ReadBookYLog::currentUptimeMs();
  res.error = formatCompactErrorSummary(res.diagError);
}

HttpResponse executeJsonRequest(const esp_http_client_method_t method, const std::string& initialUrl,
                                const std::string& requestBody, const std::string& bearerToken,
                                const HttpRequestOptions& opts) {
  ReadBookYClient::configureTlsMemory();

  HttpResponse res;
  const std::string reqId = isValidRequestId(opts.requestId) ? opts.requestId : generateRequestId('R');
  const std::string safeEndpoint = sanitizeEndpointForLog(initialUrl);
  const bool isApiOrigin = ReadBookYClient::matchesApiOrigin(initialUrl);
  const uint64_t reqStartMs = monotonicMs();

  res.requestId = reqId;
  res.memBefore = ReadBookYClient::captureMemoryTelemetry();

  ReadBookYError readyErr;
  if (!ReadBookYClient::ensureReadyForTls(res.error, &readyErr, reqId, safeEndpoint)) {
    res.elapsedMs = elapsedSinceMs(reqStartMs);
    readyErr.elapsedMs = res.elapsedMs;
    res.stage = readyErr.stage;
    res.errorKind = mapErrorCodeToHttpKind(readyErr.code);
    res.diagError = readyErr;
    res.error = formatCompactErrorSummary(readyErr);
    res.memAfter = ReadBookYClient::captureMemoryTelemetry();
    ReadBookYClient::recordNetworkTelemetry("HTTP_PRECHECK_FAIL", reqId, safeEndpoint, res.stage, "precheck_fail",
                                            &res.diagError);
    READBOOKY_LOG.logError(method == HTTP_METHOD_POST ? "HTTP_POST_PRECHECK" : "HTTP_GET_PRECHECK", res.diagError);
    return res;
  }

  if (!checkPreflightMemoryForTls(res.memBefore, readyErr, safeEndpoint, reqId)) {
    res.elapsedMs = elapsedSinceMs(reqStartMs);
    res.stage = readyErr.stage;
    res.errorKind = HttpErrorKind::TlsFailed;
    res.espErr = readyErr.espErr;
    res.tlsErr = readyErr.tlsErr;
    res.mbedtlsErr = readyErr.mbedtlsErr;
    res.diagError = readyErr;
    res.error = formatCompactErrorSummary(readyErr);
    res.memAfter = ReadBookYClient::captureMemoryTelemetry();
    ReadBookYClient::recordNetworkTelemetry("HTTP_PREFLIGHT_OOM", reqId, safeEndpoint, NetStage::TlsSetup,
                                            "low_heap_preflight", &res.diagError);
    READBOOKY_LOG.logError("HTTP_TLS_OOM", res.diagError);
    if (isApiOrigin) {
      READBOOKY_DIAG.recordServerContact(false, 0, safeEndpoint, res.elapsedMs, reqId);
    }
    return res;
  }

  WifiPowerSaveGuard psGuard;
  const char* methodTag = (method == HTTP_METHOD_POST) ? "HTTP_POST" : "HTTP_GET";
  ReadBookYClient::recordNetworkTelemetry(methodTag, reqId, safeEndpoint, NetStage::TcpConnect, "start");

  std::string currentUrl = initialUrl;
  const std::string initialOrigin = extractOrigin(initialUrl);
  const uint32_t connectTimeoutMs =
      opts.connectTimeoutMs > 0 ? opts.connectTimeoutMs : HTTP_CONNECT_TLS_TIMEOUT_MS;
  const uint32_t responseTimeoutMs =
      opts.responseTimeoutMs > 0 ? opts.responseTimeoutMs : HTTP_API_REQUEST_TIMEOUT_MS;

  for (int redirect = 0; redirect <= MAX_HTTPS_REDIRECTS; ++redirect) {
    if (!ReadBookYClient::isHttpsUrl(currentUrl)) {
      res.elapsedMs = elapsedSinceMs(reqStartMs);
      res.stage = NetStage::TlsHandshake;
      res.errorKind = HttpErrorKind::SecurityBlocked;
      res.diagError = makeError(ErrorCode::SecurityBlocked, NetStage::TlsHandshake, safeEndpoint, reqId, 0,
                                res.elapsedMs, "Blocked non-HTTPS URL");
      res.error = formatCompactErrorSummary(res.diagError);
      res.memAfter = ReadBookYClient::captureMemoryTelemetry();
      LOG_ERR("RBYHTTP", "Refused non-HTTPS URL for host=%s req=%s", extractHost(currentUrl).c_str(), reqId.c_str());
      READBOOKY_LOG.logError("HTTP_BLOCKED", res.diagError);
      return res;
    }

    const std::string reqHost = extractHost(currentUrl);
    const bool sameOriginApi =
        ReadBookYClient::matchesApiOrigin(currentUrl) && extractOrigin(currentUrl) == initialOrigin;
    const bool attachAuth = !bearerToken.empty() && sameOriginApi;

    // Keep HTTP TX/RX buffers tight for JSON requests so internal DRAM stays contiguous.
    const int rxBufSize = 1024;
    const int txBufSize = (attachAuth || sameOriginApi || currentUrl.size() > 512) ? 2048 : 1024;

    bool shouldRedirect = false;
    std::string redirectTarget;
    bool overflow = false;
    bool readErr = false;
    bool earlyTransportFail = false;
    const char* earlyFailEvent = "HTTP_OPEN_FAIL";

    // Stage incoming response bytes in PSRAM while mbedTLS is open so internal DRAM is never
    // fragmented by growing std::string buffers above the active TLS allocation.
    uint8_t* psramStage = nullptr;
    size_t psramStageCap = 0;
    size_t psramStageLen = 0;
    ScopedCleanup freePsramStage{[&psramStage]() {
      if (psramStage) {
        heap_caps_free(psramStage);
        psramStage = nullptr;
      }
    }};

    {
      HeaderCapture headers;
      esp_http_client_config_t cfg;
      configureVerifiedHttps(cfg, currentUrl.c_str(), method, &headers, rxBufSize, txBufSize, connectTimeoutMs);

      ScopedHttpClient scopedClient(cfg);
      if (!scopedClient) {
        res.elapsedMs = elapsedSinceMs(reqStartMs);
        res.stage = NetStage::TlsSetup;
        res.errorKind = HttpErrorKind::TlsFailed;
        res.espErr = ESP_ERR_NO_MEM;
        res.diagError = makeError(ErrorCode::TlsAllocFailed, NetStage::TlsSetup, safeEndpoint, reqId, 0, res.elapsedMs,
                                  "HTTP client init out of memory", ESP_ERR_NO_MEM);
        res.error = formatCompactErrorSummary(res.diagError);
        earlyTransportFail = true;
        earlyFailEvent = "HTTP_INIT_FAIL";
      } else {
        esp_http_client_handle_t client = scopedClient.get();
        esp_http_client_set_header(client, "Accept", "application/json");
        esp_http_client_set_header(client, "User-Agent", "ReadBookY-CrossPoint-X4Pro/" READBOOKY_FIRMWARE_VERSION);
        esp_http_client_set_header(client, "Connection", "close");
        if (!requestBody.empty()) {
          esp_http_client_set_header(client, "Content-Type", "application/json");
        }

        // Send diagnostic headers ONLY to ReadBooky's own API origin (never to third-party hosts).
        if (sameOriginApi) {
          attachReadBookyDiagHeaders(client, reqId);
        }

        // Send Bearer token ONLY to ReadBooky's configured API origin (and never after cross-origin redirects)
        if (attachAuth) {
          std::string authVal;
          authVal.reserve(7 + bearerToken.size());
          authVal.append("Bearer ");
          authVal.append(bearerToken);
          esp_http_client_set_header(client, "Authorization", authVal.c_str());
          volatile uint8_t* p = reinterpret_cast<volatile uint8_t*>(authVal.data());
          for (size_t i = 0; i < authVal.size(); ++i) p[i] = 0;
          std::string().swap(authVal);
        }

        {
          const MemoryTelemetry preMem = ReadBookYClient::captureMemoryTelemetry();
          rbyDlLog("[RBYHTTP] pre-open req=%s host=%s rx=%d tx=%d int=%u maxBlk=%u psram=%u stk=%u cli=%d tlsPsram=%d",
                   reqId.c_str(), reqHost.c_str(), cfg.buffer_size, cfg.buffer_size_tx,
                   static_cast<unsigned>(preMem.internalFreeBytes),
                   static_cast<unsigned>(preMem.largestInternalBlockBytes),
                   static_cast<unsigned>(preMem.psramFreeBytes),
                   static_cast<unsigned>(preMem.stackHighWaterBytes), preMem.activeHttpClients,
                   preMem.mbedtlsUsingPsram ? 1 : 0);
        }

        // Stage 1: TCP connect + TLS setup/handshake + cert verification (connectTimeoutMs)
        const esp_err_t err = esp_http_client_open(client, static_cast<int>(requestBody.size()));
        if (err != ESP_OK) {
          classifyTransportFailure(client, err, NetStage::TcpConnect, safeEndpoint, reqId, elapsedSinceMs(reqStartMs),
                                   /*isDownload=*/false, res);
          LOG_ERR("RBYHTTP", "HTTPS open failed req=%s (%s, errno=%d, tls=0x%x, mbedtls=%s) host=%s", reqId.c_str(),
                  esp_err_to_name(err), res.sockErrno, res.tlsErr, formatHexCode(res.mbedtlsErr, true).c_str(),
                  reqHost.c_str());
          earlyTransportFail = true;
          earlyFailEvent = "HTTP_OPEN_FAIL";
        } else {
          // Switch to request/response timeout after connect + TLS handshake succeeds.
          esp_http_client_set_timeout_ms(client, static_cast<int>(responseTimeoutMs));

          // Stage 2: Send request body
          if (!requestBody.empty()) {
            size_t sent = 0;
            while (sent < requestBody.size()) {
              const int w = esp_http_client_write(client, requestBody.data() + sent,
                                                  static_cast<int>(requestBody.size() - sent));
              if (w <= 0) {
                classifyTransportFailure(client, ESP_ERR_HTTP_WRITE_DATA, NetStage::SendRequest, safeEndpoint, reqId,
                                         elapsedSinceMs(reqStartMs), /*isDownload=*/false, res);
                LOG_ERR("RBYHTTP", "HTTPS write failed req=%s (errno=%d) host=%s", reqId.c_str(), res.sockErrno,
                        reqHost.c_str());
                earlyTransportFail = true;
                earlyFailEvent = "HTTP_WRITE_FAIL";
                break;
              }
              sent += static_cast<size_t>(w);
            }
          }

          if (!earlyTransportFail) {
            // Stage 3: Wait for HTTP response headers
            const int64_t contentLen = esp_http_client_fetch_headers(client);
            const int rawStatus = esp_http_client_get_status_code(client);

            if (contentLen < 0 || rawStatus < 100 || rawStatus >= 600) {
              const esp_err_t hdrErr =
                  (contentLen == -ESP_ERR_HTTP_EAGAIN) ? ESP_ERR_HTTP_EAGAIN : ESP_ERR_HTTP_FETCH_HEADER;
              classifyTransportFailure(client, hdrErr, NetStage::ReadHeaders, safeEndpoint, reqId,
                                       elapsedSinceMs(reqStartMs), /*isDownload=*/false, res);
              if (res.diagError.code == ErrorCode::TransportError && res.elapsedMs + 500U >= responseTimeoutMs) {
                res.errorKind = HttpErrorKind::Timeout;
                res.diagError = makeError(ErrorCode::HttpResponseTimeout, NetStage::ReadHeaders, safeEndpoint, reqId, 0,
                                          res.elapsedMs, "", res.espErr, res.sockErrno, res.tlsErr, res.tlsCertFlags);
                res.diagError.mbedtlsErr = res.mbedtlsErr;
                res.error = formatCompactErrorSummary(res.diagError);
              }
              LOG_ERR("RBYHTTP", "HTTPS header fetch failed req=%s (contentLen=%lld rawStatus=%d errno=%d elapsed=%ums)",
                      reqId.c_str(), static_cast<long long>(contentLen), rawStatus, res.sockErrno, res.elapsedMs);
              earlyTransportFail = true;
              earlyFailEvent = "HTTP_HDR_FAIL";
            } else {
              res.statusCode = rawStatus;

              // Handle HTTPS redirects safely
              if ((res.statusCode == 301 || res.statusCode == 302 || res.statusCode == 303 || res.statusCode == 307 ||
                   res.statusCode == 308) &&
                  !headers.location.empty()) {
                shouldRedirect = true;
                redirectTarget = std::move(headers.location);
              } else if (contentLen > static_cast<int64_t>(MAX_JSON_RESPONSE_BYTES)) {
                res.statusCode = 0;
                res.elapsedMs = elapsedSinceMs(reqStartMs);
                res.stage = NetStage::ReadResponse;
                res.errorKind = HttpErrorKind::ResponseTooLarge;
                res.diagError = makeError(ErrorCode::ResponseTooLarge, NetStage::ReadResponse, safeEndpoint, reqId, 0,
                                          res.elapsedMs);
                res.error = formatCompactErrorSummary(res.diagError);
                earlyTransportFail = true;
                earlyFailEvent = "HTTP_TOO_LARGE";
              } else {
                // Stage 4: Read response body into PSRAM staging buffer
                constexpr size_t kReadChunkBytes = 1024;
                auto psramChunk = HalMemory::allocatePsram(kReadChunkBytes);
                std::unique_ptr<char[]> fallbackChunk;
                char* readBuf = reinterpret_cast<char*>(psramChunk.get());
                if (!readBuf) {
                  fallbackChunk = makeUniqueNoThrow<char[]>(kReadChunkBytes);
                  readBuf = fallbackChunk.get();
                }
                if (!readBuf) {
                  res.statusCode = 0;
                  res.elapsedMs = elapsedSinceMs(reqStartMs);
                  res.stage = NetStage::ReadResponse;
                  res.errorKind = HttpErrorKind::TransportOther;
                  res.espErr = ESP_ERR_NO_MEM;
                  res.diagError = makeError(ErrorCode::TransportError, NetStage::ReadResponse, safeEndpoint, reqId, 0,
                                            res.elapsedMs, "Out of memory reading response", ESP_ERR_NO_MEM);
                  res.error = formatCompactErrorSummary(res.diagError);
                  earlyTransportFail = true;
                  earlyFailEvent = "HTTP_READ_OOM";
                } else {
                  const size_t initialCap =
                      (contentLen > 0 && contentLen <= static_cast<int64_t>(MAX_JSON_RESPONSE_BYTES))
                          ? static_cast<size_t>(contentLen)
                          : 2048U;
                  psramStage = static_cast<uint8_t*>(heap_caps_malloc(initialCap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
                  if (psramStage) {
                    psramStageCap = initialCap;
                  } else {
                    res.body.clear();
                    if (contentLen > 0) res.body.reserve(static_cast<size_t>(contentLen));
                  }

                  while (true) {
                    const int n = esp_http_client_read(client, readBuf, static_cast<int>(kReadChunkBytes));
                    if (n < 0) {
                      readErr = true;
                      classifyTransportFailure(client, ESP_ERR_HTTP_READ_TIMEOUT, NetStage::ReadResponse, safeEndpoint,
                                               reqId, elapsedSinceMs(reqStartMs), /*isDownload=*/false, res);
                      break;
                    }
                    if (n == 0) break;
                    const size_t chunkLen = static_cast<size_t>(n);
                    const size_t currentLen = psramStage ? psramStageLen : res.body.size();
                    if (currentLen + chunkLen > MAX_JSON_RESPONSE_BYTES) {
                      overflow = true;
                      res.elapsedMs = elapsedSinceMs(reqStartMs);
                      res.stage = NetStage::ReadResponse;
                      res.errorKind = HttpErrorKind::ResponseTooLarge;
                      res.diagError = makeError(ErrorCode::ResponseTooLarge, NetStage::ReadResponse, safeEndpoint,
                                                reqId, 0, res.elapsedMs);
                      res.error = formatCompactErrorSummary(res.diagError);
                      break;
                    }
                    if (psramStage) {
                      if (psramStageLen + chunkLen > psramStageCap) {
                        const size_t nextCap = std::min<size_t>(
                            MAX_JSON_RESPONSE_BYTES, std::max<size_t>(psramStageCap * 2U, psramStageLen + chunkLen));
                        auto* grown = static_cast<uint8_t*>(
                            heap_caps_realloc(psramStage, nextCap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
                        if (!grown) {
                          readErr = true;
                          res.elapsedMs = elapsedSinceMs(reqStartMs);
                          res.stage = NetStage::ReadResponse;
                          res.errorKind = HttpErrorKind::TransportOther;
                          res.espErr = ESP_ERR_NO_MEM;
                          res.diagError = makeError(ErrorCode::TransportError, NetStage::ReadResponse, safeEndpoint,
                                                    reqId, 0, res.elapsedMs, "Out of memory buffering response",
                                                    ESP_ERR_NO_MEM);
                          res.error = formatCompactErrorSummary(res.diagError);
                          break;
                        }
                        psramStage = grown;
                        psramStageCap = nextCap;
                      }
                      memcpy(psramStage + psramStageLen, readBuf, chunkLen);
                      psramStageLen += chunkLen;
                    } else {
                      res.body.append(readBuf, chunkLen);
                    }
                  }
                }
              }
            }
          }
        }
        // Deterministically close & destroy esp_http_client + mbedTLS BEFORE any SD log or JSON work!
        scopedClient.reset();
      }
    }

    if (earlyTransportFail) {
      res.memAfter = ReadBookYClient::captureMemoryTelemetry();
      ReadBookYClient::recordNetworkTelemetry(earlyFailEvent, reqId, safeEndpoint, res.stage, "fail", &res.diagError);
      READBOOKY_LOG.logError(earlyFailEvent, res.diagError);
      if (isApiOrigin && res.errorKind != HttpErrorKind::ResponseTooLarge) {
        READBOOKY_DIAG.recordServerContact(false, 0, safeEndpoint, res.elapsedMs, reqId);
      }
      return res;
    }

    if (shouldRedirect) {
      if (!ReadBookYClient::isHttpsUrl(redirectTarget)) {
        res.statusCode = 0;
        res.elapsedMs = elapsedSinceMs(reqStartMs);
        res.stage = NetStage::ReadHeaders;
        res.errorKind = HttpErrorKind::SecurityBlocked;
        res.diagError = makeError(ErrorCode::SecurityBlocked, NetStage::ReadHeaders, safeEndpoint, reqId, 0,
                                  res.elapsedMs, "Blocked HTTPS-to-HTTP redirect (possible captive portal)");
        res.error = formatCompactErrorSummary(res.diagError);
        res.memAfter = ReadBookYClient::captureMemoryTelemetry();
        LOG_ERR("RBYHTTP", "Refused insecure redirect req=%s to host=%s", reqId.c_str(),
                extractHost(redirectTarget).c_str());
        READBOOKY_LOG.logError("HTTP_REDIRECT_BLOCKED", res.diagError);
        if (isApiOrigin) {
          READBOOKY_DIAG.recordServerContact(false, 0, safeEndpoint, res.elapsedMs, reqId);
        }
        return res;
      }
      currentUrl = std::move(redirectTarget);
      continue;
    }

    res.elapsedMs = elapsedSinceMs(reqStartMs);
    res.memAfter = ReadBookYClient::captureMemoryTelemetry();

    if (overflow || readErr) {
      std::string().swap(res.body);
      res.statusCode = 0;
      ReadBookYClient::recordNetworkTelemetry("HTTP_READ_FAIL", reqId, safeEndpoint, res.stage, "read_fail",
                                              &res.diagError);
      READBOOKY_LOG.logError("HTTP_READ_FAIL", res.diagError);
      if (isApiOrigin) {
        READBOOKY_DIAG.recordServerContact(false, 0, safeEndpoint, res.elapsedMs, reqId);
      }
    } else {
      if (psramStage && psramStageLen > 0) {
        res.body.assign(reinterpret_cast<const char*>(psramStage), psramStageLen);
      }
      if (res.ok()) {
        ReadBookYClient::recordNetworkTelemetry("HTTP_OK", reqId, safeEndpoint, NetStage::ReadResponse, "ok");
        READBOOKY_LOG.log(LogSeverity::Info, "HTTP", "HTTP_OK", reqId, safeEndpoint, "ok", res.elapsedMs,
                          res.statusCode);
        if (isApiOrigin) {
          READBOOKY_DIAG.recordServerContact(true, res.statusCode, safeEndpoint, res.elapsedMs, reqId);
        }
      } else {
        res.errorKind = HttpErrorKind::HttpStatus;
        res.stage = NetStage::ReadResponse;
        const ErrorCode httpCode = classifyHttpStatus(res.statusCode, opts.errorContext);
        res.diagError =
            makeError(httpCode, NetStage::ReadResponse, safeEndpoint, reqId, res.statusCode, res.elapsedMs);
        res.diagError.internalFreeBytes = res.memAfter.internalFreeBytes;
        res.diagError.largestInternalBlockBytes = res.memAfter.largestInternalBlockBytes;
        res.diagError.psramFreeBytes = res.memAfter.psramFreeBytes;
        res.diagError.timestampSec = ReadBookYLog::currentTrustedTimeSec();
        res.diagError.uptimeMs = ReadBookYLog::currentUptimeMs();
        res.error = formatCompactErrorSummary(res.diagError);
        ReadBookYClient::recordNetworkTelemetry("HTTP_STATUS_ERR", reqId, safeEndpoint, NetStage::ReadResponse,
                                                "http_" + std::to_string(res.statusCode), &res.diagError);
        READBOOKY_LOG.logError("HTTP_STATUS_ERR", res.diagError);
        if (isApiOrigin) {
          READBOOKY_DIAG.recordServerContact(false, res.statusCode, safeEndpoint, res.elapsedMs, reqId);
        }
      }
    }
    return res;
  }

  res.statusCode = 0;
  res.elapsedMs = elapsedSinceMs(reqStartMs);
  res.stage = NetStage::ReadHeaders;
  res.errorKind = HttpErrorKind::TransportOther;
  res.espErr = ESP_ERR_HTTP_MAX_REDIRECT;
  res.diagError = makeError(ErrorCode::TransportError, NetStage::ReadHeaders, safeEndpoint, reqId, 0, res.elapsedMs,
                            "Too many HTTPS redirects", ESP_ERR_HTTP_MAX_REDIRECT);
  res.error = formatCompactErrorSummary(res.diagError);
  READBOOKY_LOG.logError("HTTP_MAX_REDIRECT", res.diagError);
  return res;
}

bool readPartMeta(const std::string& metaPath, std::string& shaOut, uint64_t& sizeOut) {
  std::string raw;
  if (!ReadBookYStorage::readStringFile(metaPath, 1024, raw)) return false;
  JsonDocument doc;
  if (deserializeJson(doc, raw)) return false;
  shaOut = doc["sha256"] | "";
  sizeOut = doc["expectedSize"] | 0ULL;
  return !shaOut.empty();
}

void writePartMeta(const std::string& metaPath, const std::string& sha256, const uint64_t expectedSize) {
  JsonDocument doc;
  doc["sha256"] = sha256;
  doc["expectedSize"] = expectedSize;
  std::string out;
  serializeJson(doc, out);
  ReadBookYStorage::writeAtomicString(metaPath, out);
}

}  // namespace

void ReadBookYClient::configureTlsMemory() {
  std::call_once(gMbedtlsMemOnce, []() {
    const size_t totalPsram = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
    if (totalPsram > 0) {
      if (mbedtls_platform_set_calloc_free(&rbyMbedtlsCalloc, &rbyMbedtlsFree) == 0) {
        gMbedtlsPsramEnabled.store(true, std::memory_order_release);
        rbyDlLog("[RBYTLS] mbedTLS allocator switched to PSRAM-first (psramTotal=%zu)", totalPsram);
      }
    }
  });
}

bool ReadBookYClient::isMbedtlsPsramEnabled() {
  configureTlsMemory();
  return gMbedtlsPsramEnabled.load(std::memory_order_acquire);
}

int ReadBookYClient::activeHttpClientCount() { return gActiveHttpClients.load(std::memory_order_acquire); }

MemoryTelemetry ReadBookYClient::captureMemoryTelemetry() {
  MemoryTelemetry m;
  m.totalFreeBytes = static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_DEFAULT));
  m.internalFreeBytes = static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  m.largestInternalBlockBytes = static_cast<uint32_t>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
  m.psramFreeBytes = static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  m.stackHighWaterBytes = static_cast<uint32_t>(uxTaskGetStackHighWaterMark(nullptr) * sizeof(StackType_t));
  m.activeHttpClients = activeHttpClientCount();
  m.mbedtlsUsingPsram = gMbedtlsPsramEnabled.load(std::memory_order_acquire);
  return m;
}

WifiLinkSnapshot ReadBookYClient::captureWifiSnapshot() {
  WifiLinkSnapshot snap;
  const wifi_mode_t mode = WiFi.getMode();
  snap.wifiMode = static_cast<int>(mode);
  const wl_status_t st = WiFi.status();
  snap.wifiStatus = static_cast<int>(st);
  snap.wifiStatusName = wlStatusToName(st);

  if (mode != WIFI_MODE_NULL) {
    wifi_ap_record_t apInfo = {};
    if (esp_wifi_sta_get_ap_info(&apInfo) == ESP_OK) {
      snap.espAssociated = true;
      char ssidBuf[33] = {};
      memcpy(ssidBuf, apInfo.ssid, 32);
      ssidBuf[32] = '\0';
      snap.ssid = sanitizeDiagAscii(ssidBuf, 32);
      snap.rssi = apInfo.rssi;
      snap.channel = apInfo.primary;
    }

    esp_netif_t* staNetif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (staNetif) {
      snap.staNetifExists = true;
      snap.staNetifUp = esp_netif_is_netif_up(staNetif);
      esp_netif_ip_info_t ipInfo = {};
      if (esp_netif_get_ip_info(staNetif, &ipInfo) == ESP_OK) {
        if (ipInfo.ip.addr != 0U) {
          snap.hasValidIp = true;
          snap.localIp = formatIp4(ipInfo.ip.addr);
        }
        if (ipInfo.netmask.addr != 0U) {
          snap.subnetMask = formatIp4(ipInfo.netmask.addr);
        }
        if (ipInfo.gw.addr != 0U) {
          snap.hasGateway = true;
          snap.gatewayIp = formatIp4(ipInfo.gw.addr);
        }
      }
      esp_netif_dhcp_status_t dhcpStatus = ESP_NETIF_DHCP_INIT;
      if (esp_netif_dhcpc_get_status(staNetif, &dhcpStatus) == ESP_OK) {
        snap.dhcpBound = snap.hasValidIp && (dhcpStatus == ESP_NETIF_DHCP_STARTED || dhcpStatus == ESP_NETIF_DHCP_STOPPED);
      } else {
        snap.dhcpBound = snap.hasValidIp;
      }
    }
  }

  // Fallback to Arduino WiFi helpers if netif/apInfo left any field empty while connected.
  if (st == WL_CONNECTED) {
    if (snap.ssid.empty()) {
      snap.ssid = sanitizeDiagAscii(std::string(WiFi.SSID().c_str()), 32);
    }
    if (snap.rssi == 0) snap.rssi = WiFi.RSSI();
    if (!snap.hasValidIp) {
      const IPAddress ip = WiFi.localIP();
      if (static_cast<uint32_t>(ip) != 0U) {
        snap.hasValidIp = true;
        snap.localIp = std::string(ip.toString().c_str());
      }
    }
    if (!snap.hasGateway) {
      const IPAddress gw = WiFi.gatewayIP();
      if (static_cast<uint32_t>(gw) != 0U) {
        snap.hasGateway = true;
        snap.gatewayIp = std::string(gw.toString().c_str());
      }
    }
    if (snap.subnetMask.empty()) {
      const IPAddress mask = WiFi.subnetMask();
      if (static_cast<uint32_t>(mask) != 0U) {
        snap.subnetMask = std::string(mask.toString().c_str());
      }
    }
  }

  return snap;
}

bool ReadBookYClient::isWifiReady() {
  const WifiLinkSnapshot snap = captureWifiSnapshot();
  return isWifiAssociated(snap) && hasUsableWifiNetwork(snap);
}

void ReadBookYClient::recordNetworkTelemetry(const char* event, const std::string& requestId,
                                             const std::string& endpoint, const NetStage stage,
                                             const std::string& result, const ReadBookYError* err) {
  const MemoryTelemetry mem = captureMemoryTelemetry();
  const char* taskName = pcTaskGetName(nullptr);
  HalSystem::updateCrashBreadcrumb(READBOOKY_FIRMWARE_VERSION, requestId.c_str(),
                                   (err && err->hasError()) ? err->codeStr.c_str() : "", stageName(stage),
                                   err ? err->espErr : 0, err ? err->tlsErr : 0, mem.internalFreeBytes,
                                   mem.largestInternalBlockBytes, mem.psramFreeBytes, taskName ? taskName : "");

  char memBuf[144];
  snprintf(memBuf, sizeof(memBuf), "res=%s int=%uK blk=%uK psram=%uK tot=%uK stk=%u cli=%d tlsPsram=%d",
           sanitizeDiagAscii(result, 24).c_str(), static_cast<unsigned>(mem.internalFreeBytes / 1024U),
           static_cast<unsigned>(mem.largestInternalBlockBytes / 1024U),
           static_cast<unsigned>(mem.psramFreeBytes / 1024U), static_cast<unsigned>(mem.totalFreeBytes / 1024U),
           static_cast<unsigned>(mem.stackHighWaterBytes), mem.activeHttpClients, mem.mbedtlsUsingPsram ? 1 : 0);
  rbyDlLog("[RBYMEM] %s req=%s ep=%s stage=%s %s", event ? event : "MEM", requestId.c_str(),
           sanitizeEndpointForLog(endpoint).c_str(), stageName(stage), memBuf);
  READBOOKY_LOG.log(LogSeverity::Info, "MEM", event ? event : "MEM", requestId, endpoint, memBuf, 0, 0,
                    (err && err->hasError()) ? err->codeStr : "", stageName(stage), err ? err->espErr : 0, 0,
                    err ? err->tlsErr : 0, err ? err->mbedtlsErr : 0);
}

bool ReadBookYClient::isHttpsUrl(const std::string& url) {
  return url.size() > 8 && strncasecmp(url.c_str(), "https://", 8) == 0;
}

bool ReadBookYClient::matchesApiOrigin(const std::string& url) {
  const std::string apiOrigin = extractOrigin(READBOOKY_API_BASE_URL);
  const std::string urlOrigin = extractOrigin(url);
  return !apiOrigin.empty() && apiOrigin == urlOrigin;
}

bool ReadBookYClient::ensureReadyForTls(std::string& errorOut, ReadBookYError* diagErrOut, const std::string& requestId,
                                        const std::string& endpoint) {
  configureTlsMemory();
  const WifiLinkSnapshot wifiSnap = captureWifiSnapshot();
  if (!isWifiAssociated(wifiSnap)) {
    const std::string detail = (classifyWifiLink(wifiSnap) == WifiLinkState::RadioOff)
                                   ? "Wi-Fi radio is off (connect Wi-Fi first)."
                                   : "Wi-Fi is not associated with an access point.";
    ReadBookYError e = makeError(ErrorCode::WifiDisconnected, NetStage::WifiCheck, endpoint, requestId, 0, 0, detail);
    const MemoryTelemetry mem = captureMemoryTelemetry();
    e.internalFreeBytes = mem.internalFreeBytes;
    e.largestInternalBlockBytes = mem.largestInternalBlockBytes;
    e.psramFreeBytes = mem.psramFreeBytes;
    e.timestampSec = ReadBookYLog::currentTrustedTimeSec();
    e.uptimeMs = ReadBookYLog::currentUptimeMs();
    errorOut = formatCompactErrorSummary(e);
    if (diagErrOut) *diagErrOut = e;
    return false;
  }
  if (!hasUsableWifiNetwork(wifiSnap)) {
    ReadBookYError e = makeError(ErrorCode::WifiNoIp, NetStage::IpCheck, endpoint, requestId, 0, 0,
                                 "Wi-Fi is associated, but no IP address has been assigned.");
    const MemoryTelemetry mem = captureMemoryTelemetry();
    e.internalFreeBytes = mem.internalFreeBytes;
    e.largestInternalBlockBytes = mem.largestInternalBlockBytes;
    e.psramFreeBytes = mem.psramFreeBytes;
    e.timestampSec = ReadBookYLog::currentTrustedTimeSec();
    e.uptimeMs = ReadBookYLog::currentUptimeMs();
    errorOut = formatCompactErrorSummary(e);
    if (diagErrOut) *diagErrOut = e;
    return false;
  }
  if (trustedtime::trustedNow() == 0) {
    const uint64_t t0 = monotonicMs();
    LOG_INF("RBYHTTP", "Syncing clock via SNTP before verified HTTPS");
    READBOOKY_LOG.log(LogSeverity::Info, "TIME", "NTP_SYNC_START", requestId, endpoint);
    if (!trustedtime::syncNow(CLOCK_SYNC_TIMEOUT_MS) || trustedtime::trustedNow() == 0) {
      const uint32_t elapsed = elapsedSinceMs(t0);
      ReadBookYError e = makeError(ErrorCode::NtpSyncFailed, NetStage::ClockSync, endpoint, requestId, 0, elapsed);
      e.timestampSec = 0;
      e.uptimeMs = ReadBookYLog::currentUptimeMs();
      errorOut = formatCompactErrorSummary(e);
      LOG_ERR("RBYHTTP", "%s", errorOut.c_str());
      READBOOKY_LOG.logError("NTP_SYNC_FAIL", e);
      if (diagErrOut) *diagErrOut = e;
      return false;
    }
    READBOOKY_LOG.log(LogSeverity::Info, "TIME", "NTP_SYNC_OK", requestId, endpoint, "trusted", elapsedSinceMs(t0));
  }
  return true;
}

bool ReadBookYClient::probeTls(const std::string& httpsUrl, uint32_t& elapsedMsOut, ReadBookYError& diagErrOut,
                               const std::string& requestId) {
  configureTlsMemory();
  elapsedMsOut = 0;
  diagErrOut = {};
  const std::string reqId = isValidRequestId(requestId) ? requestId : generateRequestId('R');
  const std::string safeEndpoint = sanitizeEndpointForLog(httpsUrl);
  const uint64_t t0 = monotonicMs();

  std::string readyMsg;
  if (!ensureReadyForTls(readyMsg, &diagErrOut, reqId, safeEndpoint)) {
    elapsedMsOut = elapsedSinceMs(t0);
    diagErrOut.elapsedMs = elapsedMsOut;
    return false;
  }
  if (!isHttpsUrl(httpsUrl)) {
    elapsedMsOut = elapsedSinceMs(t0);
    diagErrOut = makeError(ErrorCode::SecurityBlocked, NetStage::TlsHandshake, safeEndpoint, reqId, 0, elapsedMsOut);
    return false;
  }

  const MemoryTelemetry memBefore = captureMemoryTelemetry();
  if (!checkPreflightMemoryForTls(memBefore, diagErrOut, safeEndpoint, reqId)) {
    elapsedMsOut = elapsedSinceMs(t0);
    diagErrOut.elapsedMs = elapsedMsOut;
    recordNetworkTelemetry("TLS_PROBE_OOM", reqId, safeEndpoint, NetStage::TlsSetup, "low_heap", &diagErrOut);
    READBOOKY_LOG.logError("TLS_PROBE_OOM", diagErrOut);
    return false;
  }

  WifiPowerSaveGuard psGuard;
  recordNetworkTelemetry("TLS_PROBE_PRE", reqId, safeEndpoint, NetStage::TlsSetup, "start");

  bool ok = false;
  {
    HeaderCapture headers;
    esp_http_client_config_t cfg;
    configureVerifiedHttps(cfg, httpsUrl.c_str(), HTTP_METHOD_HEAD, &headers, 1024, 1024, HTTP_CONNECT_TLS_TIMEOUT_MS);
    ScopedHttpClient scopedClient(cfg);
    if (!scopedClient) {
      elapsedMsOut = elapsedSinceMs(t0);
      diagErrOut = makeError(ErrorCode::TlsAllocFailed, NetStage::TlsSetup, safeEndpoint, reqId, 0, elapsedMsOut,
                             "Out of memory opening TLS probe", ESP_ERR_NO_MEM);
    } else {
      const esp_err_t err = esp_http_client_open(scopedClient.get(), 0);
      elapsedMsOut = elapsedSinceMs(t0);
      if (err != ESP_OK) {
        HttpResponse tmp;
        classifyTransportFailure(scopedClient.get(), err, NetStage::TlsHandshake, safeEndpoint, reqId, elapsedMsOut,
                                 /*isDownload=*/false, tmp);
        diagErrOut = tmp.diagError;
      } else {
        ok = true;
      }
      scopedClient.reset();
    }
  }

  if (!ok) {
    recordNetworkTelemetry("TLS_PROBE_FAIL", reqId, safeEndpoint, diagErrOut.stage, "fail", &diagErrOut);
    READBOOKY_LOG.logError("TLS_PROBE_FAIL", diagErrOut);
    return false;
  }

  recordNetworkTelemetry("TLS_PROBE_POST", reqId, safeEndpoint, NetStage::TlsHandshake, "ok");
  READBOOKY_LOG.log(LogSeverity::Info, "TLS", "TLS_PROBE_OK", reqId, safeEndpoint, "verified", elapsedMsOut);
  return true;
}

HttpResponse ReadBookYClient::getJson(const std::string& url, const std::string& bearerToken,
                                      const HttpRequestOptions& opts) {
  return executeJsonRequest(HTTP_METHOD_GET, url, "", bearerToken, opts);
}

HttpResponse ReadBookYClient::postJson(const std::string& url, const std::string& jsonBody,
                                       const std::string& bearerToken, const HttpRequestOptions& opts) {
  return executeJsonRequest(HTTP_METHOD_POST, url, jsonBody, bearerToken, opts);
}

bool ReadBookYClient::computeFileSha256(const std::string& path, std::string& hexOut) {
  hexOut.clear();
  HalFile file;
  if (!Storage.openFileForRead("RBYSHA", path, file)) {
    return false;
  }

  auto buf = makeUniqueNoThrow<uint8_t[]>(DOWNLOAD_CHUNK_BYTES);
  if (!buf) {
    file.close();
    return false;
  }

  wc_Sha256 sha;
  if (wc_InitSha256(&sha) != 0) {
    file.close();
    return false;
  }

  while (true) {
    const int n = file.read(buf.get(), DOWNLOAD_CHUNK_BYTES);
    if (n < 0) {
      wc_Sha256Free(&sha);
      file.close();
      return false;
    }
    if (n == 0) break;
    wc_Sha256Update(&sha, buf.get(), static_cast<word32>(n));
  }

  uint8_t digest[WC_SHA256_DIGEST_SIZE] = {};
  wc_Sha256Final(&sha, digest);
  wc_Sha256Free(&sha);
  file.close();

  hexOut = toLowerHex(digest, sizeof(digest));
  return true;
}

bool ReadBookYClient::downloadFileResumable(const std::string& httpsUrl, const std::string& destPath,
                                            const std::string& expectedSha256, const uint64_t expectedSize,
                                            std::string& errorOut, const DownloadProgressCallback& onProgress,
                                            ReadBookYError* diagErrOut, const std::string& requestId) {
  const std::string reqId = isValidRequestId(requestId) ? requestId : generateRequestId('R');
  const std::string safeEndpoint = sanitizeEndpointForLog(httpsUrl);
  const uint64_t dlStartMs = monotonicMs();

  auto failWith = [&](const ReadBookYError& e, const char* logEvent) -> bool {
    ReadBookYError copy = e;
    copy.elapsedMs = elapsedSinceMs(dlStartMs);
    if (copy.timestampSec == 0) copy.timestampSec = ReadBookYLog::currentTrustedTimeSec();
    if (copy.uptimeMs == 0) copy.uptimeMs = ReadBookYLog::currentUptimeMs();
    errorOut = formatCompactErrorSummary(copy);
    if (diagErrOut) *diagErrOut = copy;
    READBOOKY_DIAG.recordError(logEvent, copy);
    return false;
  };

  ReadBookYError readyErr;
  if (!ensureReadyForTls(errorOut, &readyErr, reqId, safeEndpoint)) {
    return failWith(readyErr, "DL_PRECHECK_FAIL");
  }
  if (!isHttpsUrl(httpsUrl)) {
    return failWith(makeError(ErrorCode::SecurityBlocked, NetStage::TlsHandshake, safeEndpoint, reqId, 0, 0,
                              "Blocked non-HTTPS download URL"),
                    "DL_BLOCKED");
  }

  READBOOKY_LOG.log(LogSeverity::Info, "DL", "DL_START", reqId, safeEndpoint,
                    "bytes=" + std::to_string(static_cast<unsigned long long>(expectedSize)));

  std::string lowerExpectedSha = expectedSha256;
  for (char& c : lowerExpectedSha) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

  const std::string partPath = destPath + ".part";
  const std::string metaPath = destPath + ".part.meta";

  uint64_t resumeOffset = 0;
  if (Storage.exists(partPath.c_str())) {
    std::string metaSha;
    uint64_t metaSize = 0;
    if (readPartMeta(metaPath, metaSha, metaSize) && metaSha == lowerExpectedSha &&
        (expectedSize == 0 || metaSize == expectedSize)) {
      HalFile existing;
      if (Storage.openFileForRead("RBYDL", partPath, existing)) {
        const uint64_t sz = existing.fileSize64();
        existing.close();
        if (sz > 0 && (expectedSize == 0 || sz < expectedSize)) {
          resumeOffset = sz;
          LOG_INF("RBYDL", "Resuming partial download at %llu bytes", static_cast<unsigned long long>(resumeOffset));
        } else if (expectedSize > 0 && sz == expectedSize) {
          std::string actualSha;
          if (computeFileSha256(partPath, actualSha) && (lowerExpectedSha.empty() || actualSha == lowerExpectedSha)) {
            if (Storage.replaceFile(partPath.c_str(), destPath.c_str())) {
              Storage.remove(metaPath.c_str());
              if (onProgress) onProgress(expectedSize, expectedSize);
              READBOOKY_LOG.log(LogSeverity::Info, "DL", "DL_RESUMED_COMPLETE", reqId, safeEndpoint, "verified",
                                elapsedSinceMs(dlStartMs));
              return true;
            }
          }
          Storage.remove(partPath.c_str());
          Storage.remove(metaPath.c_str());
        }
      }
    } else {
      Storage.remove(partPath.c_str());
      Storage.remove(metaPath.c_str());
    }
  }

  writePartMeta(metaPath, lowerExpectedSha, expectedSize);

  WifiPowerSaveGuard psGuard;
  std::string currentUrl = httpsUrl;
  for (int redirect = 0; redirect <= MAX_HTTPS_REDIRECTS; ++redirect) {
    if (!isHttpsUrl(currentUrl)) {
      return failWith(makeError(ErrorCode::SecurityBlocked, NetStage::ReadHeaders, safeEndpoint, reqId, 0, 0,
                                "Blocked HTTPS-to-HTTP download redirect"),
                      "DL_REDIRECT_BLOCKED");
    }

    const MemoryTelemetry memBefore = captureMemoryTelemetry();
    ReadBookYError preflightErr;
    if (!checkPreflightMemoryForTls(memBefore, preflightErr, safeEndpoint, reqId)) {
      return failWith(preflightErr, "DL_TLS_OOM");
    }

    constexpr int kDownloadRxBufSize = 2048;
    constexpr int kDownloadTxBufSize = 4096;

    HeaderCapture headers;
    esp_http_client_config_t cfg;
    configureVerifiedHttps(cfg, currentUrl.c_str(), HTTP_METHOD_GET, &headers, kDownloadRxBufSize, kDownloadTxBufSize,
                           HTTP_CONNECT_TLS_TIMEOUT_MS);

    const std::string destHost = extractHost(currentUrl);
    rbyDlLog("[RBY-DL] req=%s host=%s urlLen=%zu resume=%llu int=%u maxBlk=%u psram=%u cli=%d", reqId.c_str(),
             destHost.c_str(), currentUrl.size(), static_cast<unsigned long long>(resumeOffset),
             static_cast<unsigned>(memBefore.internalFreeBytes),
             static_cast<unsigned>(memBefore.largestInternalBlockBytes),
             static_cast<unsigned>(memBefore.psramFreeBytes), memBefore.activeHttpClients);

    bool needRedirect = false;
    std::string nextRedirectUrl;
    bool retryRangeReset = false;
    bool hopFailed = false;
    const char* hopFailEvent = "DL_OPEN_FAIL";
    ReadBookYError hopErr;
    int status = 0;
    uint64_t writtenTotal = 0;
    uint64_t totalExpected = expectedSize;

    {
      ScopedHttpClient scopedClient(cfg);
      if (!scopedClient) {
        hopFailed = true;
        hopFailEvent = "DL_INIT_FAIL";
        hopErr = makeError(ErrorCode::TlsAllocFailed, NetStage::TlsSetup, safeEndpoint, reqId, 0, 0,
                           "HTTP client init failed", ESP_ERR_NO_MEM);
      } else {
        esp_http_client_handle_t client = scopedClient.get();
        // Never send ReadBooky Authorization Bearer token or ReadBooky headers to external GCS/Storage signed URLs!
        esp_http_client_set_header(client, "User-Agent", "ReadBookY-CrossPoint-X4Pro/" READBOOKY_FIRMWARE_VERSION);
        if (resumeOffset > 0) {
          char rangeBuf[64];
          snprintf(rangeBuf, sizeof(rangeBuf), "bytes=%llu-", static_cast<unsigned long long>(resumeOffset));
          esp_http_client_set_header(client, "Range", rangeBuf);
        }

        const esp_err_t openErr = esp_http_client_open(client, 0);
        rbyDlLog("[RBY-DL] req=%s open=%d (%s)", reqId.c_str(), static_cast<int>(openErr), esp_err_to_name(openErr));
        if (openErr != ESP_OK) {
          HttpResponse tmp;
          classifyTransportFailure(client, openErr, NetStage::TcpConnect, safeEndpoint, reqId, elapsedSinceMs(dlStartMs),
                                   /*isDownload=*/true, tmp);
          hopFailed = true;
          hopFailEvent = "DL_OPEN_FAIL";
          hopErr = tmp.diagError;
        } else {
          // Longer inactivity timeout for storage downloads once connected.
          esp_http_client_set_timeout_ms(client, static_cast<int>(HTTP_DOWNLOAD_INACTIVITY_TIMEOUT_MS));

          const int64_t contentLen = esp_http_client_fetch_headers(client);
          status = esp_http_client_get_status_code(client);
          rbyDlLog("[RBY-DL] req=%s status=%d contentLen=%lld", reqId.c_str(), status,
                   static_cast<long long>(contentLen));

          if (contentLen < 0 || status < 100 || status >= 600) {
            HttpResponse tmp;
            const esp_err_t hdrErr =
                (contentLen == -ESP_ERR_HTTP_EAGAIN) ? ESP_ERR_HTTP_EAGAIN : ESP_ERR_HTTP_FETCH_HEADER;
            classifyTransportFailure(client, hdrErr, NetStage::ReadHeaders, safeEndpoint, reqId,
                                     elapsedSinceMs(dlStartMs), /*isDownload=*/true, tmp);
            hopFailed = true;
            hopFailEvent = "DL_HDR_FAIL";
            hopErr = tmp.diagError;
          } else if ((status == 301 || status == 302 || status == 303 || status == 307 || status == 308) &&
                     !headers.location.empty()) {
            needRedirect = true;
            nextRedirectUrl = headers.location;
          } else if (status == 416) {
            retryRangeReset = true;
          } else if (status != 200 && status != 206) {
            hopFailed = true;
            hopFailEvent = "DL_HTTP_ERR";
            hopErr = makeError(classifyHttpStatus(status, ErrorCategory::Download), NetStage::ReadHeaders, safeEndpoint,
                               reqId, status);
          } else {
            const bool appending = (status == 206 && resumeOffset > 0);
            writtenTotal = appending ? resumeOffset : 0;
            totalExpected = expectedSize > 0
                                ? expectedSize
                                : (contentLen > 0 ? (writtenTotal + static_cast<uint64_t>(contentLen)) : 0);

            HalFile outFile = appending ? Storage.open(partPath.c_str(), O_RDWR | O_CREAT | O_APPEND)
                                        : Storage.open(partPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC);
            if (!outFile) {
              hopFailed = true;
              hopFailEvent = "DL_SD_OPEN_FAIL";
              hopErr = makeError(ErrorCode::StorageIoFailed, NetStage::StorageWrite, safeEndpoint, reqId, status, 0,
                                 "Failed to open .part file on SD");
            } else {
              auto psramBuf = HalMemory::allocatePsram(DOWNLOAD_CHUNK_BYTES);
              std::unique_ptr<uint8_t[]> fallbackBuf;
              uint8_t* rawBuf = psramBuf.get();
              if (!rawBuf) {
                fallbackBuf = makeUniqueNoThrow<uint8_t[]>(DOWNLOAD_CHUNK_BYTES);
                rawBuf = fallbackBuf.get();
              }
              if (!rawBuf) {
                outFile.close();
                hopFailed = true;
                hopFailEvent = "DL_OOM";
                hopErr = makeError(ErrorCode::DownloadFailed, NetStage::DownloadStream, safeEndpoint, reqId, status, 0,
                                   "Out of memory during download", ESP_ERR_NO_MEM);
              } else {
                uint64_t lastReported = writtenTotal;
                if (onProgress) onProgress(writtenTotal, totalExpected);

                while (true) {
                  const int n = esp_http_client_read(client, reinterpret_cast<char*>(rawBuf), DOWNLOAD_CHUNK_BYTES);
                  if (n < 0) {
                    HttpResponse tmp;
                    classifyTransportFailure(client, ESP_ERR_HTTP_READ_TIMEOUT, NetStage::DownloadStream, safeEndpoint,
                                             reqId, elapsedSinceMs(dlStartMs), /*isDownload=*/true, tmp);
                    hopErr = tmp.diagError;
                    hopFailed = true;
                    hopFailEvent = "DL_STREAM_FAIL";
                    break;
                  }
                  if (n == 0) break;

                  const size_t w = outFile.write(rawBuf, static_cast<size_t>(n));
                  if (w != static_cast<size_t>(n)) {
                    hopErr = makeError(ErrorCode::StorageIoFailed, NetStage::StorageWrite, safeEndpoint, reqId, status,
                                       elapsedSinceMs(dlStartMs), "SD card write failed");
                    hopFailed = true;
                    hopFailEvent = "DL_STREAM_FAIL";
                    break;
                  }
                  writtenTotal += static_cast<uint64_t>(w);
                  if (onProgress &&
                      (writtenTotal - lastReported >= 32768 || (totalExpected > 0 && writtenTotal >= totalExpected))) {
                    onProgress(writtenTotal, totalExpected);
                    lastReported = writtenTotal;
                  }
                }
                outFile.flush();
                outFile.close();
              }
            }
          }
        }
        scopedClient.reset();
      }
    }

    if (needRedirect) {
      if (!isHttpsUrl(nextRedirectUrl)) {
        return failWith(makeError(ErrorCode::SecurityBlocked, NetStage::ReadHeaders, safeEndpoint, reqId, status, 0,
                                  "Blocked insecure download redirect"),
                        "DL_REDIRECT_BLOCKED");
      }
      currentUrl = std::move(nextRedirectUrl);
      continue;
    }
    if (retryRangeReset) {
      Storage.remove(partPath.c_str());
      resumeOffset = 0;
      continue;
    }
    if (hopFailed) {
      // Keep `.part` and `.part.meta` intact on stream failure so next attempt resumes via HTTP Range!
      return failWith(hopErr, hopFailEvent);
    }

    if (expectedSize > 0 && writtenTotal != expectedSize) {
      return failWith(makeError(ErrorCode::DownloadFailed, NetStage::DownloadStream, safeEndpoint, reqId, status, 0,
                                "Incomplete download (" + std::to_string(writtenTotal) + "/" +
                                    std::to_string(expectedSize) + ")"),
                      "DL_INCOMPLETE");
    }

    if (!lowerExpectedSha.empty()) {
      std::string actualSha;
      if (!computeFileSha256(partPath, actualSha)) {
        return failWith(makeError(ErrorCode::StorageIoFailed, NetStage::VerifyIntegrity, safeEndpoint, reqId, status, 0,
                                  "Failed computing SHA-256"),
                        "DL_SHA_IO_FAIL");
      }
      if (actualSha != lowerExpectedSha) {
        LOG_ERR("RBYDL", "SHA-256 mismatch: expected %s, got %s", lowerExpectedSha.c_str(), actualSha.c_str());
        Storage.remove(partPath.c_str());
        Storage.remove(metaPath.c_str());
        return failWith(makeError(ErrorCode::DownloadIntegrityFailed, NetStage::VerifyIntegrity, safeEndpoint, reqId,
                                  status),
                        "DL_SHA_MISMATCH");
      }
    }

    if (!Storage.replaceFile(partPath.c_str(), destPath.c_str())) {
      return failWith(makeError(ErrorCode::StorageIoFailed, NetStage::StorageWrite, safeEndpoint, reqId, status, 0,
                                "Failed finalizing downloaded file"),
                      "DL_FINALIZE_FAIL");
    }
    Storage.remove(metaPath.c_str());
    if (onProgress) onProgress(writtenTotal, totalExpected > 0 ? totalExpected : writtenTotal);
    READBOOKY_LOG.log(LogSeverity::Info, "DL", "DL_OK", reqId, safeEndpoint,
                      "bytes=" + std::to_string(static_cast<unsigned long long>(writtenTotal)),
                      elapsedSinceMs(dlStartMs), status);
    return true;
  }

  return failWith(makeError(ErrorCode::DownloadFailed, NetStage::ReadHeaders, safeEndpoint, reqId, 0, 0,
                            "Too many download redirects", ESP_ERR_HTTP_MAX_REDIRECT),
                  "DL_MAX_REDIRECT");
}

}  // namespace readbooky

#endif  // ENABLE_READBOOKY
