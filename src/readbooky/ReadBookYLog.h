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

enum class LogSeverity : uint8_t {
  Info = 0,
  Warn = 1,
  Error = 2,
};

struct DiagnosticLogRecord {
  int64_t timestampSec = 0;  // 0 if system clock was not trusted when logged
  uint64_t uptimeMs = 0;
  LogSeverity severity = LogSeverity::Info;
  std::string category;      // e.g. "WIFI", "DNS", "TIME", "AUTH", "HTTP", "SYNC", "DL", "PAGE", "OTA", "BOOT"
  std::string event;         // e.g. "SYNC_START", "HTTP_POST", "SYNC_FAIL"
  std::string errorCode;     // e.g. "RBY-NET-204" (empty on INFO)
  std::string requestId;     // e.g. "R7K2M9"
  std::string endpoint;      // path/host only (never query secrets)
  std::string stage;         // e.g. "read_response"
  std::string result;        // short sanitized summary (e.g. "ok", "uploaded=2,downloaded=1")
  int httpStatus = 0;
  uint32_t elapsedMs = 0;
  int espErr = 0;
  int sockErrno = 0;
  int tlsErr = 0;
  int mbedtlsErr = 0;
};

// Injectable filesystem operations so the rotating log engine can be unit-tested
// natively on desktop filesystems and bound to HalStorage on ESP32.
struct LogStorageOps {
  std::function<bool(const std::string& path)> exists;
  std::function<size_t(const std::string& path)> fileSize;
  std::function<bool(const std::string& path, const std::string& data)> append;
  std::function<bool(const std::string& path)> remove;
  std::function<bool(const std::string& fromPath, const std::string& toPath)> rename;
  std::function<bool(const std::string& path, size_t maxBytes, std::string& out)> readAll;
};

// Pure C++17 fixed-size rotating diagnostic log engine.
// Manages `<baseDir>/diagnostic-0.log` .. `diagnostic-(N-1).log`, never exceeding
// `fileCount * maxFileBytes` (default 3 x 48 KB = 144 KB forever).
class DiagnosticLogEngine {
 public:
  DiagnosticLogEngine(std::string baseDir, size_t maxFileBytes, size_t fileCount, LogStorageOps ops);

  std::string logPath(size_t index) const;
  size_t maxFileBytes() const { return maxFileBytes_; }
  size_t fileCount() const { return fileCount_; }
  size_t maxTotalBytes() const { return maxFileBytes_ * fileCount_; }

  bool append(const DiagnosticLogRecord& record);
  bool readRecentErrors(std::vector<DiagnosticLogRecord>& out, size_t maxCount = DIAG_RECENT_ERRORS_LIMIT) const;
  bool readRecentRecords(std::vector<DiagnosticLogRecord>& out, size_t maxCount = 40) const;

  static std::string formatUptime(uint64_t uptimeMs);
  static std::string formatUtcTimestamp(int64_t epochSec);
  static std::string formatLine(const DiagnosticLogRecord& record);
  static bool parseLine(const std::string& line, DiagnosticLogRecord& out);

 private:
  void rotateIfNeeded(size_t incomingBytes);

  std::string baseDir_;
  size_t maxFileBytes_;
  size_t fileCount_;
  LogStorageOps ops_;
};

#if defined(ENABLE_READBOOKY) && defined(ESP_PLATFORM)
// Thread-safe ESP32 singleton bound to HalStorage (`/.readbooky/logs/diagnostic-{0,1,2}.log`).
class ReadBookYLog {
 public:
  static ReadBookYLog& getInstance();

  void begin();
  void log(LogSeverity severity, const char* category, const char* event, const std::string& requestId = "",
           const std::string& endpoint = "", const std::string& result = "", uint32_t elapsedMs = 0,
           int httpStatus = 0, const std::string& errorCode = "", const std::string& stage = "", int espErr = 0,
           int sockErrno = 0, int tlsErr = 0, int mbedtlsErr = 0);
  void logError(const char* event, const ReadBookYError& err, const std::string& extraResult = "");

  bool readRecentErrors(std::vector<DiagnosticLogRecord>& out, size_t maxCount = DIAG_RECENT_ERRORS_LIMIT);

  static uint64_t currentUptimeMs();
  static int64_t currentTrustedTimeSec();

 private:
  ReadBookYLog() = default;
  void ensureEngineLocked();

  mutable std::mutex mutex_;
  bool initialized_ = false;
  DiagnosticLogEngine* engine_ = nullptr;
};

#define READBOOKY_LOG readbooky::ReadBookYLog::getInstance()
#endif

}  // namespace readbooky
