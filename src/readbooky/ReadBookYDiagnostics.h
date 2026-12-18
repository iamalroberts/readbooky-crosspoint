#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "ReadBookYConfig.h"
#include "ReadBookYErrors.h"

namespace readbooky {

struct DiagnosticStatus {
  int64_t lastServerContactSec = 0;
  uint64_t lastServerContactUptimeMs = 0;
  bool lastServerContactOk = false;
  int lastServerContactHttp = 0;
  std::string lastServerContactEndpoint;

  int64_t lastAuthSuccessSec = 0;
  uint64_t lastAuthSuccessUptimeMs = 0;

  int64_t lastSyncSuccessSec = 0;
  uint64_t lastSyncSuccessUptimeMs = 0;
  std::string lastSyncRequestId;
  uint32_t lastSyncDurationMs = 0;
  std::string lastSyncResult;  // "success" | "partial_reject" | "failed" | ""
  uint32_t lastSyncUploaded = 0;
  uint32_t lastSyncAccepted = 0;
  uint32_t lastSyncRejected = 0;
  uint32_t lastSyncDownloaded = 0;

  int64_t lastNotifSyncSec = 0;
  uint64_t lastNotifSyncUptimeMs = 0;
  bool lastNotifSyncOk = false;
  int lastNotifSyncHttp = 0;
  std::string lastNotifRequestId;
  std::string lastNotifErrorCode;

  ReadBookYError lastError;
};

enum class ConnectionStepId : uint8_t {
  Wifi = 0,
  Ip = 1,
  Dns = 2,
  Clock = 3,
  Tls = 4,
  Auth = 5,
  ServerPing = 6,
  SyncApi = 7,
  Count = 8,
};

enum class ConnectionStepState : uint8_t {
  Pending = 0,
  Running = 1,
  Passed = 2,
  Failed = 3,
  Skipped = 4,
};

struct ConnectionStepResult {
  ConnectionStepId id = ConnectionStepId::Wifi;
  const char* label = "";
  ConnectionStepState state = ConnectionStepState::Pending;
  std::string detail;
  uint32_t elapsedMs = 0;
  ReadBookYError error;
};

struct ConnectionTestReport {
  static constexpr size_t STEP_COUNT = static_cast<size_t>(ConnectionStepId::Count);

  std::string testId;
  bool allPassed = false;
  bool completed = false;
  int failedStepIndex = -1;
  ConnectionStepResult steps[STEP_COUNT];
  ReadBookYError failureError;
  WifiLinkSnapshot wifiSnapshot;
  MemoryTelemetry memStart;
  MemoryTelemetry memEnd;

  ConnectionTestReport();
};

// Pure injectable probes so the 8-stage Connection Test state machine is 100% unit-testable
// off-device and wired directly to X4 Pro hardware on ESP32.
struct ConnectionTestProbes {
  using ProbeFn = std::function<bool(std::string& detailOut, uint32_t& elapsedMsOut, ReadBookYError& errOut)>;
  using RequestProbeFn = std::function<bool(const std::string& requestId, std::string& detailOut,
                                            uint32_t& elapsedMsOut, ReadBookYError& errOut)>;

  ProbeFn checkWifi;
  ProbeFn checkIp;
  ProbeFn checkDns;
  ProbeFn checkClock;
  ProbeFn checkTls;
  ProbeFn checkAuth;
  RequestProbeFn checkServerPing;
  RequestProbeFn checkSyncApi;
};

struct SyncTestReport {
  std::string testId;
  std::string requestId;
  bool ok = false;
  size_t pendingBefore = 0;
  size_t pendingAfter = 0;
  uint32_t uploaded = 0;
  uint32_t accepted = 0;
  uint32_t rejected = 0;
  uint32_t changesReturned = 0;
  bool resetRequired = false;
  int httpStatus = 0;
  uint32_t elapsedMs = 0;
  std::string stageSummary;
  ReadBookYError error;
};

// Pure C++17 helpers, Wi-Fi stage evaluators, connection-test runner, & report formatter
const char* connectionStepLabel(ConnectionStepId id);
bool evaluateWifiAssociationProbe(const WifiLinkSnapshot& snap, std::string& detailOut, ReadBookYError& errOut);
bool evaluateIpGatewayProbe(const WifiLinkSnapshot& snap, std::string& detailOut, ReadBookYError& errOut);
bool runConnectionTestStateMachine(const ConnectionTestProbes& probes, ConnectionTestReport& report,
                                   const std::function<void(const ConnectionTestReport&)>& onProgress = nullptr,
                                   const std::string& testIdOverride = "",
                                   const std::function<std::string()>& requestIdFactory = nullptr);
std::string formatConnectionTestReportDocument(const ConnectionTestReport& report, const std::string& firmwareVersion,
                                               const std::string& shortDeviceId);

std::string formatShortDeviceId(const std::string& fullDeviceId);
std::string formatRelativeAge(int64_t nowSec, int64_t pastSec);
std::string formatElapsedShort(uint32_t elapsedMs);

#if defined(ENABLE_READBOOKY) && defined(ESP_PLATFORM)
// Thread-safe ESP32 singleton tracking persistent last-known-good state (`/.readbooky/diagnostics.json`)
// and orchestrating on-device Connection Test and Sync Test flows.
class ReadBookYDiagnostics {
 public:
  static ReadBookYDiagnostics& getInstance();

  void begin();
  DiagnosticStatus status() const;
  ReadBookYError lastError() const;

  void recordBoot();
  void recordServerContact(bool ok, int httpStatus, const std::string& endpoint, uint32_t elapsedMs,
                           const std::string& requestId);
  void recordAuthSuccess();
  void recordSyncResult(bool ok, const std::string& requestId, uint32_t durationMs, uint32_t uploaded,
                        uint32_t accepted, uint32_t rejected, uint32_t downloaded, bool resetRequired,
                        const ReadBookYError& err);
  void recordNotificationSyncResult(bool ok, const std::string& requestId, int httpStatus, uint32_t elapsedMs,
                                    size_t returnedCount, size_t unreadCount, const ReadBookYError& err);
  void recordError(const char* event, const ReadBookYError& err, const std::string& extraResult = "");
  void clearLastError();

  // Executes the 8-stage progressive Connection Test on X4 Pro hardware.
  bool runHardwareConnectionTest(ConnectionTestReport& outReport,
                                 const std::function<void(const ConnectionTestReport&)>& onProgress = nullptr);

  // Executes a live Sync Test (never drops pending outbox ops on failure).
  bool runHardwareSyncTest(SyncTestReport& outReport,
                           const std::function<void(const char* stageText)>& onStage = nullptr);

 private:
  ReadBookYDiagnostics() = default;
  void loadFromDiskLocked();
  void saveToDiskLocked() const;

  mutable std::mutex mutex_;
  bool loaded_ = false;
  bool bootLogged_ = false;
  DiagnosticStatus status_;
};

#define READBOOKY_DIAG readbooky::ReadBookYDiagnostics::getInstance()
#endif

}  // namespace readbooky
