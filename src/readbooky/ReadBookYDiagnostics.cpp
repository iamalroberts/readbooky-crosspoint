#include "ReadBookYDiagnostics.h"

#include <algorithm>
#include <cstdio>
#include <utility>

#if defined(ENABLE_READBOOKY) && defined(ESP_PLATFORM)
#include <ArduinoJson.h>
#include <IPAddress.h>
#include <Logging.h>
#include <TrustedTime.h>
#include <WiFi.h>
#include <esp_timer.h>

#include "ReadBookYAuth.h"
#include "ReadBookYClient.h"
#include "ReadBookYJsonAlloc.h"
#include "ReadBookYLog.h"
#include "ReadBookYOutbox.h"
#include "ReadBookYStorage.h"
#include "ReadBookYSync.h"
#endif

namespace readbooky {

namespace {

constexpr const char* kStepLabels[ConnectionTestReport::STEP_COUNT] = {
    "Wi-Fi association", "IP / Gateway",     "DNS",              "Clock",
    "TLS",               "Auth",             "Server ping",      "Sync API",
};

constexpr const char* kShortStepLabels[ConnectionTestReport::STEP_COUNT] = {
    "Wi-Fi", "IP", "DNS", "Clock", "TLS", "Auth", "Server", "Sync API",
};

#if defined(ENABLE_READBOOKY) && defined(ESP_PLATFORM)
uint64_t monotonicMs() { return static_cast<uint64_t>(esp_timer_get_time() / 1000LL); }

uint32_t elapsedSinceMs(const uint64_t startMs) {
  const uint64_t now = monotonicMs();
  const uint64_t diff = (now >= startMs) ? (now - startMs) : 0ULL;
  return diff > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(diff);
}
#endif

}  // namespace

const char* connectionStepLabel(const ConnectionStepId id) {
  const size_t idx = static_cast<size_t>(id);
  return idx < ConnectionTestReport::STEP_COUNT ? kStepLabels[idx] : "";
}

ConnectionTestReport::ConnectionTestReport() {
  for (size_t i = 0; i < STEP_COUNT; ++i) {
    steps[i].id = static_cast<ConnectionStepId>(i);
    steps[i].label = kStepLabels[i];
    steps[i].state = ConnectionStepState::Pending;
  }
}

bool evaluateWifiAssociationProbe(const WifiLinkSnapshot& snap, std::string& detailOut, ReadBookYError& errOut) {
  detailOut.clear();
  errOut = {};
  const WifiLinkState st = classifyWifiLink(snap);
  if (!isWifiAssociated(snap)) {
    if (st == WifiLinkState::RadioOff) {
      detailOut = "Radio off";
      errOut = makeError(ErrorCode::WifiDisconnected, NetStage::WifiCheck, "", "", 0, 0,
                         "Wi-Fi radio is off (connect to Wi-Fi and retry).");
    } else {
      const std::string stName = snap.wifiStatusName.empty() ? std::to_string(snap.wifiStatus) : snap.wifiStatusName;
      detailOut = "Not associated (" + stName + ")";
      errOut = makeError(ErrorCode::WifiDisconnected, NetStage::WifiCheck, "", "", 0, 0,
                         "Wi-Fi is not associated (" + stName + ").");
    }
    return false;
  }
  if (snap.rssi != 0) {
    detailOut = std::to_string(snap.rssi) + " dBm";
  } else {
    detailOut = "Associated";
  }
  return true;
}

bool evaluateIpGatewayProbe(const WifiLinkSnapshot& snap, std::string& detailOut, ReadBookYError& errOut) {
  detailOut.clear();
  errOut = {};
  if (!snap.hasValidIp) {
    detailOut = "No IP (DHCP pending)";
    errOut = makeError(ErrorCode::WifiNoIp, NetStage::IpCheck, "", "", 0, 0,
                       "Wi-Fi is associated, but no IP address was assigned.");
    return false;
  }
  detailOut = snap.localIp;
  if (!snap.hasGateway) {
    detailOut += " (no gw)";
  }
  return true;
}

bool runConnectionTestStateMachine(const ConnectionTestProbes& probes, ConnectionTestReport& report,
                                   const std::function<void(const ConnectionTestReport&)>& onProgress,
                                   const std::string& testIdOverride,
                                   const std::function<std::string()>& requestIdFactory) {
  report = ConnectionTestReport();
  report.testId = !testIdOverride.empty() ? testIdOverride : generateRequestId('T');

  auto nextReqId = [&]() -> std::string {
    if (requestIdFactory) return requestIdFactory();
    return generateRequestId('R');
  };

  auto failRemaining = [&](const size_t failedIdx, const ReadBookYError& err) {
    report.allPassed = false;
    report.completed = true;
    report.failedStepIndex = static_cast<int>(failedIdx);
    report.failureError = err;
    for (size_t k = failedIdx + 1; k < ConnectionTestReport::STEP_COUNT; ++k) {
      report.steps[k].state = ConnectionStepState::Skipped;
    }
    if (onProgress) onProgress(report);
  };

  auto runSimpleStep = [&](const ConnectionStepId id, const ConnectionTestProbes::ProbeFn& fn,
                           const ErrorCode fallbackCode, const NetStage fallbackStage) -> bool {
    const size_t idx = static_cast<size_t>(id);
    report.steps[idx].state = ConnectionStepState::Running;
    if (onProgress) onProgress(report);

    std::string detail;
    uint32_t elapsed = 0;
    ReadBookYError err;
    const bool ok = fn ? fn(detail, elapsed, err) : false;
    report.steps[idx].elapsedMs = elapsed;
    report.steps[idx].detail = sanitizeDiagAscii(detail, 48);
    if (ok) {
      report.steps[idx].state = ConnectionStepState::Passed;
      if (onProgress) onProgress(report);
      return true;
    }
    if (!err.hasError()) {
      err = makeError(fallbackCode, fallbackStage, "", "", 0, elapsed);
    }
    report.steps[idx].error = err;
    report.steps[idx].state = ConnectionStepState::Failed;
    failRemaining(idx, err);
    return false;
  };

  auto runRequestStep = [&](const ConnectionStepId id, const ConnectionTestProbes::RequestProbeFn& fn,
                            const ErrorCode fallbackCode, const NetStage fallbackStage) -> bool {
    const size_t idx = static_cast<size_t>(id);
    report.steps[idx].state = ConnectionStepState::Running;
    if (onProgress) onProgress(report);

    const std::string reqId = nextReqId();
    std::string detail;
    uint32_t elapsed = 0;
    ReadBookYError err;
    const bool ok = fn ? fn(reqId, detail, elapsed, err) : false;
    report.steps[idx].elapsedMs = elapsed;
    report.steps[idx].detail = sanitizeDiagAscii(detail, 48);
    if (ok) {
      report.steps[idx].state = ConnectionStepState::Passed;
      if (onProgress) onProgress(report);
      return true;
    }
    if (!err.hasError()) {
      err = makeError(fallbackCode, fallbackStage, "", reqId, 0, elapsed);
    } else if (err.requestId.empty()) {
      err.requestId = reqId;
    }
    report.steps[idx].error = err;
    report.steps[idx].state = ConnectionStepState::Failed;
    failRemaining(idx, err);
    return false;
  };

  if (!runSimpleStep(ConnectionStepId::Wifi, probes.checkWifi, ErrorCode::WifiDisconnected, NetStage::WifiCheck))
    return false;
  if (!runSimpleStep(ConnectionStepId::Ip, probes.checkIp, ErrorCode::WifiNoIp, NetStage::IpCheck)) return false;
  if (!runSimpleStep(ConnectionStepId::Dns, probes.checkDns, ErrorCode::DnsFailed, NetStage::Dns)) return false;
  if (!runSimpleStep(ConnectionStepId::Clock, probes.checkClock, ErrorCode::ClockUntrusted, NetStage::ClockSync))
    return false;
  if (!runSimpleStep(ConnectionStepId::Tls, probes.checkTls, ErrorCode::TlsHandshakeFailed, NetStage::TlsHandshake))
    return false;
  if (!runSimpleStep(ConnectionStepId::Auth, probes.checkAuth, ErrorCode::AuthRefreshFailed, NetStage::AuthRefresh))
    return false;
  if (!runRequestStep(ConnectionStepId::ServerPing, probes.checkServerPing, ErrorCode::HttpResponseTimeout,
                      NetStage::ReadResponse))
    return false;
  if (!runRequestStep(ConnectionStepId::SyncApi, probes.checkSyncApi, ErrorCode::SyncFailed, NetStage::ReadResponse))
    return false;

  report.allPassed = true;
  report.completed = true;
  report.failedStepIndex = -1;
  if (onProgress) onProgress(report);
  return true;
}

std::string formatConnectionTestReportDocument(const ConnectionTestReport& report, const std::string& firmwareVersion,
                                               const std::string& shortDeviceId) {
  auto stateWord = [](const ConnectionStepState s) -> const char* {
    switch (s) {
      case ConnectionStepState::Passed:
        return "OK";
      case ConnectionStepState::Failed:
        return "FAIL";
      case ConnectionStepState::Running:
        return "RUN";
      case ConnectionStepState::Skipped:
        return "SKIP";
      case ConnectionStepState::Pending:
      default:
        return "--";
    }
  };

  std::string doc;
  doc.reserve(1024);

  // PAGE 1 SUMMARY: Compact, phone-photographable terminal result + exact low-level codes + heap!
  doc += "READBOOKY CONNECTION TEST\n";
  doc += std::string("Result: ") + (report.allPassed ? "PASSED" : "FAILED") + " | Test: " +
         sanitizeDiagAscii(report.testId, 16) + "\n";
  doc += "FW: " + sanitizeDiagAscii(firmwareVersion.empty() ? "unknown" : firmwareVersion, 20) +
         " | ID: " + sanitizeDiagAscii(shortDeviceId.empty() ? "Unknown" : shortDeviceId, 16) + "\n\n";

  // Show every executed stage up to and including the terminal failing stage on Page 1.
  const size_t showUpTo = (report.failedStepIndex >= 0 &&
                           static_cast<size_t>(report.failedStepIndex) < ConnectionTestReport::STEP_COUNT)
                              ? static_cast<size_t>(report.failedStepIndex) + 1U
                              : ConnectionTestReport::STEP_COUNT;
  for (size_t i = 0; i < showUpTo; ++i) {
    const auto& step = report.steps[i];
    doc += kShortStepLabels[i];
    doc += ": ";
    doc += stateWord(step.state);
    if (!step.detail.empty()) {
      doc += " (" + sanitizeDiagAscii(step.detail, 28) + ")";
    }
    doc += "\n";
  }

  doc += "\n";
  if (report.allPassed) {
    doc += "All 8 stages passed. Server and Sync API reachable.\n";
  } else {
    const auto& err = report.failureError;
    doc += "Error: " + (err.codeStr.empty() ? std::string("UNKNOWN") : err.codeStr) + "\n";
    if (err.espErr != 0) {
      doc += "ESP: " + formatHexCode(err.espErr) + "\n";
    }
    if (err.tlsErr != 0 || err.mbedtlsErr != 0) {
      doc += "TLS: " + formatHexCode(err.tlsErr);
      if (err.mbedtlsErr != 0) {
        doc += " / mbedTLS: " + formatHexCode(err.mbedtlsErr, true);
      }
      doc += "\n";
    }
    if (err.httpStatus > 0) {
      doc += "HTTP: " + std::to_string(err.httpStatus) + "\n";
    }
    doc += "Stage: " + std::string(stageName(err.stage)) + " | Elapsed: " + formatElapsedShort(err.elapsedMs) + "\n";
    if (!err.requestId.empty()) {
      doc += "Req: " + err.requestId + "\n";
    }
  }

  // Always show internal heap & largest contiguous block right on Page 1!
  const uint32_t intFree = report.failureError.internalFreeBytes > 0
                               ? report.failureError.internalFreeBytes
                               : report.memEnd.internalFreeBytes;
  const uint32_t maxBlk = report.failureError.largestInternalBlockBytes > 0
                              ? report.failureError.largestInternalBlockBytes
                              : report.memEnd.largestInternalBlockBytes;
  const uint32_t psramFree = report.failureError.psramFreeBytes > 0
                                 ? report.failureError.psramFreeBytes
                                 : report.memEnd.psramFreeBytes;
  if (intFree > 0 || maxBlk > 0) {
    doc += "\nInternal heap: " + formatKbShort(intFree) + "\n";
    doc += "Largest block: " + formatKbShort(maxBlk) + "\n";
  }
  if (psramFree > 0) {
    doc += "PSRAM free: " + formatKbShort(psramFree) + "\n";
  }
  doc += "\nPhotograph this screen and send to support.\n";

  // PAGE 2+: Deeper diagnostic detail
  doc += "\n--- DETAILS ---\n";
  if (!report.allPassed && !report.failureError.detail.empty()) {
    doc += "Cause: " + sanitizeDiagAscii(report.failureError.detail, 140) + "\n";
  }
  doc += "Wi-Fi: " + formatWifiDiagnosticLogLine(report.wifiSnapshot) + "\n";
  doc += "Heap start: int=" + formatKbShort(report.memStart.internalFreeBytes) +
         " blk=" + formatKbShort(report.memStart.largestInternalBlockBytes) +
         " psram=" + formatKbShort(report.memStart.psramFreeBytes) + "\n";
  doc += "Heap end: int=" + formatKbShort(report.memEnd.internalFreeBytes) +
         " blk=" + formatKbShort(report.memEnd.largestInternalBlockBytes) +
         " cli=" + std::to_string(report.memEnd.activeHttpClients) +
         " tlsPsram=" + (report.memEnd.mbedtlsUsingPsram ? "1" : "0") + "\n\n";

  doc += "ALL STAGES:\n";
  for (size_t i = 0; i < ConnectionTestReport::STEP_COUNT; ++i) {
    const auto& step = report.steps[i];
    doc += "[" + std::string(stateWord(step.state)) + "] " + step.label;
    if (step.elapsedMs > 0) doc += " (" + formatElapsedShort(step.elapsedMs) + ")";
    if (!step.detail.empty()) doc += " - " + step.detail;
    doc += "\n";
  }

  doc += "\nYour local reading data and pending outbox remain saved on this device.\n";
  return doc;
}

std::string formatShortDeviceId(const std::string& fullDeviceId) {
  if (fullDeviceId.empty()) return "Unknown";
  std::string clean = sanitizeDiagAscii(fullDeviceId, 48);
  if (clean.size() <= 8) return clean;
  return "..." + clean.substr(clean.size() - 6);
}

std::string formatRelativeAge(const int64_t nowSec, const int64_t pastSec) {
  if (nowSec <= 0 || pastSec <= 0 || pastSec > nowSec + 300) return "Unknown";
  const int64_t diff = std::max<int64_t>(0, nowSec - pastSec);
  if (diff < 60) return "< 1 min";
  const int64_t mins = diff / 60;
  if (mins < 60) return std::to_string(mins) + " min";
  const int64_t hrs = mins / 60;
  const int64_t remMins = mins % 60;
  if (hrs < 48) {
    if (remMins == 0) return std::to_string(hrs) + " hr";
    return std::to_string(hrs) + "h " + std::to_string(remMins) + "m";
  }
  return std::to_string(hrs / 24) + " days";
}

std::string formatElapsedShort(const uint32_t elapsedMs) {
  char buf[24];
  if (elapsedMs < 1000U) {
    snprintf(buf, sizeof(buf), "%u ms", static_cast<unsigned>(elapsedMs));
  } else {
    snprintf(buf, sizeof(buf), "%.1f sec", static_cast<double>(elapsedMs) / 1000.0);
  }
  return buf;
}

#if defined(ENABLE_READBOOKY) && defined(ESP_PLATFORM)

ReadBookYDiagnostics& ReadBookYDiagnostics::getInstance() {
  static ReadBookYDiagnostics inst;
  return inst;
}

void ReadBookYDiagnostics::begin() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!loaded_) {
    ReadBookYStorage::ensureDirectories();
    loadFromDiskLocked();
    loaded_ = true;
  }
}

void ReadBookYDiagnostics::recordBoot() {
  bool shouldLog = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!loaded_) {
      ReadBookYStorage::ensureDirectories();
      loadFromDiskLocked();
      loaded_ = true;
    }
    if (!bootLogged_) {
      bootLogged_ = true;
      shouldLog = true;
    }
  }
  if (shouldLog) {
    const int64_t trustedSec = ReadBookYLog::currentTrustedTimeSec();
    const size_t pending = READBOOKY_OUTBOX.pendingCount();
    std::string meta = std::string("fw=") + READBOOKY_FIRMWARE_VERSION + ",code=" +
                       std::to_string(static_cast<int>(READBOOKY_FIRMWARE_VERSION_CODE)) +
                       ",clock=" + (trustedSec > 0 ? "trusted" : "untrusted") + ",pending=" + std::to_string(pending);
    READBOOKY_LOG.log(LogSeverity::Info, "BOOT", "RBY_INIT", "", "", meta);
  }
}

DiagnosticStatus ReadBookYDiagnostics::status() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return status_;
}

ReadBookYError ReadBookYDiagnostics::lastError() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return status_.lastError;
}

void ReadBookYDiagnostics::loadFromDiskLocked() {
  std::string raw;
  if (!ReadBookYStorage::readStringFile(DIAG_STATUS_PATH, 8192, raw)) return;

  JsonDocument doc(&PsramJsonAllocator::instance());
  if (deserializeJson(doc, raw)) return;

  status_.lastServerContactSec = doc["lastServerContactSec"] | 0LL;
  status_.lastServerContactUptimeMs = doc["lastServerContactUptimeMs"] | 0ULL;
  status_.lastServerContactOk = doc["lastServerContactOk"] | false;
  status_.lastServerContactHttp = doc["lastServerContactHttp"] | 0;
  status_.lastServerContactEndpoint = doc["lastServerContactEndpoint"] | "";

  status_.lastAuthSuccessSec = doc["lastAuthSuccessSec"] | 0LL;
  status_.lastAuthSuccessUptimeMs = doc["lastAuthSuccessUptimeMs"] | 0ULL;

  status_.lastSyncSuccessSec = doc["lastSyncSuccessSec"] | 0LL;
  status_.lastSyncSuccessUptimeMs = doc["lastSyncSuccessUptimeMs"] | 0ULL;
  status_.lastSyncRequestId = doc["lastSyncRequestId"] | "";
  status_.lastSyncDurationMs = doc["lastSyncDurationMs"] | 0U;
  status_.lastSyncResult = doc["lastSyncResult"] | "";
  status_.lastSyncUploaded = doc["lastSyncUploaded"] | 0U;
  status_.lastSyncAccepted = doc["lastSyncAccepted"] | 0U;
  status_.lastSyncRejected = doc["lastSyncRejected"] | 0U;
  status_.lastSyncDownloaded = doc["lastSyncDownloaded"] | 0U;

  status_.lastNotifSyncSec = doc["lastNotifSyncSec"] | 0LL;
  status_.lastNotifSyncUptimeMs = doc["lastNotifSyncUptimeMs"] | 0ULL;
  status_.lastNotifSyncOk = doc["lastNotifSyncOk"] | false;
  status_.lastNotifSyncHttp = doc["lastNotifSyncHttp"] | 0;
  status_.lastNotifRequestId = doc["lastNotifRequestId"] | "";
  status_.lastNotifErrorCode = doc["lastNotifErrorCode"] | "";

  JsonObjectConst eObj = doc["lastError"].as<JsonObjectConst>();
  if (!eObj.isNull()) {
    const std::string codeStr = eObj["code"] | "";
    const ErrorCode ec = parseErrorCodeString(codeStr);
    if (ec != ErrorCode::None) {
      const NetStage st = static_cast<NetStage>(eObj["stageId"] | 0);
      status_.lastError = makeError(ec, st, eObj["endpoint"] | "", eObj["requestId"] | "", eObj["httpStatus"] | 0,
                                    eObj["elapsedMs"] | 0U, eObj["detail"] | "", eObj["espErr"] | 0,
                                    eObj["sockErrno"] | 0, eObj["tlsErr"] | 0, eObj["tlsCertFlags"] | 0);
      status_.lastError.mbedtlsErr = eObj["mbedtlsErr"] | 0;
      status_.lastError.internalFreeBytes = eObj["internalFreeBytes"] | 0U;
      status_.lastError.largestInternalBlockBytes = eObj["largestInternalBlockBytes"] | 0U;
      status_.lastError.psramFreeBytes = eObj["psramFreeBytes"] | 0U;
      status_.lastError.timestampSec = eObj["timestampSec"] | 0LL;
      status_.lastError.uptimeMs = eObj["uptimeMs"] | 0ULL;
    }
  }
}

void ReadBookYDiagnostics::saveToDiskLocked() const {
  JsonDocument doc(&PsramJsonAllocator::instance());
  doc["lastServerContactSec"] = status_.lastServerContactSec;
  doc["lastServerContactUptimeMs"] = status_.lastServerContactUptimeMs;
  doc["lastServerContactOk"] = status_.lastServerContactOk;
  doc["lastServerContactHttp"] = status_.lastServerContactHttp;
  doc["lastServerContactEndpoint"] = status_.lastServerContactEndpoint;

  doc["lastAuthSuccessSec"] = status_.lastAuthSuccessSec;
  doc["lastAuthSuccessUptimeMs"] = status_.lastAuthSuccessUptimeMs;

  doc["lastSyncSuccessSec"] = status_.lastSyncSuccessSec;
  doc["lastSyncSuccessUptimeMs"] = status_.lastSyncSuccessUptimeMs;
  doc["lastSyncRequestId"] = status_.lastSyncRequestId;
  doc["lastSyncDurationMs"] = status_.lastSyncDurationMs;
  doc["lastSyncResult"] = status_.lastSyncResult;
  doc["lastSyncUploaded"] = status_.lastSyncUploaded;
  doc["lastSyncAccepted"] = status_.lastSyncAccepted;
  doc["lastSyncRejected"] = status_.lastSyncRejected;
  doc["lastSyncDownloaded"] = status_.lastSyncDownloaded;

  doc["lastNotifSyncSec"] = status_.lastNotifSyncSec;
  doc["lastNotifSyncUptimeMs"] = status_.lastNotifSyncUptimeMs;
  doc["lastNotifSyncOk"] = status_.lastNotifSyncOk;
  doc["lastNotifSyncHttp"] = status_.lastNotifSyncHttp;
  doc["lastNotifRequestId"] = status_.lastNotifRequestId;
  doc["lastNotifErrorCode"] = status_.lastNotifErrorCode;

  if (status_.lastError.hasError()) {
    JsonObject eObj = doc["lastError"].to<JsonObject>();
    eObj["code"] = status_.lastError.codeStr;
    eObj["stageId"] = static_cast<int>(status_.lastError.stage);
    eObj["stage"] = stageName(status_.lastError.stage);
    eObj["detail"] = sanitizeDiagAscii(redactSensitiveText(status_.lastError.detail), 140);
    eObj["endpoint"] = status_.lastError.endpoint;
    eObj["requestId"] = status_.lastError.requestId;
    eObj["httpStatus"] = status_.lastError.httpStatus;
    eObj["espErr"] = status_.lastError.espErr;
    eObj["sockErrno"] = status_.lastError.sockErrno;
    eObj["tlsErr"] = status_.lastError.tlsErr;
    eObj["mbedtlsErr"] = status_.lastError.mbedtlsErr;
    eObj["tlsCertFlags"] = status_.lastError.tlsCertFlags;
    eObj["elapsedMs"] = status_.lastError.elapsedMs;
    eObj["internalFreeBytes"] = status_.lastError.internalFreeBytes;
    eObj["largestInternalBlockBytes"] = status_.lastError.largestInternalBlockBytes;
    eObj["psramFreeBytes"] = status_.lastError.psramFreeBytes;
    eObj["timestampSec"] = status_.lastError.timestampSec;
    eObj["uptimeMs"] = status_.lastError.uptimeMs;
  }

  std::string serialized;
  serializeJson(doc, serialized);
  ReadBookYStorage::writeAtomicString(DIAG_STATUS_PATH, serialized);
}

void ReadBookYDiagnostics::recordServerContact(const bool ok, const int httpStatus, const std::string& endpoint,
                                               const uint32_t elapsedMs, const std::string& requestId) {
  (void)elapsedMs;
  (void)requestId;
  std::lock_guard<std::mutex> lock(mutex_);
  if (!loaded_) {
    loadFromDiskLocked();
    loaded_ = true;
  }
  status_.lastServerContactSec = ReadBookYLog::currentTrustedTimeSec();
  status_.lastServerContactUptimeMs = ReadBookYLog::currentUptimeMs();
  status_.lastServerContactOk = ok;
  status_.lastServerContactHttp = httpStatus;
  status_.lastServerContactEndpoint = sanitizeEndpointForLog(endpoint);
  saveToDiskLocked();
}

void ReadBookYDiagnostics::recordAuthSuccess() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!loaded_) {
    loadFromDiskLocked();
    loaded_ = true;
  }
  status_.lastAuthSuccessSec = ReadBookYLog::currentTrustedTimeSec();
  status_.lastAuthSuccessUptimeMs = ReadBookYLog::currentUptimeMs();
  saveToDiskLocked();
}

void ReadBookYDiagnostics::recordSyncResult(const bool ok, const std::string& requestId, const uint32_t durationMs,
                                            const uint32_t uploaded, const uint32_t accepted, const uint32_t rejected,
                                            const uint32_t downloaded, const bool resetRequired,
                                            const ReadBookYError& err) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!loaded_) {
      loadFromDiskLocked();
      loaded_ = true;
    }
    status_.lastSyncRequestId = requestId;
    status_.lastSyncDurationMs = durationMs;
    status_.lastSyncUploaded = uploaded;
    status_.lastSyncAccepted = accepted;
    status_.lastSyncRejected = rejected;
    status_.lastSyncDownloaded = downloaded;

    if (ok) {
      status_.lastSyncSuccessSec = ReadBookYLog::currentTrustedTimeSec();
      status_.lastSyncSuccessUptimeMs = ReadBookYLog::currentUptimeMs();
      status_.lastSyncResult = (rejected > 0) ? "partial_reject" : "success";
      if (rejected > 0 && err.hasError()) {
        status_.lastError = err;
      }
    } else {
      status_.lastSyncResult = "failed";
      if (err.hasError()) {
        status_.lastError = err;
      }
    }
    saveToDiskLocked();
  }

  std::string summary = "up=" + std::to_string(uploaded) + ",acc=" + std::to_string(accepted) +
                        ",rej=" + std::to_string(rejected) + ",dl=" + std::to_string(downloaded) +
                        (resetRequired ? ",reset=1" : "");
  if (ok && rejected == 0) {
    READBOOKY_LOG.log(LogSeverity::Info, "SYNC", "SYNC_OK", requestId, "/device/v1/sync", summary, durationMs, 200);
  } else if (ok && rejected > 0) {
    READBOOKY_LOG.logError("SYNC_PARTIAL_REJECT", err, summary);
  } else if (err.hasError()) {
    READBOOKY_LOG.logError("SYNC_FAIL", err, summary);
  }
}

void ReadBookYDiagnostics::recordNotificationSyncResult(const bool ok, const std::string& requestId,
                                                        const int httpStatus, const uint32_t elapsedMs,
                                                        const size_t returnedCount, const size_t unreadCount,
                                                        const ReadBookYError& err) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!loaded_) {
      loadFromDiskLocked();
      loaded_ = true;
    }
    status_.lastNotifSyncSec = ReadBookYLog::currentTrustedTimeSec();
    status_.lastNotifSyncUptimeMs = ReadBookYLog::currentUptimeMs();
    status_.lastNotifSyncOk = ok;
    status_.lastNotifSyncHttp = httpStatus;
    status_.lastNotifRequestId = isValidRequestId(requestId) ? requestId : "";
    status_.lastNotifErrorCode = ok ? "" : err.codeStr;
    if (!ok && err.hasError()) {
      status_.lastError = err;
    }
    saveToDiskLocked();
  }

  // Strictly metadata-only logging (NEVER log notification body/preview/comment text).
  const std::string meta =
      "returned=" + std::to_string(returnedCount) + ",unread=" + std::to_string(unreadCount);
  if (ok) {
    READBOOKY_LOG.log(LogSeverity::Info, "NOTIF", "NOTIF_SYNC_OK", requestId, "/device/v1/notifications", meta,
                      elapsedMs, httpStatus);
  } else if (err.hasError()) {
    READBOOKY_LOG.logError("NOTIF_SYNC_FAIL", err, meta);
  }
}

void ReadBookYDiagnostics::recordError(const char* event, const ReadBookYError& err, const std::string& extraResult) {
  if (!err.hasError()) return;
  ReadBookYError enriched = err;
  if (enriched.timestampSec == 0) enriched.timestampSec = ReadBookYLog::currentTrustedTimeSec();
  if (enriched.uptimeMs == 0) enriched.uptimeMs = ReadBookYLog::currentUptimeMs();

  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!loaded_) {
      loadFromDiskLocked();
      loaded_ = true;
    }
    status_.lastError = enriched;
    saveToDiskLocked();
  }
  READBOOKY_LOG.logError(event, enriched, extraResult);
}

void ReadBookYDiagnostics::clearLastError() {
  std::lock_guard<std::mutex> lock(mutex_);
  status_.lastError = {};
  saveToDiskLocked();
}

bool ReadBookYDiagnostics::runHardwareConnectionTest(
    ConnectionTestReport& outReport, const std::function<void(const ConnectionTestReport&)>& onProgress) {
  ReadBookYClient::configureTlsMemory();
  const std::string testId = generateRequestId('T');
  const MemoryTelemetry memStart = ReadBookYClient::captureMemoryTelemetry();
  const WifiLinkSnapshot wifiSnap = ReadBookYClient::captureWifiSnapshot();

  ReadBookYClient::recordNetworkTelemetry("CONN_TEST_START", testId, "/diagnostics/connection-test",
                                          NetStage::WifiCheck, "start");
  READBOOKY_LOG.log(LogSeverity::Info, "WIFI", "WIFI_STATE", testId, "", formatWifiDiagnosticLogLine(wifiSnap));

  std::string cachedIdToken;
  ConnectionTestProbes probes;

  probes.checkWifi = [&](std::string& detailOut, uint32_t& elapsedMsOut, ReadBookYError& errOut) -> bool {
    const uint64_t t0 = monotonicMs();
    const bool ok = evaluateWifiAssociationProbe(wifiSnap, detailOut, errOut);
    elapsedMsOut = elapsedSinceMs(t0);
    if (!ok) {
      errOut.requestId = testId;
      errOut.elapsedMs = elapsedMsOut;
      const MemoryTelemetry m = ReadBookYClient::captureMemoryTelemetry();
      errOut.internalFreeBytes = m.internalFreeBytes;
      errOut.largestInternalBlockBytes = m.largestInternalBlockBytes;
      errOut.psramFreeBytes = m.psramFreeBytes;
    }
    return ok;
  };

  probes.checkIp = [&](std::string& detailOut, uint32_t& elapsedMsOut, ReadBookYError& errOut) -> bool {
    const uint64_t t0 = monotonicMs();
    const bool ok = evaluateIpGatewayProbe(wifiSnap, detailOut, errOut);
    elapsedMsOut = elapsedSinceMs(t0);
    if (!ok) {
      errOut.requestId = testId;
      errOut.elapsedMs = elapsedMsOut;
      const MemoryTelemetry m = ReadBookYClient::captureMemoryTelemetry();
      errOut.internalFreeBytes = m.internalFreeBytes;
      errOut.largestInternalBlockBytes = m.largestInternalBlockBytes;
      errOut.psramFreeBytes = m.psramFreeBytes;
    }
    return ok;
  };

  probes.checkDns = [&](std::string& detailOut, uint32_t& elapsedMsOut, ReadBookYError& errOut) -> bool {
    const uint64_t t0 = monotonicMs();
    IPAddress resolved;
    const int ok = WiFi.hostByName("readbooky.social", resolved);
    elapsedMsOut = elapsedSinceMs(t0);
    if (!ok || static_cast<uint32_t>(resolved) == 0U) {
      errOut = makeError(ErrorCode::DnsFailed, NetStage::Dns, "readbooky.social", testId, 0, elapsedMsOut);
      const MemoryTelemetry m = ReadBookYClient::captureMemoryTelemetry();
      errOut.internalFreeBytes = m.internalFreeBytes;
      errOut.largestInternalBlockBytes = m.largestInternalBlockBytes;
      errOut.psramFreeBytes = m.psramFreeBytes;
      READBOOKY_LOG.logError("DNS_LOOKUP_FAIL", errOut);
      return false;
    }
    detailOut = std::string(resolved.toString().c_str()) + " " + formatElapsedShort(elapsedMsOut);
    READBOOKY_LOG.log(LogSeverity::Info, "DNS", "DNS_LOOKUP_OK", testId, "readbooky.social",
                      resolved.toString().c_str(), elapsedMsOut);
    return true;
  };

  probes.checkClock = [&](std::string& detailOut, uint32_t& elapsedMsOut, ReadBookYError& errOut) -> bool {
    const uint64_t t0 = monotonicMs();
    int64_t nowSec = trustedtime::trustedNow();
    if (nowSec == 0) {
      READBOOKY_LOG.log(LogSeverity::Info, "TIME", "NTP_SYNC_START", testId);
      trustedtime::syncNow(CLOCK_SYNC_TIMEOUT_MS);
      nowSec = trustedtime::trustedNow();
    }
    elapsedMsOut = elapsedSinceMs(t0);
    if (nowSec == 0) {
      errOut = makeError(ErrorCode::NtpSyncFailed, NetStage::ClockSync, "pool.ntp.org", testId, 0, elapsedMsOut);
      const MemoryTelemetry m = ReadBookYClient::captureMemoryTelemetry();
      errOut.internalFreeBytes = m.internalFreeBytes;
      errOut.largestInternalBlockBytes = m.largestInternalBlockBytes;
      errOut.psramFreeBytes = m.psramFreeBytes;
      READBOOKY_LOG.logError("NTP_SYNC_FAIL", errOut);
      return false;
    }
    detailOut = "Trusted";
    return true;
  };

  probes.checkTls = [&](std::string& detailOut, uint32_t& elapsedMsOut, ReadBookYError& errOut) -> bool {
    const std::string probeUrl = std::string(READBOOKY_API_BASE_URL) + "/diagnostics/ping";
    const bool ok = ReadBookYClient::probeTls(probeUrl, elapsedMsOut, errOut, testId);
    if (!ok) return false;
    detailOut = formatElapsedShort(elapsedMsOut);
    return true;
  };

  probes.checkAuth = [&](std::string& detailOut, uint32_t& elapsedMsOut, ReadBookYError& errOut) -> bool {
    const uint64_t t0 = monotonicMs();
    ReadBookYClient::recordNetworkTelemetry("CONN_TEST_AUTH_PRE", testId, "securetoken.googleapis.com",
                                            NetStage::AuthRefresh, "start");
    if (!READBOOKY_AUTH.isSignedIn()) {
      elapsedMsOut = elapsedSinceMs(t0);
      errOut = makeError(ErrorCode::AuthNotSignedIn, NetStage::AuthRefresh, "", testId, 0, elapsedMsOut);
      const MemoryTelemetry m = ReadBookYClient::captureMemoryTelemetry();
      errOut.internalFreeBytes = m.internalFreeBytes;
      errOut.largestInternalBlockBytes = m.largestInternalBlockBytes;
      errOut.psramFreeBytes = m.psramFreeBytes;
      return false;
    }
    std::string authErrMsg;
    const bool ok = READBOOKY_AUTH.ensureIdToken(cachedIdToken, authErrMsg);
    elapsedMsOut = elapsedSinceMs(t0);
    ReadBookYClient::recordNetworkTelemetry("CONN_TEST_AUTH_POST", testId, "securetoken.googleapis.com",
                                            NetStage::AuthRefresh, ok ? "ok" : "fail");
    if (!ok) {
      errOut = READBOOKY_AUTH.lastError();
      if (!errOut.hasError()) {
        errOut = makeError(ErrorCode::AuthRefreshFailed, NetStage::AuthRefresh, "", testId, 0, elapsedMsOut,
                           authErrMsg);
      }
      return false;
    }
    detailOut = "Token valid";
    return true;
  };

  probes.checkServerPing = [&](const std::string& reqId, std::string& detailOut, uint32_t& elapsedMsOut,
                               ReadBookYError& errOut) -> bool {
    const std::string url = std::string(READBOOKY_API_BASE_URL) + "/diagnostics/ping";
    ReadBookYClient::recordNetworkTelemetry("CONN_TEST_PING_PRE", reqId, url, NetStage::TcpConnect, "start");
    HttpRequestOptions opts;
    opts.requestId = reqId;
    opts.errorContext = ErrorCategory::Network;
    HttpResponse res = ReadBookYClient::getJson(url, cachedIdToken, opts);
    elapsedMsOut = res.elapsedMs;
    ReadBookYClient::recordNetworkTelemetry("CONN_TEST_PING_POST", reqId, url, res.stage, res.ok() ? "ok" : "fail",
                                            res.ok() ? nullptr : &res.diagError);
    if (!res.ok()) {
      errOut = res.diagError.hasError()
                   ? res.diagError
                   : makeError(classifyHttpStatus(res.statusCode), NetStage::ReadResponse, url, reqId, res.statusCode,
                               res.elapsedMs);
      return false;
    }
    JsonDocument doc(&PsramJsonAllocator::instance());
    if (deserializeJson(doc, res.body) || !(doc["ok"] | false)) {
      errOut = makeError(ErrorCode::InvalidServerResponse, NetStage::ParseResponse, url, reqId, res.statusCode,
                         res.elapsedMs, "Unexpected ping response (possible captive portal)");
      return false;
    }
    detailOut = "HTTP " + std::to_string(res.statusCode) + ", " + formatElapsedShort(res.elapsedMs);
    return true;
  };

  // Stage 8: Strictly read-only Sync API reachability probe (/library?limit=1).
  // NEVER touches, dequeues, acknowledges, or mutates local outbox or cursors.
  probes.checkSyncApi = [&](const std::string& reqId, std::string& detailOut, uint32_t& elapsedMsOut,
                            ReadBookYError& errOut) -> bool {
    const std::string url = std::string(READBOOKY_API_BASE_URL) + "/library?limit=1";
    ReadBookYClient::recordNetworkTelemetry("CONN_TEST_SYNCAPI_PRE", reqId, url, NetStage::TcpConnect, "start");
    HttpRequestOptions opts;
    opts.requestId = reqId;
    opts.errorContext = ErrorCategory::Sync;
    HttpResponse res = ReadBookYClient::getJson(url, cachedIdToken, opts);
    elapsedMsOut = res.elapsedMs;
    ReadBookYClient::recordNetworkTelemetry("CONN_TEST_SYNCAPI_POST", reqId, url, res.stage, res.ok() ? "ok" : "fail",
                                            res.ok() ? nullptr : &res.diagError);
    if (!res.ok()) {
      errOut = res.diagError.hasError()
                   ? res.diagError
                   : makeError(classifyHttpStatus(res.statusCode, ErrorCategory::Sync), NetStage::ReadResponse, url,
                               reqId, res.statusCode, res.elapsedMs);
      return false;
    }
    JsonDocument doc(&PsramJsonAllocator::instance());
    if (deserializeJson(doc, res.body) || doc["books"].isNull()) {
      errOut = makeError(ErrorCode::InvalidServerResponse, NetStage::ParseResponse, url, reqId, res.statusCode,
                         res.elapsedMs);
      return false;
    }
    detailOut = formatElapsedShort(res.elapsedMs);
    return true;
  };

  const bool passed = runConnectionTestStateMachine(probes, outReport, onProgress, testId);
  ReadBookYAuth::secureScrub(cachedIdToken);

  outReport.wifiSnapshot = wifiSnap;
  outReport.memStart = memStart;
  outReport.memEnd = ReadBookYClient::captureMemoryTelemetry();

  if (passed) {
    ReadBookYClient::recordNetworkTelemetry("CONN_TEST_PASS", outReport.testId, "/diagnostics/connection-test",
                                            NetStage::None, "8/8_ok");
  } else {
    recordError("CONN_TEST_FAIL", outReport.failureError, "test=" + outReport.testId);
  }
  return passed;
}

bool ReadBookYDiagnostics::runHardwareSyncTest(SyncTestReport& outReport,
                                               const std::function<void(const char* stageText)>& onStage) {
  return READBOOKY_SYNC.runSyncTest(outReport, onStage);
}

#endif  // ENABLE_READBOOKY && ESP_PLATFORM

}  // namespace readbooky
