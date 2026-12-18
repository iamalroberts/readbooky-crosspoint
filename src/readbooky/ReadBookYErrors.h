#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace readbooky {

enum class ErrorCategory : uint8_t {
  None = 0,
  Wifi,
  Dns,
  Clock,
  Tls,
  Auth,
  Network,
  Sync,
  Download,
  Page,
  Ota,
  Notifications,
};

enum class NetStage : uint8_t {
  None = 0,
  WifiCheck,
  IpCheck,
  Dns,
  ClockSync,
  TcpConnect,
  TlsSetup,
  TlsHandshake,
  SendRequest,
  ReadHeaders,
  ReadResponse,
  ParseResponse,
  AuthRefresh,
  SyncApply,
  DownloadStream,
  StorageWrite,
  VerifyIntegrity,
};

// Centralized ReadBookY support error taxonomy.
// Stable codes are mapped strictly via errorDescriptor() (never scattered as literals).
enum class ErrorCode : uint16_t {
  None = 0,

  // Wi-Fi & IP (RBY-WIFI-1xx)
  WifiDisconnected = 101,
  WifiNoIp = 102,
  WifiNoInternet = 103,

  // DNS (RBY-DNS-11x)
  DnsFailed = 110,

  // Clock / NTP (RBY-TIME-11x)
  ClockUntrusted = 115,
  NtpSyncFailed = 116,

  // TLS & Transport Security (RBY-TLS-12x)
  TlsHandshakeFailed = 120,
  TlsCertVerifyFailed = 121,
  SecurityBlocked = 122,
  TlsSetupFailed = 123,
  TlsAllocFailed = 124,

  // Firebase Auth & Session (RBY-AUTH-13x)
  AuthNotSignedIn = 130,
  AuthSignInFailed = 131,
  AuthRefreshFailed = 132,
  AuthRateLimited = 133,

  // Network & HTTP (RBY-NET-2xx)
  TcpConnectTimeout = 201,
  TcpConnectFailed = 202,
  HttpRequestTimeout = 203,
  HttpResponseTimeout = 204,
  Http400 = 210,
  Http401 = 211,
  Http403 = 212,
  Http404 = 213,
  Http408 = 214,
  Http429 = 215,
  Http5xx = 216,
  InvalidServerResponse = 220,
  ResponseTooLarge = 221,
  TransportError = 229,

  // Sync Engine (RBY-SYNC-3xx)
  SyncPayloadRejected = 301,
  SyncPartialReject = 302,
  SyncFailed = 303,

  // Downloads & Storage (RBY-DL-4xx)
  DownloadFailed = 401,
  DownloadTimeout = 402,
  DownloadIntegrityFailed = 403,
  StorageIoFailed = 404,

  // Page & OTA (RBY-PAGE-5xx / RBY-OTA-6xx)
  PageApiFailed = 501,
  OtaApiFailed = 601,

  // Notifications (RBY-NOTIF-7xx)
  NotifFetchFailed = 701,
  NotifReadSyncFailed = 702,
  NotifParseFailed = 703,
  NotifCacheCorrupt = 704,
};

struct ErrorDescriptor {
  ErrorCode code;
  const char* codeStr;
  ErrorCategory category;
  const char* shortSummary;
  const char* defaultTitle;
  const char* defaultExplanation;
  bool retryable;
  bool localDataSafe;
};

struct ReadBookYError {
  ErrorCode code = ErrorCode::None;
  ErrorCategory category = ErrorCategory::None;
  NetStage stage = NetStage::None;
  std::string codeStr;
  std::string title;
  std::string detail;
  std::string endpoint;
  std::string requestId;
  int httpStatus = 0;
  int espErr = 0;
  int sockErrno = 0;
  int tlsErr = 0;        // ESP-TLS error code (e.g. 0x8017 = ESP_ERR_MBEDTLS_SSL_SETUP_FAILED)
  int mbedtlsErr = 0;    // Underlying mbedTLS error code (e.g. -0x7F00 = MBEDTLS_ERR_SSL_ALLOC_FAILED)
  int tlsCertFlags = 0;
  uint32_t elapsedMs = 0;
  uint32_t internalFreeBytes = 0;
  uint32_t largestInternalBlockBytes = 0;
  uint32_t psramFreeBytes = 0;
  int64_t timestampSec = 0;  // 0 if device clock is untrusted
  uint64_t uptimeMs = 0;
  bool retryable = true;
  bool localDataSafe = true;

  bool hasError() const { return code != ErrorCode::None; }
  bool needsSignIn() const {
    return code == ErrorCode::AuthNotSignedIn || code == ErrorCode::AuthRefreshFailed || code == ErrorCode::Http401;
  }
  bool suggestsConnectionTest() const {
    return category == ErrorCategory::Wifi || category == ErrorCategory::Dns || category == ErrorCategory::Clock ||
           category == ErrorCategory::Tls;
  }
};

struct UserErrorPopup {
  std::string title;
  std::string body;
  std::string primaryAction;    // e.g. "Try Again" or "Sign In"
  std::string secondaryAction;  // e.g. "Diagnostics" or "Connection Test"
  bool showSignIn = false;
  bool showConnectionTest = false;
};

// Centralized lookup table
const ErrorDescriptor& errorDescriptor(ErrorCode code);
ErrorCode parseErrorCodeString(const std::string& codeStr);
const char* categoryName(ErrorCategory cat);
const char* stageName(NetStage stage);

// Construct a fully populated error record from an ErrorCode
ReadBookYError makeError(ErrorCode code, NetStage stage = NetStage::None, const std::string& endpoint = "",
                         const std::string& requestId = "", int httpStatus = 0, uint32_t elapsedMs = 0,
                         const std::string& detailOverride = "", int espErr = 0, int sockErrno = 0, int tlsErr = 0,
                         int tlsCertFlags = 0);

// Pure transport & HTTP classifiers (shared by ESP32 client and native unit tests)
ErrorCode classifyHttpStatus(int statusCode, ErrorCategory context = ErrorCategory::Network);

// Platform-neutral transport flags so ESP-IDF error mapping is cleanly testable off-device.
struct TransportFailureInfo {
  NetStage stage = NetStage::None;
  bool wifiConnected = true;
  bool hasValidIp = true;
  bool dnsFailed = false;
  bool timedOut = false;
  bool certVerifyFailed = false;
  bool tlsSetupFailed = false;
  bool tlsAllocFailed = false;
  bool lowInternalMemory = false;
  bool tlsFailed = false;
  bool connectFailed = false;
  bool securityBlocked = false;
  bool responseTooLarge = false;
  bool isDownload = false;
};

ErrorCode classifyTransportFailureInfo(const TransportFailureInfo& info);

// Ground-truth Wi-Fi interface inspection (never relies solely on Arduino WiFi.status()).
enum class WifiLinkState : uint8_t {
  RadioOff = 0,
  NotAssociated,
  AssociatedNoIp,
  AssociatedNoGateway,
  ConnectedWithGateway,
};

struct WifiLinkSnapshot {
  int wifiMode = 0;          // 0=OFF, 1=STA, 2=AP, 3=AP+STA
  int wifiStatus = 0;        // Arduino wl_status_t
  std::string wifiStatusName;
  bool staNetifExists = false;
  bool staNetifUp = false;
  bool espAssociated = false;  // esp_wifi_sta_get_ap_info == ESP_OK
  bool dhcpBound = false;
  std::string ssid;            // Local display/diagnostic log only; NEVER sent to backend
  int rssi = 0;
  int channel = 0;
  std::string localIp;
  std::string subnetMask;
  std::string gatewayIp;
  bool hasValidIp = false;
  bool hasGateway = false;
};

WifiLinkState classifyWifiLink(const WifiLinkSnapshot& snap);
bool isWifiAssociated(const WifiLinkSnapshot& snap);
bool hasUsableWifiNetwork(const WifiLinkSnapshot& snap);
const char* wifiLinkStateName(WifiLinkState state);
std::string formatWifiDiagnosticLogLine(const WifiLinkSnapshot& snap);

// Memory & resource snapshot captured around every ReadBookY HTTPS operation.
struct MemoryTelemetry {
  uint32_t totalFreeBytes = 0;
  uint32_t internalFreeBytes = 0;
  uint32_t largestInternalBlockBytes = 0;
  uint32_t psramFreeBytes = 0;
  uint32_t stackHighWaterBytes = 0;
  int activeHttpClients = 0;
  bool mbedtlsUsingPsram = false;
};

std::string formatKbShort(uint32_t bytes);
std::string formatHexCode(int code, bool signedHex = false);

// Pure crash summary formatter used by CrashActivity and unit tests.
struct CrashSummaryInput {
  std::string firmwareVersion;
  std::string resetReason;
  std::string panicMessage;
  int core = -1;
  uint32_t pc = 0;
  std::string taskName;
  uint32_t internalFreeBytes = 0;
  uint32_t largestInternalBlockBytes = 0;
  uint32_t psramFreeBytes = 0;
  std::string lastRequestId;
  std::string lastErrorCode;
  std::string lastStage;
  int lastEspErr = 0;
  int lastTlsErr = 0;
  uint32_t backtracePcs[6] = {};
  size_t backtraceCount = 0;
};

std::string formatCrashSummaryForScreen(const CrashSummaryInput& input);

// Formats a concise, plain-ASCII e-ink friendly error dialog with reassurance & error/request codes.
UserErrorPopup formatUserErrorPopup(const ReadBookYError& err, const char* contextAction, bool wifiConnected);

// Short summary string for legacy `std::string& errorOut` callers: e.g. "Response timeout (RBY-NET-204, Req R7K2M9)".
std::string formatCompactErrorSummary(const ReadBookYError& err);

// Generates an unambiguous 6-char uppercase ID (e.g. "R7K2M9" or "T7K3M2") without depending on wall clock.
// Alphabet excludes 0/O/1/I for clean phone-photo readability on e-ink.
std::string generateShortIdFromRandom(uint32_t randomValue, char prefix = 'R');
std::string generateRequestId(char prefix = 'R');
bool isValidRequestId(const std::string& id);

// Privacy & ASCII safety helpers
std::string sanitizeDiagAscii(const std::string& raw, size_t maxChars = 0);
std::string sanitizeEndpointForLog(const std::string& urlOrPath);
std::string redactSensitiveText(const std::string& raw);

}  // namespace readbooky
