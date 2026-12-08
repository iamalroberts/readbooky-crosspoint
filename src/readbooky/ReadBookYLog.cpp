#include "ReadBookYLog.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <utility>

#if defined(ENABLE_READBOOKY) && defined(ESP_PLATFORM)
#include <HalStorage.h>
#include <Logging.h>
#include <TrustedTime.h>
#include <esp_timer.h>

#include "ReadBookYStorage.h"
#endif

namespace readbooky {

namespace {

constexpr size_t MAX_LOG_LINE_BYTES = 256;

const char* severityStr(const LogSeverity sev) {
  switch (sev) {
    case LogSeverity::Warn:
      return "WARN";
    case LogSeverity::Error:
      return "ERROR";
    case LogSeverity::Info:
    default:
      return "INFO";
  }
}

bool parseSeverity(const std::string& s, LogSeverity& out) {
  if (s == "INFO") {
    out = LogSeverity::Info;
    return true;
  }
  if (s == "WARN") {
    out = LogSeverity::Warn;
    return true;
  }
  if (s == "ERROR") {
    out = LogSeverity::Error;
    return true;
  }
  return false;
}

// Sanitizes a token value so it stays single-line, space-free, redacted, and pure ASCII.
std::string sanitizeTokenValue(const std::string& raw, const size_t maxLen) {
  std::string clean = sanitizeDiagAscii(redactSensitiveText(raw), maxLen);
  for (char& c : clean) {
    if (c == ' ' || c == '\n' || c == '\r' || c == '\t') c = '_';
  }
  return clean;
}

bool isValidIsoDate(const std::string& dateStr, const std::string& timeStr, int64_t& epochOut) {
  epochOut = 0;
  if (dateStr.size() != 10 || timeStr.size() != 8) return false;
  if (dateStr[4] != '-' || dateStr[7] != '-' || timeStr[2] != ':' || timeStr[5] != ':') return false;
  const int year = std::atoi(dateStr.substr(0, 4).c_str());
  const int mon = std::atoi(dateStr.substr(5, 2).c_str());
  const int day = std::atoi(dateStr.substr(8, 2).c_str());
  const int hour = std::atoi(timeStr.substr(0, 2).c_str());
  const int min = std::atoi(timeStr.substr(3, 2).c_str());
  const int sec = std::atoi(timeStr.substr(6, 2).c_str());
  if (year < 2020 || year > 2100 || mon < 1 || mon > 12 || day < 1 || day > 31 || hour < 0 || hour > 23 || min < 0 ||
      min > 59 || sec < 0 || sec > 59) {
    return false;
  }
  // Civil-from-days inverse (Howard Hinnant algorithm) - portable UTC epoch with no TZ dependency.
  int64_t y = year - (mon <= 2 ? 1 : 0);
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const int64_t yoe = y - era * 400;
  const int64_t m = mon;
  const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  const int64_t days = era * 146097 + doe - 719468;
  epochOut = days * 86400LL + hour * 3600LL + min * 60LL + sec;
  return epochOut > 0;
}

uint64_t parseUptimeToken(const std::string& val) {
  if (val.size() < 8) return 0;
  const size_t c1 = val.find(':');
  if (c1 == std::string::npos) return 0;
  const size_t c2 = val.find(':', c1 + 1);
  if (c2 == std::string::npos) return 0;
  const uint64_t h = static_cast<uint64_t>(std::strtoull(val.substr(0, c1).c_str(), nullptr, 10));
  const uint64_t m = static_cast<uint64_t>(std::strtoull(val.substr(c1 + 1, c2 - c1 - 1).c_str(), nullptr, 10));
  const uint64_t s = static_cast<uint64_t>(std::strtoull(val.substr(c2 + 1).c_str(), nullptr, 10));
  return (h * 3600ULL + m * 60ULL + s) * 1000ULL;
}

}  // namespace

DiagnosticLogEngine::DiagnosticLogEngine(std::string baseDir, const size_t maxFileBytes, const size_t fileCount,
                                         LogStorageOps ops)
    : baseDir_(std::move(baseDir)),
      maxFileBytes_(std::max<size_t>(512, maxFileBytes)),
      fileCount_(std::max<size_t>(1, fileCount)),
      ops_(std::move(ops)) {}

std::string DiagnosticLogEngine::logPath(const size_t index) const {
  return baseDir_ + "/diagnostic-" + std::to_string(index) + ".log";
}

std::string DiagnosticLogEngine::formatUptime(const uint64_t uptimeMs) {
  const uint64_t totalSec = uptimeMs / 1000ULL;
  const uint64_t hours = totalSec / 3600ULL;
  const uint64_t mins = (totalSec % 3600ULL) / 60ULL;
  const uint64_t secs = totalSec % 60ULL;
  char buf[24];
  snprintf(buf, sizeof(buf), "%02llu:%02llu:%02llu", static_cast<unsigned long long>(hours),
           static_cast<unsigned long long>(mins), static_cast<unsigned long long>(secs));
  return buf;
}

std::string DiagnosticLogEngine::formatUtcTimestamp(const int64_t epochSec) {
  if (epochSec <= 0) return "UNTRUSTED_TIME";
  // Portable days -> civil date (Howard Hinnant algorithm) so Windows & ESP32 match identically.
  const int64_t days = epochSec / 86400LL;
  const int64_t rem = epochSec % 86400LL;
  const int64_t z = days + 719468LL;
  const int64_t era = (z >= 0 ? z : z - 146096LL) / 146097LL;
  const int64_t doe = z - era * 146097LL;
  const int64_t yoe = (doe - doe / 1460LL + doe / 36524LL - doe / 146096LL) / 365LL;
  int64_t y = yoe + era * 400LL;
  const int64_t doy = doe - (365LL * yoe + yoe / 4LL - yoe / 100LL);
  const int64_t mp = (5LL * doy + 2LL) / 153LL;
  const int64_t d = doy - (153LL * mp + 2LL) / 5LL + 1LL;
  const int64_t m = mp + (mp < 10LL ? 3LL : -9LL);
  y += (m <= 2LL ? 1LL : 0LL);

  const int hour = static_cast<int>(rem / 3600LL);
  const int min = static_cast<int>((rem % 3600LL) / 60LL);
  const int sec = static_cast<int>(rem % 60LL);

  char buf[28];
  snprintf(buf, sizeof(buf), "%04lld-%02lld-%02lld %02d:%02d:%02d", static_cast<long long>(y),
           static_cast<long long>(m), static_cast<long long>(d), hour, min, sec);
  return buf;
}

std::string DiagnosticLogEngine::formatLine(const DiagnosticLogRecord& rec) {
  std::string line;
  line.reserve(160);
  line += formatUtcTimestamp(rec.timestampSec);
  line += " uptime=";
  line += formatUptime(rec.uptimeMs);
  line += " ";
  line += severityStr(rec.severity);

  const std::string cat = sanitizeTokenValue(rec.category.empty() ? "GEN" : rec.category, 12);
  const std::string evt = sanitizeTokenValue(rec.event.empty() ? "EVENT" : rec.event, 28);
  line += " ";
  line += cat;
  line += " ";
  line += evt;

  if (!rec.errorCode.empty()) {
    line += " code=";
    line += sanitizeTokenValue(rec.errorCode, 20);
  }
  if (!rec.requestId.empty()) {
    line += " request=";
    line += sanitizeTokenValue(rec.requestId, 24);
  }
  if (!rec.endpoint.empty()) {
    line += " endpoint=";
    line += sanitizeTokenValue(sanitizeEndpointForLog(rec.endpoint), 56);
  }
  if (!rec.stage.empty()) {
    line += " stage=";
    line += sanitizeTokenValue(rec.stage, 24);
  }
  if (rec.httpStatus > 0) {
    line += " http=" + std::to_string(rec.httpStatus);
  }
  if (rec.elapsedMs > 0) {
    line += " elapsedMs=" + std::to_string(rec.elapsedMs);
  }
  if (rec.espErr != 0) {
    char hexBuf[24];
    snprintf(hexBuf, sizeof(hexBuf), " esp=0x%x", static_cast<unsigned>(rec.espErr));
    line += hexBuf;
  }
  if (rec.sockErrno != 0) {
    line += " errno=" + std::to_string(rec.sockErrno);
  }
  if (rec.tlsErr != 0) {
    char hexBuf[24];
    snprintf(hexBuf, sizeof(hexBuf), " tls=0x%x", static_cast<unsigned>(rec.tlsErr));
    line += hexBuf;
  }
  if (rec.mbedtlsErr != 0) {
    line += " mbedtls=" + formatHexCode(rec.mbedtlsErr, true);
  }
  if (!rec.result.empty()) {
    line += " res=";
    line += sanitizeTokenValue(rec.result, 112);
  }

  if (line.size() > MAX_LOG_LINE_BYTES - 1) {
    line.resize(MAX_LOG_LINE_BYTES - 1);
  }
  line.push_back('\n');
  return line;
}

bool DiagnosticLogEngine::parseLine(const std::string& rawLine, DiagnosticLogRecord& out) {
  out = {};
  std::string line = rawLine;
  while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
  if (line.size() < 20) return false;

  // Split by single ASCII spaces
  std::vector<std::string> tokens;
  size_t pos = 0;
  while (pos < line.size()) {
    while (pos < line.size() && line[pos] == ' ') ++pos;
    if (pos >= line.size()) break;
    const size_t next = line.find(' ', pos);
    if (next == std::string::npos) {
      tokens.push_back(line.substr(pos));
      break;
    }
    tokens.push_back(line.substr(pos, next - pos));
    pos = next + 1;
  }
  if (tokens.size() < 4) return false;

  size_t idx = 0;
  if (tokens[0] == "UNTRUSTED_TIME") {
    out.timestampSec = 0;
    idx = 1;
  } else {
    if (tokens.size() < 5) return false;
    int64_t parsedEpoch = 0;
    if (!isValidIsoDate(tokens[0], tokens[1], parsedEpoch)) return false;
    out.timestampSec = parsedEpoch;
    idx = 2;
  }

  if (idx + 3 > tokens.size()) return false;
  if (tokens[idx].rfind("uptime=", 0) != 0) return false;
  out.uptimeMs = parseUptimeToken(tokens[idx].substr(7));
  ++idx;

  if (!parseSeverity(tokens[idx], out.severity)) return false;
  ++idx;

  out.category = tokens[idx++];
  if (idx >= tokens.size()) return false;
  out.event = tokens[idx++];

  for (; idx < tokens.size(); ++idx) {
    const std::string& tok = tokens[idx];
    const size_t eq = tok.find('=');
    if (eq == std::string::npos || eq == 0) continue;
    const std::string key = tok.substr(0, eq);
    const std::string val = tok.substr(eq + 1);
    if (key == "code") out.errorCode = val;
    else if (key == "request") out.requestId = val;
    else if (key == "endpoint") out.endpoint = val;
    else if (key == "stage") out.stage = val;
    else if (key == "http") out.httpStatus = std::atoi(val.c_str());
    else if (key == "elapsedMs") out.elapsedMs = static_cast<uint32_t>(std::strtoul(val.c_str(), nullptr, 10));
    else if (key == "esp") out.espErr = static_cast<int>(std::strtoul(val.c_str(), nullptr, 0));
    else if (key == "errno") out.sockErrno = std::atoi(val.c_str());
    else if (key == "tls") out.tlsErr = static_cast<int>(std::strtoul(val.c_str(), nullptr, 0));
    else if (key == "mbedtls") out.mbedtlsErr = static_cast<int>(std::strtol(val.c_str(), nullptr, 0));
    else if (key == "res") out.result = val;
  }
  return !out.category.empty() && !out.event.empty();
}

void DiagnosticLogEngine::rotateIfNeeded(const size_t incomingBytes) {
  if (!ops_.exists || !ops_.fileSize) return;
  const std::string currentPath = logPath(0);
  if (!ops_.exists(currentPath)) return;
  const size_t curSize = ops_.fileSize(currentPath);
  if (curSize + incomingBytes <= maxFileBytes_) return;

  if (fileCount_ == 1) {
    if (ops_.remove) ops_.remove(currentPath);
    return;
  }

  // Delete oldest file first, then shift (N-2 -> N-1, ..., 0 -> 1).
  const std::string oldestPath = logPath(fileCount_ - 1);
  if (ops_.remove && ops_.exists(oldestPath)) {
    ops_.remove(oldestPath);
  }
  for (size_t i = fileCount_ - 1; i > 0; --i) {
    const std::string src = logPath(i - 1);
    const std::string dst = logPath(i);
    if (ops_.exists(src)) {
      if (ops_.remove && ops_.exists(dst)) ops_.remove(dst);
      if (ops_.rename) ops_.rename(src, dst);
    }
  }
}

bool DiagnosticLogEngine::append(const DiagnosticLogRecord& record) {
  if (!ops_.append) return false;
  const std::string line = formatLine(record);
  rotateIfNeeded(line.size());
  return ops_.append(logPath(0), line);
}

bool DiagnosticLogEngine::readRecentRecords(std::vector<DiagnosticLogRecord>& out, const size_t maxCount) const {
  out.clear();
  if (!ops_.exists || !ops_.readAll || maxCount == 0) return false;

  for (size_t fileIdx = 0; fileIdx < fileCount_ && out.size() < maxCount; ++fileIdx) {
    const std::string path = logPath(fileIdx);
    if (!ops_.exists(path)) continue;

    std::string raw;
    if (!ops_.readAll(path, maxFileBytes_ + 1024U, raw) || raw.empty()) continue;

    // Split lines and scan newest-first (from bottom of file upwards)
    std::vector<std::string> lines;
    size_t pos = 0;
    while (pos < raw.size()) {
      const size_t nl = raw.find('\n', pos);
      if (nl == std::string::npos) {
        lines.push_back(raw.substr(pos));
        break;
      }
      lines.push_back(raw.substr(pos, nl - pos));
      pos = nl + 1;
    }

    for (size_t k = lines.size(); k > 0 && out.size() < maxCount; --k) {
      DiagnosticLogRecord rec;
      if (parseLine(lines[k - 1], rec)) {
        out.push_back(std::move(rec));
      }
    }
  }
  return true;
}

bool DiagnosticLogEngine::readRecentErrors(std::vector<DiagnosticLogRecord>& out, const size_t maxCount) const {
  out.clear();
  if (!ops_.exists || !ops_.readAll || maxCount == 0) return false;

  for (size_t fileIdx = 0; fileIdx < fileCount_ && out.size() < maxCount; ++fileIdx) {
    const std::string path = logPath(fileIdx);
    if (!ops_.exists(path)) continue;

    std::string raw;
    if (!ops_.readAll(path, maxFileBytes_ + 1024U, raw) || raw.empty()) continue;

    std::vector<std::string> lines;
    size_t pos = 0;
    while (pos < raw.size()) {
      const size_t nl = raw.find('\n', pos);
      if (nl == std::string::npos) {
        lines.push_back(raw.substr(pos));
        break;
      }
      lines.push_back(raw.substr(pos, nl - pos));
      pos = nl + 1;
    }

    for (size_t k = lines.size(); k > 0 && out.size() < maxCount; --k) {
      DiagnosticLogRecord rec;
      if (parseLine(lines[k - 1], rec) && (rec.severity == LogSeverity::Error || !rec.errorCode.empty())) {
        out.push_back(std::move(rec));
      }
    }
  }
  return true;
}

#if defined(ENABLE_READBOOKY) && defined(ESP_PLATFORM)

ReadBookYLog& ReadBookYLog::getInstance() {
  static ReadBookYLog inst;
  return inst;
}

uint64_t ReadBookYLog::currentUptimeMs() {
  return static_cast<uint64_t>(esp_timer_get_time() / 1000LL);
}

int64_t ReadBookYLog::currentTrustedTimeSec() { return trustedtime::trustedNow(); }

void ReadBookYLog::ensureEngineLocked() {
  if (engine_) return;
  ReadBookYStorage::ensureDirectories();
  LogStorageOps ops;
  ops.exists = [](const std::string& path) -> bool { return Storage.exists(path.c_str()); };
  ops.fileSize = [](const std::string& path) -> size_t {
    HalFile f;
    if (!Storage.openFileForRead("RBYLOG", path, f)) return 0;
    const size_t sz = f.fileSize();
    f.close();
    return sz;
  };
  ops.append = [](const std::string& path, const std::string& data) -> bool {
    Storage.ensureDirectoryExists(LOGS_DIR);
    HalFile f = Storage.open(path.c_str(), O_RDWR | O_CREAT | O_APPEND);
    if (!f) return false;
    const size_t w = f.write(reinterpret_cast<const uint8_t*>(data.data()), data.size());
    f.flush();
    f.close();
    return w == data.size();
  };
  ops.remove = [](const std::string& path) -> bool { return Storage.remove(path.c_str()); };
  ops.rename = [](const std::string& from, const std::string& to) -> bool {
    return Storage.rename(from.c_str(), to.c_str());
  };
  ops.readAll = [](const std::string& path, const size_t maxBytes, std::string& out) -> bool {
    return ReadBookYStorage::readStringFile(path, maxBytes, out);
  };

  static DiagnosticLogEngine staticEngine(LOGS_DIR, DIAG_LOG_MAX_FILE_BYTES, DIAG_LOG_FILE_COUNT, std::move(ops));
  engine_ = &staticEngine;
  initialized_ = true;
}

void ReadBookYLog::begin() {
  std::lock_guard<std::mutex> lock(mutex_);
  ensureEngineLocked();
}

void ReadBookYLog::log(const LogSeverity severity, const char* category, const char* event,
                       const std::string& requestId, const std::string& endpoint, const std::string& result,
                       const uint32_t elapsedMs, const int httpStatus, const std::string& errorCode,
                       const std::string& stage, const int espErr, const int sockErrno, const int tlsErr,
                       const int mbedtlsErr) {
  std::lock_guard<std::mutex> lock(mutex_);
  ensureEngineLocked();
  DiagnosticLogRecord rec;
  rec.timestampSec = currentTrustedTimeSec();
  rec.uptimeMs = currentUptimeMs();
  rec.severity = severity;
  rec.category = category ? category : "GEN";
  rec.event = event ? event : "EVENT";
  rec.errorCode = errorCode;
  rec.requestId = requestId;
  rec.endpoint = endpoint;
  rec.stage = stage;
  rec.result = result;
  rec.httpStatus = httpStatus;
  rec.elapsedMs = elapsedMs;
  rec.espErr = espErr;
  rec.sockErrno = sockErrno;
  rec.tlsErr = tlsErr;
  rec.mbedtlsErr = mbedtlsErr;
  engine_->append(rec);
}

void ReadBookYLog::logError(const char* event, const ReadBookYError& err, const std::string& extraResult) {
  log(LogSeverity::Error, categoryName(err.category), event, err.requestId, err.endpoint,
      extraResult.empty() ? errorDescriptor(err.code).shortSummary : extraResult, err.elapsedMs, err.httpStatus,
      err.codeStr, stageName(err.stage), err.espErr, err.sockErrno, err.tlsErr, err.mbedtlsErr);
}

bool ReadBookYLog::readRecentErrors(std::vector<DiagnosticLogRecord>& out, const size_t maxCount) {
  std::lock_guard<std::mutex> lock(mutex_);
  ensureEngineLocked();
  return engine_->readRecentErrors(out, maxCount);
}

#endif  // ENABLE_READBOOKY && ESP_PLATFORM

}  // namespace readbooky
