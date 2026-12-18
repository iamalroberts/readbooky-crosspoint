#include "ReadBookYErrors.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>

#if defined(ESP_PLATFORM)
#include <esp_random.h>
#endif

namespace readbooky {

namespace {

// Unambiguous uppercase base32 alphabet (omits 0, O, 1, I) for photographing on e-ink screens.
constexpr char kIdAlphabet[] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";
constexpr size_t kIdAlphabetLen = sizeof(kIdAlphabet) - 1;

std::atomic<uint32_t> g_fallbackSeq{0x5A3C91E7U};

const ErrorDescriptor kDescriptors[] = {
    {ErrorCode::None, "", ErrorCategory::None, "OK", "OK", "", false, true},

    // Wi-Fi & IP
    {ErrorCode::WifiDisconnected, "RBY-WIFI-101", ErrorCategory::Wifi, "Wi-Fi disconnected", "Wi-Fi is disconnected",
     "Your X4 Pro is not connected to Wi-Fi.", true, true},
    {ErrorCode::WifiNoIp, "RBY-WIFI-102", ErrorCategory::Wifi, "No IP address", "Wi-Fi has no IP address",
     "Wi-Fi is associated, but your router did not assign an IP address.", true, true},
    {ErrorCode::WifiNoInternet, "RBY-WIFI-103", ErrorCategory::Wifi, "No internet connection", "No internet connection",
     "Your X4 Pro is connected to Wi-Fi, but ReadBooky couldn't reach the internet.", true, true},

    // DNS
    {ErrorCode::DnsFailed, "RBY-DNS-110", ErrorCategory::Dns, "DNS lookup failed", "Could not find ReadBooky server",
     "Your Wi-Fi network could not look up readbooky.social (DNS failure or captive portal).", true, true},

    // Clock / NTP
    {ErrorCode::ClockUntrusted, "RBY-TIME-115", ErrorCategory::Clock, "Clock not trusted", "Device clock is not set",
     "Secure HTTPS requires a valid clock, and the device time could not be verified.", true, true},
    {ErrorCode::NtpSyncFailed, "RBY-TIME-116", ErrorCategory::Clock, "Clock sync failed", "Could not sync device clock",
     "Automatic time sync (NTP) failed on this Wi-Fi network.", true, true},

    // TLS
    {ErrorCode::TlsHandshakeFailed, "RBY-TLS-120", ErrorCategory::Tls, "TLS handshake failed",
     "Secure connection failed", "Could not complete a secure HTTPS handshake with ReadBooky.", true, true},
    {ErrorCode::TlsCertVerifyFailed, "RBY-TLS-121", ErrorCategory::Tls, "TLS certificate error",
     "Security check failed", "The server certificate could not be verified. Check device clock or captive portal.",
     false, true},
    {ErrorCode::SecurityBlocked, "RBY-TLS-122", ErrorCategory::Tls, "Insecure URL blocked",
     "Insecure connection blocked", "This network tried to redirect ReadBooky to an unencrypted page (captive portal).",
     false, true},
    {ErrorCode::TlsSetupFailed, "RBY-TLS-123", ErrorCategory::Tls, "TLS setup failed",
     "Secure connection setup failed",
     "The device could not initialize the TLS security context before connecting.", true, true},
    {ErrorCode::TlsAllocFailed, "RBY-TLS-124", ErrorCategory::Tls, "TLS memory allocation failed",
     "Low memory for secure connection",
     "Not enough contiguous memory to set up a secure HTTPS session right now.", true, true},

    // Auth
    {ErrorCode::AuthNotSignedIn, "RBY-AUTH-130", ErrorCategory::Auth, "Not signed in", "Sign in to ReadBooky",
     "You are not signed in to a ReadBooky account on this device.", false, true},
    {ErrorCode::AuthSignInFailed, "RBY-AUTH-131", ErrorCategory::Auth, "Sign-in failed", "Could not sign in",
     "Check your ReadBooky email and password and try again.", false, true},
    {ErrorCode::AuthRefreshFailed, "RBY-AUTH-132", ErrorCategory::Auth, "Session refresh failed",
     "ReadBooky needs you to sign in again", "Your saved login could not be refreshed.", false, true},
    {ErrorCode::AuthRateLimited, "RBY-AUTH-133", ErrorCategory::Auth, "Too many sign-in attempts",
     "Too many sign-in attempts", "Firebase temporarily limited sign-in attempts. Wait a few minutes and try again.",
     true, true},

    // Network / HTTP
    {ErrorCode::TcpConnectTimeout, "RBY-NET-201", ErrorCategory::Network, "Connect timeout",
     "Could not connect to ReadBooky", "Connecting to the server timed out before a connection opened.", true, true},
    {ErrorCode::TcpConnectFailed, "RBY-NET-202", ErrorCategory::Network, "Connection failed",
     "Could not reach ReadBooky", "The server connection could not be established on this network.", true, true},
    {ErrorCode::HttpRequestTimeout, "RBY-NET-203", ErrorCategory::Network, "Request send timeout",
     "Sending data timed out", "Uploading your request timed out before it finished sending.", true, true},
    {ErrorCode::HttpResponseTimeout, "RBY-NET-204", ErrorCategory::Network, "Response timeout",
     "ReadBooky couldn't finish in time", "The server did not respond before the timeout.", true, true},
    {ErrorCode::Http400, "RBY-NET-210", ErrorCategory::Network, "Bad request (HTTP 400)", "Request was rejected",
     "The server could not process this request (HTTP 400).", false, true},
    {ErrorCode::Http401, "RBY-NET-211", ErrorCategory::Auth, "Unauthorized (HTTP 401)",
     "ReadBooky needs you to sign in again", "The server rejected your session credentials (HTTP 401).", false, true},
    {ErrorCode::Http403, "RBY-NET-212", ErrorCategory::Auth, "Access denied (HTTP 403)", "Access denied",
     "Your account does not have permission for this item (HTTP 403).", false, true},
    {ErrorCode::Http404, "RBY-NET-213", ErrorCategory::Network, "Not found (HTTP 404)", "Item not found on server",
     "The requested book or resource was not found on ReadBooky (HTTP 404).", false, true},
    {ErrorCode::Http408, "RBY-NET-214", ErrorCategory::Network, "Server timeout (HTTP 408)", "Server request timed out",
     "The server closed the request after waiting too long (HTTP 408).", true, true},
    {ErrorCode::Http429, "RBY-NET-215", ErrorCategory::Network, "Rate limited (HTTP 429)", "Too many requests",
     "ReadBooky is temporarily busy. Please wait a moment and try again (HTTP 429).", true, true},
    {ErrorCode::Http5xx, "RBY-NET-216", ErrorCategory::Network, "Server error (HTTP 5xx)",
     "ReadBooky server is having trouble", "The ReadBooky server returned an error. Try again shortly.", true, true},
    {ErrorCode::InvalidServerResponse, "RBY-NET-220", ErrorCategory::Network, "Invalid server response",
     "Unexpected server response", "The device received a malformed response (possibly a Wi-Fi login page).", true,
     true},
    {ErrorCode::ResponseTooLarge, "RBY-NET-221", ErrorCategory::Network, "Response too large",
     "Server response too large", "The server response exceeded the device memory safety limit.", false, true},
    {ErrorCode::TransportError, "RBY-NET-229", ErrorCategory::Network, "Network interrupted",
     "Network connection interrupted", "The connection dropped before the request finished.", true, true},

    // Sync
    {ErrorCode::SyncPayloadRejected, "RBY-SYNC-301", ErrorCategory::Sync, "Sync payload rejected",
     "Sync request rejected", "The server rejected the sync request payload.", false, true},
    {ErrorCode::SyncPartialReject, "RBY-SYNC-302", ErrorCategory::Sync, "Some sync items rejected",
     "Some changes could not sync", "Other changes synced, but one or more items were rejected by the server.", false,
     true},
    {ErrorCode::SyncFailed, "RBY-SYNC-303", ErrorCategory::Sync, "Sync failed", "ReadBooky couldn't finish syncing",
     "Sync did not complete.", true, true},

    // Download & Storage
    {ErrorCode::DownloadFailed, "RBY-DL-401", ErrorCategory::Download, "Download failed", "Book download failed",
     "Could not complete the file download. Partial progress is kept to resume.", true, true},
    {ErrorCode::DownloadTimeout, "RBY-DL-402", ErrorCategory::Download, "Download timed out", "Download timed out",
     "The download stalled before finishing. Try again to resume where it left off.", true, true},
    {ErrorCode::DownloadIntegrityFailed, "RBY-DL-403", ErrorCategory::Download, "Integrity check failed",
     "Downloaded file corrupted", "The downloaded file did not match its SHA-256 checksum. Try downloading again.",
     true, true},
    {ErrorCode::StorageIoFailed, "RBY-DL-404", ErrorCategory::Download, "SD storage error", "SD card error",
     "Could not read or write files on the SD card.", true, true},

    // Page & OTA
    {ErrorCode::PageApiFailed, "RBY-PAGE-501", ErrorCategory::Page, "Page request failed", "Page is unavailable right now",
     "Your question is saved on this device and will send automatically once connected.", true, true},
    {ErrorCode::OtaApiFailed, "RBY-OTA-601", ErrorCategory::Ota, "Update check failed", "Could not check for updates",
     "Could not reach the ReadBooky firmware update service.", true, true},

    // Notifications
    {ErrorCode::NotifFetchFailed, "RBY-NOTIF-701", ErrorCategory::Notifications, "Notifications unavailable",
     "Could not load notifications",
     "Your books and notes synced, but notifications could not be refreshed right now.", true, true},
    {ErrorCode::NotifReadSyncFailed, "RBY-NOTIF-702", ErrorCategory::Notifications, "Read state sync failed",
     "Could not sync read status",
     "Your notification read state is saved on this device and will sync later.", true, true},
    {ErrorCode::NotifParseFailed, "RBY-NOTIF-703", ErrorCategory::Notifications, "Invalid notifications data",
     "Unexpected notifications response",
     "The notifications response could not be read. Your local books and notes are safe.", true, true},
    {ErrorCode::NotifCacheCorrupt, "RBY-NOTIF-704", ErrorCategory::Notifications, "Notification cache reset",
     "Notification cache repaired",
     "A corrupted local notifications file was reset. Sync again to reload activity.", true, true},
};

bool iequalsPrefix(const std::string& s, const size_t pos, const char* prefix) {
  const size_t n = std::strlen(prefix);
  if (pos + n > s.size()) return false;
  for (size_t i = 0; i < n; ++i) {
    if (std::tolower(static_cast<unsigned char>(s[pos + i])) !=
        std::tolower(static_cast<unsigned char>(prefix[i]))) {
      return false;
    }
  }
  return true;
}

bool isTokenChar(const unsigned char c) {
  return std::isalnum(c) || c == '.' || c == '_' || c == '-' || c == '+' || c == '/' || c == '=';
}

}  // namespace

const ErrorDescriptor& errorDescriptor(const ErrorCode code) {
  for (const auto& d : kDescriptors) {
    if (d.code == code) return d;
  }
  return kDescriptors[0];
}

ErrorCode parseErrorCodeString(const std::string& codeStr) {
  if (codeStr.empty()) return ErrorCode::None;
  for (const auto& d : kDescriptors) {
    if (d.codeStr[0] != '\0' && codeStr == d.codeStr) {
      return d.code;
    }
  }
  return ErrorCode::None;
}

const char* categoryName(const ErrorCategory cat) {
  switch (cat) {
    case ErrorCategory::Wifi:
      return "WIFI";
    case ErrorCategory::Dns:
      return "DNS";
    case ErrorCategory::Clock:
      return "TIME";
    case ErrorCategory::Tls:
      return "TLS";
    case ErrorCategory::Auth:
      return "AUTH";
    case ErrorCategory::Network:
      return "NET";
    case ErrorCategory::Sync:
      return "SYNC";
    case ErrorCategory::Download:
      return "DL";
    case ErrorCategory::Page:
      return "PAGE";
    case ErrorCategory::Ota:
      return "OTA";
    case ErrorCategory::Notifications:
      return "NOTIF";
    case ErrorCategory::None:
    default:
      return "NONE";
  }
}

const char* stageName(const NetStage stage) {
  switch (stage) {
    case NetStage::WifiCheck:
      return "wifi";
    case NetStage::IpCheck:
      return "ip";
    case NetStage::Dns:
      return "dns";
    case NetStage::ClockSync:
      return "clock";
    case NetStage::TcpConnect:
      return "connect";
    case NetStage::TlsSetup:
      return "tls_setup";
    case NetStage::TlsHandshake:
      return "tls_handshake";
    case NetStage::SendRequest:
      return "send_request";
    case NetStage::ReadHeaders:
      return "read_headers";
    case NetStage::ReadResponse:
      return "read_response";
    case NetStage::ParseResponse:
      return "parse_response";
    case NetStage::AuthRefresh:
      return "auth_refresh";
    case NetStage::SyncApply:
      return "sync_apply";
    case NetStage::DownloadStream:
      return "download_stream";
    case NetStage::StorageWrite:
      return "storage_write";
    case NetStage::VerifyIntegrity:
      return "verify_sha256";
    case NetStage::None:
    default:
      return "none";
  }
}

ReadBookYError makeError(const ErrorCode code, const NetStage stage, const std::string& endpoint,
                         const std::string& requestId, const int httpStatus, const uint32_t elapsedMs,
                         const std::string& detailOverride, const int espErr, const int sockErrno, const int tlsErr,
                         const int tlsCertFlags) {
  const ErrorDescriptor& desc = errorDescriptor(code);
  ReadBookYError e;
  e.code = code;
  e.category = desc.category;
  e.stage = stage;
  e.codeStr = desc.codeStr;
  e.title = desc.defaultTitle;
  e.detail = detailOverride.empty() ? desc.defaultExplanation : sanitizeDiagAscii(redactSensitiveText(detailOverride), 180);
  e.endpoint = sanitizeEndpointForLog(endpoint);
  e.requestId = isValidRequestId(requestId) ? requestId : "";
  e.httpStatus = httpStatus;
  e.espErr = espErr;
  e.sockErrno = sockErrno;
  e.tlsErr = tlsErr;
  e.tlsCertFlags = tlsCertFlags;
  e.elapsedMs = elapsedMs;
  e.retryable = desc.retryable;
  e.localDataSafe = desc.localDataSafe;
  return e;
}

ErrorCode classifyHttpStatus(const int statusCode, const ErrorCategory context) {
  if (statusCode == 400) {
    if (context == ErrorCategory::Sync) return ErrorCode::SyncPayloadRejected;
    if (context == ErrorCategory::Auth) return ErrorCode::AuthSignInFailed;
    return ErrorCode::Http400;
  }
  if (statusCode == 401) return ErrorCode::Http401;
  if (statusCode == 403) return ErrorCode::Http403;
  if (statusCode == 404) return ErrorCode::Http404;
  if (statusCode == 408) return ErrorCode::Http408;
  if (statusCode == 429) return (context == ErrorCategory::Auth) ? ErrorCode::AuthRateLimited : ErrorCode::Http429;
  if (statusCode >= 500 && statusCode < 600) return ErrorCode::Http5xx;
  if (context == ErrorCategory::Download) return ErrorCode::DownloadFailed;
  if (context == ErrorCategory::Page) return ErrorCode::PageApiFailed;
  if (context == ErrorCategory::Ota) return ErrorCode::OtaApiFailed;
  if (context == ErrorCategory::Notifications) return ErrorCode::NotifFetchFailed;
  if (context == ErrorCategory::Sync) return ErrorCode::SyncFailed;
  return ErrorCode::TransportError;
}

ErrorCode classifyTransportFailureInfo(const TransportFailureInfo& info) {
  if (!info.wifiConnected) return ErrorCode::WifiDisconnected;
  if (!info.hasValidIp) return ErrorCode::WifiNoIp;
  if (info.securityBlocked) return ErrorCode::SecurityBlocked;
  if (info.responseTooLarge) return ErrorCode::ResponseTooLarge;
  if (info.dnsFailed) return ErrorCode::DnsFailed;
  if (info.tlsAllocFailed || info.lowInternalMemory) return ErrorCode::TlsAllocFailed;
  if (info.tlsSetupFailed) return ErrorCode::TlsSetupFailed;
  if (info.certVerifyFailed) return ErrorCode::TlsCertVerifyFailed;
  if (info.tlsFailed) return ErrorCode::TlsHandshakeFailed;

  if (info.timedOut) {
    if (info.isDownload && (info.stage == NetStage::DownloadStream || info.stage == NetStage::ReadResponse)) {
      return ErrorCode::DownloadTimeout;
    }
    if (info.stage == NetStage::TcpConnect || info.stage == NetStage::TlsHandshake ||
        info.stage == NetStage::TlsSetup) {
      return ErrorCode::TcpConnectTimeout;
    }
    if (info.stage == NetStage::SendRequest) {
      return ErrorCode::HttpRequestTimeout;
    }
    if (info.stage == NetStage::ReadHeaders || info.stage == NetStage::ReadResponse ||
        info.stage == NetStage::DownloadStream) {
      return ErrorCode::HttpResponseTimeout;
    }
    return ErrorCode::HttpResponseTimeout;
  }

  if (info.connectFailed || info.stage == NetStage::TcpConnect) {
    return ErrorCode::TcpConnectFailed;
  }
  if (info.stage == NetStage::TlsSetup) {
    return ErrorCode::TlsSetupFailed;
  }
  if (info.stage == NetStage::TlsHandshake) {
    return ErrorCode::TlsHandshakeFailed;
  }
  if (info.isDownload) {
    return ErrorCode::DownloadFailed;
  }
  return ErrorCode::TransportError;
}

UserErrorPopup formatUserErrorPopup(const ReadBookYError& err, const char* contextAction, const bool wifiConnected) {
  const ErrorDescriptor& desc = errorDescriptor(err.code);
  UserErrorPopup out;

  if (contextAction && contextAction[0] != '\0' &&
      (err.code == ErrorCode::HttpResponseTimeout || err.code == ErrorCode::TcpConnectTimeout ||
       err.code == ErrorCode::HttpRequestTimeout || err.code == ErrorCode::TransportError ||
       err.code == ErrorCode::SyncFailed)) {
    out.title = std::string("ReadBooky couldn't ") + sanitizeDiagAscii(contextAction, 40);
  } else {
    out.title = err.title.empty() ? desc.defaultTitle : sanitizeDiagAscii(err.title, 52);
  }

  std::string body;
  if (!err.detail.empty()) {
    body += sanitizeDiagAscii(err.detail, 140);
  } else {
    body += desc.defaultExplanation;
  }

  if (err.elapsedMs >= 1000 &&
      (err.code == ErrorCode::TcpConnectTimeout || err.code == ErrorCode::HttpRequestTimeout ||
       err.code == ErrorCode::HttpResponseTimeout || err.code == ErrorCode::DownloadTimeout)) {
    char secBuf[32];
    snprintf(secBuf, sizeof(secBuf), " (%.1fs)", static_cast<double>(err.elapsedMs) / 1000.0);
    body += secBuf;
  }

  if (err.code != ErrorCode::WifiDisconnected && err.code != ErrorCode::WifiNoIp &&
      err.code != ErrorCode::WifiNoInternet) {
    body += wifiConnected ? "\nWi-Fi is connected." : "\nWi-Fi is currently disconnected.";
  }

  if (err.localDataSafe) {
    if (err.needsSignIn()) {
      body += "\nYour books and locally saved reading activity are still on this device.";
    } else if (err.category == ErrorCategory::Download) {
      body += "\nAny partial download is kept on this device to resume later.";
    } else {
      body += "\nYour reading progress, highlights, and comments are saved on this device and will sync later.";
    }
  }

  body += "\n\nError: ";
  body += err.codeStr.empty() ? desc.codeStr : err.codeStr;
  if (!err.requestId.empty()) {
    body += "  Req: ";
    body += err.requestId;
  }

  out.body = std::move(body);
  if (err.needsSignIn()) {
    out.primaryAction = "Sign In";
    out.secondaryAction = "Diagnostics";
    out.showSignIn = true;
  } else if (err.suggestsConnectionTest()) {
    out.primaryAction = "Try Again";
    out.secondaryAction = "Connection Test";
    out.showConnectionTest = true;
  } else {
    out.primaryAction = "Try Again";
    out.secondaryAction = "Diagnostics";
  }
  return out;
}

std::string formatCompactErrorSummary(const ReadBookYError& err) {
  if (!err.hasError()) return "";
  const ErrorDescriptor& desc = errorDescriptor(err.code);
  std::string out = desc.shortSummary;
  out += " (";
  out += err.codeStr.empty() ? desc.codeStr : err.codeStr;
  if (!err.requestId.empty()) {
    out += ", ";
    out += err.requestId;
  }
  out += ")";
  return out;
}

std::string generateShortIdFromRandom(uint32_t randomValue, const char prefix) {
  std::string out;
  out.reserve(6);
  const char cleanPrefix =
      (prefix >= 'A' && prefix <= 'Z') ? prefix : ((prefix >= 'a' && prefix <= 'z') ? static_cast<char>(prefix - 32) : 'R');
  out.push_back(cleanPrefix);
  // 5 base32 chars = 25 bits of entropy (33.5M combinations per prefix), independent of wall clock.
  uint32_t x = randomValue ^ (randomValue >> 16) * 0x45d9f3bU;
  for (int i = 0; i < 5; ++i) {
    out.push_back(kIdAlphabet[x % kIdAlphabetLen]);
    x = (x / static_cast<uint32_t>(kIdAlphabetLen)) ^ (randomValue >> (i * 5));
    x = x * 1664525U + 1013904223U;
  }
  return out;
}

std::string generateRequestId(const char prefix) {
  uint32_t r = 0;
#if defined(ESP_PLATFORM)
  esp_fill_random(&r, sizeof(r));
#else
  const uint32_t seq = g_fallbackSeq.fetch_add(0x9E3779B9U, std::memory_order_relaxed);
  r = seq ^ (seq >> 13) * 0x85EBCA6BU;
#endif
  return generateShortIdFromRandom(r, prefix);
}

bool isValidRequestId(const std::string& id) {
  if (id.size() < 4 || id.size() > 24) return false;
  for (const unsigned char c : id) {
    if (!(std::isalnum(c) || c == '-' || c == '_')) return false;
  }
  return true;
}

std::string sanitizeDiagAscii(const std::string& raw, const size_t maxChars) {
  std::string out;
  out.reserve(maxChars > 0 ? std::min(raw.size(), maxChars + 4) : raw.size());
  for (size_t i = 0; i < raw.size();) {
    const unsigned char c = static_cast<unsigned char>(raw[i]);
    if (c == '\r') {
      ++i;
      continue;
    }
    if (c == '\n' || (c >= 0x20 && c <= 0x7E)) {
      out.push_back(static_cast<char>(c));
      ++i;
      continue;
    }
    if (c == '\t') {
      out.push_back(' ');
      ++i;
      continue;
    }
    if (c == 0xC2 && i + 1 < raw.size()) {
      const unsigned char c1 = static_cast<unsigned char>(raw[i + 1]);
      if (c1 == 0xA0) out.push_back(' ');
      else if (c1 == 0xB7) out.push_back('-');
      i += 2;
      continue;
    }
    if (c == 0xE2 && i + 2 < raw.size()) {
      const unsigned char c1 = static_cast<unsigned char>(raw[i + 1]);
      const unsigned char c2 = static_cast<unsigned char>(raw[i + 2]);
      if (c1 == 0x80 && (c2 == 0x98 || c2 == 0x99)) out.push_back('\'');
      else if (c1 == 0x80 && (c2 == 0x9C || c2 == 0x9D)) out.push_back('"');
      else if (c1 == 0x80 && (c2 == 0x93 || c2 == 0x94 || c2 == 0xA2)) out.push_back('-');
      else if (c1 == 0x80 && c2 == 0xA6) out += "...";
      else if (c1 == 0x86 && c2 == 0x92) out += "->";
      i += 3;
      continue;
    }
    if ((c & 0xE0) == 0xC0) i += 2;
    else if ((c & 0xF0) == 0xE0) i += 3;
    else if ((c & 0xF8) == 0xF0) i += 4;
    else ++i;
  }
  if (maxChars > 0 && out.size() > maxChars) {
    if (maxChars <= 3) {
      out.resize(maxChars);
    } else {
      out.resize(maxChars - 3);
      out += "...";
    }
  }
  return out;
}

std::string sanitizeEndpointForLog(const std::string& urlOrPath) {
  if (urlOrPath.empty()) return "";
  std::string s = urlOrPath;
  // Strip query string and fragment so signed URL params / API keys never enter logs.
  const size_t qPos = s.find_first_of("?#");
  if (qPos != std::string::npos) {
    s.resize(qPos);
  }
  // If it's a full URL on readbooky.social, log just the clean path (e.g. /device/v1/sync).
  const size_t schemePos = s.find("://");
  if (schemePos != std::string::npos) {
    const size_t hostStart = schemePos + 3;
    const size_t pathStart = s.find('/', hostStart);
    std::string host = (pathStart == std::string::npos) ? s.substr(hostStart) : s.substr(hostStart, pathStart - hostStart);
    std::string lowerHost = host;
    for (char& c : lowerHost) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lowerHost == "readbooky.social") {
      s = (pathStart == std::string::npos) ? "/" : s.substr(pathStart);
    } else if (lowerHost.find("googleapis.com") != std::string::npos ||
               lowerHost.find("firebasestorage") != std::string::npos ||
               lowerHost.find("storage.googleapis.com") != std::string::npos) {
      // Keep host + first path segment only (never leak bucket object keys or signed paths).
      if (pathStart != std::string::npos) {
        const size_t nextSlash = s.find('/', pathStart + 1);
        s = lowerHost + (nextSlash == std::string::npos ? s.substr(pathStart) : s.substr(pathStart, nextSlash - pathStart));
      } else {
        s = lowerHost;
      }
    } else {
      s = lowerHost;
    }
  }
  return sanitizeDiagAscii(s, 72);
}

std::string redactSensitiveText(const std::string& raw) {
  if (raw.empty()) return "";
  std::string out;
  out.reserve(raw.size());

  for (size_t i = 0; i < raw.size();) {
    // Redact Bearer tokens
    if (iequalsPrefix(raw, i, "bearer ")) {
      out += "Bearer [REDACTED]";
      i += 7;
      while (i < raw.size() && isTokenChar(static_cast<unsigned char>(raw[i]))) ++i;
      continue;
    }
    // Redact Authorization header values
    if (iequalsPrefix(raw, i, "authorization:")) {
      out += "Authorization:[REDACTED]";
      i += 14;
      while (i < raw.size() && raw[i] != '\n' && raw[i] != '\r' && raw[i] != ',' && raw[i] != ';') ++i;
      continue;
    }
    // Redact common secret key=value / "key":"value" pairs
    static constexpr const char* kSecretKeys[] = {
        "password", "refresh_token", "refreshtoken", "id_token", "idtoken", "access_token", "api_key", "key=",
    };
    bool matchedSecret = false;
    for (const char* key : kSecretKeys) {
      if (iequalsPrefix(raw, i, key)) {
        const size_t klen = std::strlen(key);
        size_t j = i + klen;
        if (key[klen - 1] != '=') {
          while (j < raw.size() && (raw[j] == '"' || raw[j] == '\'' || raw[j] == ' ')) ++j;
          if (j < raw.size() && (raw[j] == '=' || raw[j] == ':')) {
            ++j;
          } else {
            continue;
          }
        }
        while (j < raw.size() && (raw[j] == ' ' || raw[j] == '"' || raw[j] == '\'')) ++j;
        out.append(raw, i, klen);
        if (key[klen - 1] != '=') out += "=[REDACTED]";
        else out += "[REDACTED]";
        while (j < raw.size() && isTokenChar(static_cast<unsigned char>(raw[j]))) ++j;
        if (j < raw.size() && (raw[j] == '"' || raw[j] == '\'')) ++j;
        i = j;
        matchedSecret = true;
        break;
      }
    }
    if (matchedSecret) continue;

    // Redact raw JWTs (eyJ... . ... . ...) if one ever slips into an error message
    if (i + 24 < raw.size() && raw[i] == 'e' && raw[i + 1] == 'y' && raw[i + 2] == 'J') {
      size_t j = i;
      int dots = 0;
      while (j < raw.size() && isTokenChar(static_cast<unsigned char>(raw[j]))) {
        if (raw[j] == '.') ++dots;
        ++j;
      }
      if (dots == 2 && (j - i) >= 30) {
        out += "[REDACTED_JWT]";
        i = j;
        continue;
      }
    }

    out.push_back(raw[i]);
    ++i;
  }
  return out;
}

bool isWifiAssociated(const WifiLinkSnapshot& snap) {
  if (snap.espAssociated) return true;
  // Fall back to Arduino WL_CONNECTED (3) only when accompanied by interface/IP/SSID evidence.
  return snap.wifiStatus == 3 && (snap.staNetifUp || snap.hasValidIp || !snap.ssid.empty());
}

bool hasUsableWifiNetwork(const WifiLinkSnapshot& snap) {
  if (!snap.hasValidIp) return false;
  return isWifiAssociated(snap) || snap.staNetifUp;
}

WifiLinkState classifyWifiLink(const WifiLinkSnapshot& snap) {
  if (!isWifiAssociated(snap)) {
    if (snap.wifiMode == 0 && !snap.staNetifUp && !snap.hasValidIp) {
      return WifiLinkState::RadioOff;
    }
    return WifiLinkState::NotAssociated;
  }
  if (!snap.hasValidIp) {
    return WifiLinkState::AssociatedNoIp;
  }
  if (!snap.hasGateway) {
    return WifiLinkState::AssociatedNoGateway;
  }
  return WifiLinkState::ConnectedWithGateway;
}

const char* wifiLinkStateName(const WifiLinkState state) {
  switch (state) {
    case WifiLinkState::RadioOff:
      return "radio_off";
    case WifiLinkState::NotAssociated:
      return "not_associated";
    case WifiLinkState::AssociatedNoIp:
      return "associated_no_ip";
    case WifiLinkState::AssociatedNoGateway:
      return "associated_no_gw";
    case WifiLinkState::ConnectedWithGateway:
      return "connected_gw";
    default:
      return "unknown";
  }
}

std::string formatWifiDiagnosticLogLine(const WifiLinkSnapshot& snap) {
  std::string out;
  out.reserve(160);
  out += "state=";
  out += wifiLinkStateName(classifyWifiLink(snap));
  out += " mode=";
  out += std::to_string(snap.wifiMode);
  out += " wifiStatus=";
  out += snap.wifiStatusName.empty() ? std::to_string(snap.wifiStatus) : sanitizeDiagAscii(snap.wifiStatusName, 24);
  out += " assoc=";
  out += snap.espAssociated ? "1" : "0";
  out += " netifUp=";
  out += snap.staNetifUp ? "1" : "0";
  out += " dhcp=";
  out += snap.dhcpBound ? "1" : "0";
  if (!snap.ssid.empty()) {
    out += " ssid=";
    std::string cleanSsid = sanitizeDiagAscii(snap.ssid, 24);
    for (char& c : cleanSsid) {
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') c = '_';
    }
    out += cleanSsid;
  }
  if (snap.rssi != 0) {
    out += " rssi=";
    out += std::to_string(snap.rssi);
  }
  if (!snap.localIp.empty()) {
    out += " localIp=";
    out += sanitizeDiagAscii(snap.localIp, 20);
  }
  if (!snap.gatewayIp.empty()) {
    out += " gateway=";
    out += sanitizeDiagAscii(snap.gatewayIp, 20);
  }
  if (!snap.subnetMask.empty()) {
    out += " mask=";
    out += sanitizeDiagAscii(snap.subnetMask, 20);
  }
  return out;
}

std::string formatKbShort(const uint32_t bytes) {
  char buf[24];
  snprintf(buf, sizeof(buf), "%u KB", static_cast<unsigned>(bytes / 1024U));
  return buf;
}

std::string formatHexCode(const int code, const bool signedHex) {
  char buf[24];
  if (signedHex && code < 0) {
    snprintf(buf, sizeof(buf), "-0x%04X", static_cast<unsigned>(-code));
  } else {
    snprintf(buf, sizeof(buf), "0x%04X", static_cast<unsigned>(code));
  }
  return buf;
}

std::string formatCrashSummaryForScreen(const CrashSummaryInput& input) {
  std::string out;
  out.reserve(512);
  out += "FW: ReadBooky " + sanitizeDiagAscii(input.firmwareVersion.empty() ? "unknown" : input.firmwareVersion, 24);
  if (input.core >= 0) {
    out += " | Core " + std::to_string(input.core);
  }
  out += "\n";

  if (!input.resetReason.empty()) {
    out += "Reset: " + sanitizeDiagAscii(input.resetReason, 32) + "\n";
  }
  if (input.pc != 0) {
    char pcBuf[20];
    snprintf(pcBuf, sizeof(pcBuf), "0x%08X", static_cast<unsigned>(input.pc));
    out += std::string("PC: ") + pcBuf;
    if (!input.taskName.empty()) {
      out += " | Task: " + sanitizeDiagAscii(input.taskName, 18);
    }
    out += "\n";
  } else if (!input.taskName.empty()) {
    out += "Task: " + sanitizeDiagAscii(input.taskName, 18) + "\n";
  }

  if (!input.panicMessage.empty()) {
    out += "Reason: " + sanitizeDiagAscii(redactSensitiveText(input.panicMessage), 110) + "\n";
  }

  if (!input.lastRequestId.empty() || !input.lastErrorCode.empty() || !input.lastStage.empty()) {
    out += "Last RBY:";
    if (!input.lastErrorCode.empty()) out += " " + sanitizeDiagAscii(input.lastErrorCode, 20);
    if (!input.lastStage.empty()) out += " @" + sanitizeDiagAscii(input.lastStage, 20);
    if (!input.lastRequestId.empty()) out += " Req:" + sanitizeDiagAscii(input.lastRequestId, 12);
    out += "\n";
  }
  if (input.lastEspErr != 0 || input.lastTlsErr != 0) {
    out += "ESP: " + formatHexCode(input.lastEspErr) + " | TLS: " + formatHexCode(input.lastTlsErr) + "\n";
  }

  if (input.internalFreeBytes > 0 || input.largestInternalBlockBytes > 0) {
    out += "Int heap: " + formatKbShort(input.internalFreeBytes) +
           " | Max blk: " + formatKbShort(input.largestInternalBlockBytes);
    if (input.psramFreeBytes > 0) {
      out += " | PSRAM: " + formatKbShort(input.psramFreeBytes);
    }
    out += "\n";
  }

  if (input.backtraceCount > 0) {
    out += "BT:";
    const size_t n = std::min<size_t>(input.backtraceCount, 6U);
    for (size_t i = 0; i < n; ++i) {
      char buf[16];
      snprintf(buf, sizeof(buf), " 0x%08X", static_cast<unsigned>(input.backtracePcs[i]));
      out += buf;
    }
    out += "\n";
  }
  return out;
}

}  // namespace readbooky
