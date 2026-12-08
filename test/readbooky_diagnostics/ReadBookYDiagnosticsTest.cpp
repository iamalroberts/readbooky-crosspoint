#ifdef READBOOKY_DIAG_STANDALONE_TEST
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace standalone_test {
struct TestCase {
  const char* suite;
  const char* name;
  std::function<void()> fn;
};
inline std::vector<TestCase>& registry() {
  static std::vector<TestCase> cases;
  return cases;
}
struct Registrar {
  Registrar(const char* s, const char* n, std::function<void()> fn) {
    registry().push_back({s, n, std::move(fn)});
  }
};
inline int gFailures = 0;
inline void fail(const char* file, int line, const std::string& msg) {
  ++gFailures;
  std::cerr << "FAIL " << file << ":" << line << ": " << msg << "\n";
}
}  // namespace standalone_test

#define TEST(suite, name)                                                                                       \
  static void suite##_##name##_impl();                                                                          \
  static standalone_test::Registrar suite##_##name##_reg(#suite, #name, suite##_##name##_impl);                 \
  static void suite##_##name##_impl()

#define EXPECT_TRUE(cond) \
  do { if (!(cond)) standalone_test::fail(__FILE__, __LINE__, "EXPECT_TRUE failed: " #cond); } while (0)
#define EXPECT_FALSE(cond) \
  do { if (cond) standalone_test::fail(__FILE__, __LINE__, "EXPECT_FALSE failed: " #cond); } while (0)
#define EXPECT_EQ(a, b)                                                                                         \
  do {                                                                                                          \
    const auto _a = (a);                                                                                        \
    const auto _b = (b);                                                                                        \
    if (!(_a == _b)) {                                                                                          \
      std::ostringstream _oss;                                                                                  \
      _oss << "EXPECT_EQ failed (" #a " vs " #b ")";                                                            \
      standalone_test::fail(__FILE__, __LINE__, _oss.str());                                                    \
    }                                                                                                           \
  } while (0)
#define EXPECT_NE(a, b) \
  do { if ((a) == (b)) standalone_test::fail(__FILE__, __LINE__, "EXPECT_NE failed: " #a " != " #b); } while (0)
#define EXPECT_LE(a, b) \
  do { if (!((a) <= (b))) standalone_test::fail(__FILE__, __LINE__, "EXPECT_LE failed: " #a " <= " #b); } while (0)
#define EXPECT_GE(a, b) \
  do { if (!((a) >= (b))) standalone_test::fail(__FILE__, __LINE__, "EXPECT_GE failed: " #a " >= " #b); } while (0)
#define EXPECT_GT(a, b) \
  do { if (!((a) > (b))) standalone_test::fail(__FILE__, __LINE__, "EXPECT_GT failed: " #a " > " #b); } while (0)
#define ASSERT_EQ(a, b) do { EXPECT_EQ(a, b); if (!((a) == (b))) return; } while (0)
#define ASSERT_TRUE(cond) do { EXPECT_TRUE(cond); if (!(cond)) return; } while (0)
#else
#include <gtest/gtest.h>
#endif

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#include "ReadBookYConfig.h"
#include "ReadBookYDiagnostics.h"
#include "ReadBookYErrors.h"
#include "ReadBookYLog.h"

using namespace readbooky;

namespace {

namespace fs = std::filesystem;

struct TempDirGuard {
  fs::path dir;
  explicit TempDirGuard(const std::string& tag) {
    dir = fs::temp_directory_path() / ("rby_diag_test_" + tag);
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
  }
  ~TempDirGuard() {
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
};

LogStorageOps makeHostStorageOps() {
  LogStorageOps ops;
  ops.exists = [](const std::string& path) {
    std::error_code ec;
    return fs::exists(path, ec);
  };
  ops.fileSize = [](const std::string& path) -> size_t {
    std::error_code ec;
    if (!fs::exists(path, ec)) return 0;
    const auto sz = fs::file_size(path, ec);
    return ec ? 0 : static_cast<size_t>(sz);
  };
  ops.remove = [](const std::string& path) {
    std::error_code ec;
    fs::remove(path, ec);
    return !ec;
  };
  ops.rename = [](const std::string& from, const std::string& to) {
    std::error_code ec;
    fs::rename(from, to, ec);
    return !ec;
  };
  ops.append = [](const std::string& path, const std::string& data) {
    std::ofstream f(path, std::ios::app | std::ios::binary);
    if (!f) return false;
    f.write(data.data(), static_cast<std::streamsize>(data.size()));
    return static_cast<bool>(f);
  };
  ops.readAll = [](const std::string& path, size_t maxBytes, std::string& out) {
    out.clear();
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::string buf((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (buf.size() > maxBytes) buf.resize(maxBytes);
    out = std::move(buf);
    return true;
  };
  return ops;
}

bool isPureAscii(const std::string& s) {
  for (unsigned char c : s) {
    if (c >= 0x80) return false;
  }
  return true;
}

}  // namespace

TEST(ReadBookYErrorsTest, AllErrorCodesHaveValidAsciiDescriptorsAndRoundTrip) {
  const ErrorCode allCodes[] = {
      ErrorCode::WifiDisconnected, ErrorCode::WifiNoIp, ErrorCode::WifiNoInternet,
      ErrorCode::DnsFailed, ErrorCode::ClockUntrusted, ErrorCode::NtpSyncFailed,
      ErrorCode::TlsHandshakeFailed, ErrorCode::TlsCertVerifyFailed, ErrorCode::SecurityBlocked,
      ErrorCode::TlsSetupFailed, ErrorCode::TlsAllocFailed,
      ErrorCode::AuthNotSignedIn, ErrorCode::AuthSignInFailed, ErrorCode::AuthRefreshFailed,
      ErrorCode::AuthRateLimited,
      ErrorCode::TcpConnectTimeout, ErrorCode::TcpConnectFailed, ErrorCode::HttpRequestTimeout,
      ErrorCode::HttpResponseTimeout, ErrorCode::Http400, ErrorCode::Http401, ErrorCode::Http403,
      ErrorCode::Http404, ErrorCode::Http408, ErrorCode::Http429, ErrorCode::Http5xx,
      ErrorCode::InvalidServerResponse, ErrorCode::ResponseTooLarge, ErrorCode::TransportError,
      ErrorCode::SyncPayloadRejected, ErrorCode::SyncPartialReject, ErrorCode::SyncFailed,
      ErrorCode::DownloadFailed, ErrorCode::DownloadTimeout, ErrorCode::DownloadIntegrityFailed,
      ErrorCode::StorageIoFailed, ErrorCode::PageApiFailed, ErrorCode::OtaApiFailed,
  };

  std::set<std::string> uniqueCodes;
  for (const ErrorCode c : allCodes) {
    const ErrorDescriptor& d = errorDescriptor(c);
    ASSERT_TRUE(d.codeStr != nullptr && d.codeStr[0] != '\0');
    EXPECT_TRUE(std::string(d.codeStr).rfind("RBY-", 0) == 0);
    EXPECT_TRUE(uniqueCodes.insert(d.codeStr).second);
    EXPECT_EQ(parseErrorCodeString(d.codeStr), c);
    EXPECT_TRUE(isPureAscii(d.defaultTitle));
    EXPECT_TRUE(isPureAscii(d.defaultExplanation));
    EXPECT_TRUE(isPureAscii(d.shortSummary));
  }
}

TEST(ReadBookYErrorsTest, HttpStatusClassificationCoversAllRequiredStatuses) {
  EXPECT_EQ(classifyHttpStatus(400), ErrorCode::Http400);
  EXPECT_EQ(classifyHttpStatus(400, ErrorCategory::Sync), ErrorCode::SyncPayloadRejected);
  EXPECT_EQ(classifyHttpStatus(400, ErrorCategory::Auth), ErrorCode::AuthSignInFailed);
  EXPECT_EQ(classifyHttpStatus(401), ErrorCode::Http401);
  EXPECT_EQ(classifyHttpStatus(403), ErrorCode::Http403);
  EXPECT_EQ(classifyHttpStatus(404), ErrorCode::Http404);
  EXPECT_EQ(classifyHttpStatus(408), ErrorCode::Http408);
  EXPECT_EQ(classifyHttpStatus(429), ErrorCode::Http429);
  EXPECT_EQ(classifyHttpStatus(429, ErrorCategory::Auth), ErrorCode::AuthRateLimited);
  EXPECT_EQ(classifyHttpStatus(500), ErrorCode::Http5xx);
  EXPECT_EQ(classifyHttpStatus(502), ErrorCode::Http5xx);
  EXPECT_EQ(classifyHttpStatus(503), ErrorCode::Http5xx);
  EXPECT_EQ(classifyHttpStatus(504), ErrorCode::Http5xx);
  EXPECT_EQ(classifyHttpStatus(418, ErrorCategory::Download), ErrorCode::DownloadFailed);
  EXPECT_EQ(classifyHttpStatus(418, ErrorCategory::Page), ErrorCode::PageApiFailed);
  EXPECT_EQ(classifyHttpStatus(418, ErrorCategory::Ota), ErrorCode::OtaApiFailed);
}

TEST(ReadBookYErrorsTest, TransportFailureClassificationDistinguishesStagesAndCauses) {
  {
    TransportFailureInfo info;
    info.wifiConnected = false;
    EXPECT_EQ(classifyTransportFailureInfo(info), ErrorCode::WifiDisconnected);
  }
  {
    TransportFailureInfo info;
    info.hasValidIp = false;
    EXPECT_EQ(classifyTransportFailureInfo(info), ErrorCode::WifiNoIp);
  }
  {
    TransportFailureInfo info;
    info.stage = NetStage::TcpConnect;
    info.certVerifyFailed = true;
    EXPECT_EQ(classifyTransportFailureInfo(info), ErrorCode::TlsCertVerifyFailed);
  }
  {
    TransportFailureInfo info;
    info.stage = NetStage::TlsHandshake;
    info.tlsFailed = true;
    EXPECT_EQ(classifyTransportFailureInfo(info), ErrorCode::TlsHandshakeFailed);
  }
  {
    TransportFailureInfo info;
    info.stage = NetStage::TcpConnect;
    info.dnsFailed = true;
    EXPECT_EQ(classifyTransportFailureInfo(info), ErrorCode::DnsFailed);
  }
  {
    TransportFailureInfo info;
    info.stage = NetStage::TcpConnect;
    info.timedOut = true;
    EXPECT_EQ(classifyTransportFailureInfo(info), ErrorCode::TcpConnectTimeout);
  }
  {
    TransportFailureInfo info;
    info.stage = NetStage::SendRequest;
    info.timedOut = true;
    EXPECT_EQ(classifyTransportFailureInfo(info), ErrorCode::HttpRequestTimeout);
  }
  {
    TransportFailureInfo info;
    info.stage = NetStage::ReadHeaders;
    info.timedOut = true;
    EXPECT_EQ(classifyTransportFailureInfo(info), ErrorCode::HttpResponseTimeout);
  }
  {
    TransportFailureInfo info;
    info.stage = NetStage::DownloadStream;
    info.isDownload = true;
    info.timedOut = true;
    EXPECT_EQ(classifyTransportFailureInfo(info), ErrorCode::DownloadTimeout);
  }
  {
    TransportFailureInfo info;
    info.stage = NetStage::TcpConnect;
    info.securityBlocked = true;
    EXPECT_EQ(classifyTransportFailureInfo(info), ErrorCode::SecurityBlocked);
  }
  {
    TransportFailureInfo info;
    info.stage = NetStage::TlsSetup;
    info.tlsAllocFailed = true;
    EXPECT_EQ(classifyTransportFailureInfo(info), ErrorCode::TlsAllocFailed);
  }
  {
    TransportFailureInfo info;
    info.stage = NetStage::TlsSetup;
    info.lowInternalMemory = true;
    EXPECT_EQ(classifyTransportFailureInfo(info), ErrorCode::TlsAllocFailed);
  }
  {
    TransportFailureInfo info;
    info.stage = NetStage::TlsSetup;
    info.tlsSetupFailed = true;
    EXPECT_EQ(classifyTransportFailureInfo(info), ErrorCode::TlsSetupFailed);
  }
}

TEST(ReadBookYErrorsTest, ShortIdGeneratorUsesUnambiguousAlphabetAndIsClockIndependent) {
  const std::string id1 = generateShortIdFromRandom(0x12345678U, 'R');
  const std::string id2 = generateShortIdFromRandom(0x87654321U, 'T');

  ASSERT_EQ(id1.size(), 6U);
  ASSERT_EQ(id2.size(), 6U);
  EXPECT_EQ(id1[0], 'R');
  EXPECT_EQ(id2[0], 'T');
  EXPECT_NE(id1, id2);
  EXPECT_TRUE(isValidRequestId(id1));
  EXPECT_TRUE(isValidRequestId(id2));

  // Verify across 512 distinct seeds that ambiguous chars 0, O, 1, I never appear.
  for (uint32_t seed = 0; seed < 512U; ++seed) {
    const uint32_t mixed = seed * 2654435761U;
    const std::string id = generateShortIdFromRandom(mixed, 'R');
    ASSERT_EQ(id.size(), 6U);
    EXPECT_TRUE(isValidRequestId(id));
    for (size_t i = 1; i < id.size(); ++i) {
      const char ch = id[i];
      EXPECT_NE(ch, '0');
      EXPECT_NE(ch, 'O');
      EXPECT_NE(ch, '1');
      EXPECT_NE(ch, 'I');
      EXPECT_TRUE((ch >= '2' && ch <= '9') || (ch >= 'A' && ch <= 'Z'));
    }
  }
}

TEST(ReadBookYErrorsTest, RedactionStripsSecretsTokensPasswordsAndQueryStrings) {
  const std::string raw =
      "Authorization: Bearer eyJhbGciOiJSUzI1NiIsInR5cCI6IkpXVCJ9.eyJ1aWQiOiIxMjMifQ.sig123 "
      "password=MySecretPassword! refresh_token=1//abcDEF123 id_token=tok_xyz "
      "url=https://identitytoolkit.googleapis.com/v1/accounts?key=AIzaSyTESTKEY";
  const std::string redacted = redactSensitiveText(raw);

  EXPECT_EQ(redacted.find("eyJhbGci"), std::string::npos);
  EXPECT_EQ(redacted.find("MySecretPassword"), std::string::npos);
  EXPECT_EQ(redacted.find("1//abcDEF123"), std::string::npos);
  EXPECT_EQ(redacted.find("tok_xyz"), std::string::npos);
  EXPECT_EQ(redacted.find("AIzaSyTESTKEY"), std::string::npos);
  EXPECT_NE(redacted.find("[REDACTED]"), std::string::npos);

  const std::string ep = sanitizeEndpointForLog("https://readbooky.social/device/v1/sync?token=secret&foo=bar");
  EXPECT_EQ(ep, "/device/v1/sync");
  EXPECT_EQ(ep.find("secret"), std::string::npos);
}

TEST(ReadBookYErrorsTest, UserErrorPopupsAreDescriptiveAsciiAndShowCodeAndRequestId) {
  {
    const ReadBookYError err = makeError(ErrorCode::HttpResponseTimeout, NetStage::ReadHeaders, "/device/v1/sync",
                                         "R7K2M9", 0, 30000);
    const UserErrorPopup ui = formatUserErrorPopup(err, "finish syncing", true);
    EXPECT_TRUE(isPureAscii(ui.title));
    EXPECT_TRUE(isPureAscii(ui.body));
    EXPECT_NE(ui.title.find("finish syncing"), std::string::npos);
    EXPECT_NE(ui.body.find("RBY-NET-204"), std::string::npos);
    EXPECT_NE(ui.body.find("R7K2M9"), std::string::npos);
    EXPECT_NE(ui.body.find("saved on this device"), std::string::npos);
    EXPECT_FALSE(ui.showSignIn);
  }
  {
    const ReadBookYError err = makeError(ErrorCode::AuthRefreshFailed, NetStage::AuthRefresh, "", "R4P9X2", 400, 600);
    const UserErrorPopup ui = formatUserErrorPopup(err, "finish syncing", true);
    EXPECT_TRUE(ui.showSignIn);
    EXPECT_EQ(ui.primaryAction, "Sign In");
    EXPECT_NE(ui.body.find("RBY-AUTH-132"), std::string::npos);
    EXPECT_NE(ui.body.find("R4P9X2"), std::string::npos);
  }
  {
    const ReadBookYError err = makeError(ErrorCode::TlsCertVerifyFailed, NetStage::TlsHandshake, "/device/v1/sync",
                                         "R8M3N2", 0, 1200);
    const UserErrorPopup ui = formatUserErrorPopup(err, "connect", true);
    EXPECT_NE(ui.body.find("RBY-TLS-121"), std::string::npos);
    EXPECT_TRUE(ui.showConnectionTest);
  }
}

TEST(ReadBookYLogTest, RotationEnforcesHardSizeCapRedactsSecretsAndHandlesUntrustedTime) {
  TempDirGuard tmp("rotation");

  // Use a tight 512-byte limit x 3 files = 1536 bytes max cap to exercise rotation heavily.
  DiagnosticLogEngine engine(tmp.dir.string(), 512, 3, makeHostStorageOps());

  // Write one entry with untrusted clock first.
  {
    DiagnosticLogRecord rec;
    rec.timestampSec = 0;
    rec.uptimeMs = 3723000ULL;  // 01:02:03
    rec.severity = LogSeverity::Warn;
    rec.category = "TIME";
    rec.event = "NTP_SYNC_FAIL";
    rec.requestId = "R2A3B4";
    rec.endpoint = "pool.ntp.org";
    rec.result = "Bearer eyJhbGciOiJIUzI1NiJ9.payload.sig";
    rec.elapsedMs = 8000;
    rec.errorCode = "RBY-TIME-116";
    rec.stage = "clock_sync";
    ASSERT_TRUE(engine.append(rec));
  }

  // Write 40 entries with trusted UTC time to force multiple rotations.
  int64_t fakeEpoch = 1765000100LL;
  uint64_t fakeUptimeMs = 5000ULL;
  for (int i = 0; i < 40; ++i) {
    fakeEpoch += 10;
    fakeUptimeMs += 10000;
    DiagnosticLogRecord rec;
    rec.timestampSec = fakeEpoch;
    rec.uptimeMs = fakeUptimeMs;
    rec.requestId = "R" + std::to_string(10000 + i);
    rec.endpoint = "/device/v1/sync";
    if (i % 3 == 0) {
      rec.severity = LogSeverity::Error;
      rec.category = "SYNC";
      rec.event = "SYNC_FAIL";
      rec.errorCode = "RBY-NET-204";
      rec.stage = "read_headers";
      rec.elapsedMs = 30000;
      rec.result = "password=ShouldNeverAppearInLog";
    } else {
      rec.severity = LogSeverity::Info;
      rec.category = "SYNC";
      rec.event = "SYNC_OK";
      rec.httpStatus = 200;
      rec.elapsedMs = 420;
      rec.result = "up=0,dl=1";
    }
    ASSERT_TRUE(engine.append(rec));
  }

  // Verify total disk usage across all log files never exceeds fileCount * maxFileBytes.
  size_t totalBytes = 0;
  size_t existingFiles = 0;
  for (size_t i = 0; i < 3; ++i) {
    const fs::path p = tmp.dir / ("diagnostic-" + std::to_string(i) + ".log");
    if (fs::exists(p)) {
      ++existingFiles;
      const size_t sz = static_cast<size_t>(fs::file_size(p));
      EXPECT_LE(sz, 512U);
      totalBytes += sz;
      std::ifstream f(p);
      std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
      EXPECT_EQ(content.find("ShouldNeverAppearInLog"), std::string::npos);
      EXPECT_EQ(content.find("eyJhbGciOiJIUzI1NiJ9"), std::string::npos);
    }
  }
  EXPECT_EQ(existingFiles, 3U);
  EXPECT_LE(totalBytes, 512U * 3U);
  EXPECT_FALSE(fs::exists(tmp.dir / "diagnostic-3.log"));

  // Verify newest-first recent error retrieval
  std::vector<DiagnosticLogRecord> errs;
  engine.readRecentErrors(errs, 20);
  EXPECT_GT(errs.size(), 0U);
  for (const auto& rec : errs) {
    EXPECT_NE(rec.severity, LogSeverity::Info);
    EXPECT_FALSE(rec.errorCode.empty());
  }
  EXPECT_EQ(errs[0].requestId, "R10039");
}

TEST(ReadBookYLogTest, SkipsMalformedAndTruncatedLinesGracefully) {
  TempDirGuard tmp("malformed");
  DiagnosticLogEngine engine(tmp.dir.string(), 48 * 1024, 3, makeHostStorageOps());

  DiagnosticLogRecord valid;
  valid.timestampSec = 1765000000LL;
  valid.uptimeMs = 12000ULL;
  valid.severity = LogSeverity::Error;
  valid.category = "HTTP";
  valid.event = "HTTP_HDR_FAIL";
  valid.requestId = "R7K2M9";
  valid.errorCode = "RBY-NET-204";
  valid.stage = "read_headers";
  valid.elapsedMs = 30000;
  valid.endpoint = "/device/v1/sync";
  valid.result = "timeout";
  const std::string formatted = DiagnosticLogEngine::formatLine(valid);

  const fs::path log0 = tmp.dir / "diagnostic-0.log";
  {
    std::ofstream f(log0, std::ios::binary);
    f << "GARBAGE CORRUPTED LINE WITHOUT VALID PREFIX\n";
    f << formatted;
    f << "TRUNCATED_PARTIAL_LINE";
  }

  std::vector<DiagnosticLogRecord> errs;
  engine.readRecentErrors(errs, 10);
  ASSERT_EQ(errs.size(), 1U);
  EXPECT_EQ(errs[0].requestId, "R7K2M9");
  EXPECT_EQ(errs[0].errorCode, "RBY-NET-204");
  EXPECT_EQ(errs[0].stage, "read_headers");
  EXPECT_EQ(errs[0].elapsedMs, 30000U);
}

TEST(ReadBookYLogTest, FormatsUntrustedTimeWithUptime) {
  DiagnosticLogRecord rec;
  rec.timestampSec = 0;
  rec.uptimeMs = 3661000ULL;  // 01:01:01
  rec.severity = LogSeverity::Error;
  rec.category = "TIME";
  rec.event = "CLOCK_UNTRUSTED";
  rec.requestId = "R9Q2W3";
  rec.errorCode = "RBY-TIME-115";
  rec.stage = "clock_sync";
  rec.result = "clock_not_set";

  const std::string line = DiagnosticLogEngine::formatLine(rec);
  EXPECT_NE(line.find("UNTRUSTED_TIME"), std::string::npos);
  EXPECT_NE(line.find("uptime=01:01:01"), std::string::npos);

  DiagnosticLogRecord parsed;
  ASSERT_TRUE(DiagnosticLogEngine::parseLine(line, parsed));
  EXPECT_EQ(parsed.timestampSec, 0LL);
  EXPECT_EQ(parsed.uptimeMs, 3661000ULL);
  EXPECT_EQ(parsed.errorCode, "RBY-TIME-115");
  EXPECT_EQ(parsed.requestId, "R9Q2W3");
}

namespace {

ConnectionTestProbes makeAllPassProbes() {
  ConnectionTestProbes p;
  p.checkWifi = [](std::string& d, uint32_t& ms, ReadBookYError&) { d = "-58 dBm"; ms = 4; return true; };
  p.checkIp = [](std::string& d, uint32_t& ms, ReadBookYError&) { d = "192.168.1.42"; ms = 2; return true; };
  p.checkDns = [](std::string& d, uint32_t& ms, ReadBookYError&) { d = "35.201.1.1 (45 ms)"; ms = 45; return true; };
  p.checkClock = [](std::string& d, uint32_t& ms, ReadBookYError&) { d = "Trusted"; ms = 10; return true; };
  p.checkTls = [](std::string& d, uint32_t& ms, ReadBookYError&) { d = "380 ms"; ms = 380; return true; };
  p.checkAuth = [](std::string& d, uint32_t& ms, ReadBookYError&) { d = "Token valid"; ms = 120; return true; };
  p.checkServerPing = [](const std::string&, std::string& d, uint32_t& ms, ReadBookYError&) {
    d = "HTTP 200, 410 ms";
    ms = 410;
    return true;
  };
  p.checkSyncApi = [](const std::string&, std::string& d, uint32_t& ms, ReadBookYError&) {
    d = "520 ms";
    ms = 520;
    return true;
  };
  return p;
}

}  // namespace

TEST(ReadBookYDiagnosticsTest, ConnectionTestAllEightStagesPass) {
  auto probes = makeAllPassProbes();
  ConnectionTestReport report;
  int callbacks = 0;
  const bool ok = runConnectionTestStateMachine(
      probes, report, [&](const ConnectionTestReport&) { ++callbacks; }, "T7K2M9");

  EXPECT_TRUE(ok);
  EXPECT_TRUE(report.allPassed);
  EXPECT_TRUE(report.completed);
  EXPECT_EQ(report.testId, "T7K2M9");
  EXPECT_GE(callbacks, 16);
  for (size_t i = 0; i < ConnectionTestReport::STEP_COUNT; ++i) {
    EXPECT_EQ(report.steps[i].state, ConnectionStepState::Passed);
  }
}

TEST(ReadBookYDiagnosticsTest, ConnectionTestStopsAtFailingStageAndSkipsRemaining) {
  // 1. Wi-Fi off
  {
    auto p = makeAllPassProbes();
    p.checkWifi = [](std::string&, uint32_t& ms, ReadBookYError& err) {
      ms = 2;
      err = makeError(ErrorCode::WifiDisconnected, NetStage::WifiCheck);
      return false;
    };
    ConnectionTestReport r;
    EXPECT_FALSE(runConnectionTestStateMachine(p, r, nullptr, "T2WIFI"));
    EXPECT_FALSE(r.allPassed);
    EXPECT_EQ(r.failureError.code, ErrorCode::WifiDisconnected);
    EXPECT_EQ(r.steps[0].state, ConnectionStepState::Failed);
    for (size_t i = 1; i < ConnectionTestReport::STEP_COUNT; ++i) {
      EXPECT_EQ(r.steps[i].state, ConnectionStepState::Skipped);
    }
  }

  // 2. DNS failure
  {
    auto p = makeAllPassProbes();
    p.checkDns = [](std::string&, uint32_t& ms, ReadBookYError& err) {
      ms = 8000;
      err = makeError(ErrorCode::DnsFailed, NetStage::Dns, "readbooky.social", "T3DNSS", 0, 8000);
      return false;
    };
    ConnectionTestReport r;
    EXPECT_FALSE(runConnectionTestStateMachine(p, r, nullptr, "T3DNSS"));
    EXPECT_FALSE(r.allPassed);
    EXPECT_EQ(r.steps[0].state, ConnectionStepState::Passed);
    EXPECT_EQ(r.steps[1].state, ConnectionStepState::Passed);
    EXPECT_EQ(r.steps[2].state, ConnectionStepState::Failed);
    EXPECT_EQ(r.steps[3].state, ConnectionStepState::Skipped);
    EXPECT_EQ(r.failureError.code, ErrorCode::DnsFailed);
  }

  // 3. TLS certificate verify failure
  {
    auto p = makeAllPassProbes();
    p.checkTls = [](std::string&, uint32_t& ms, ReadBookYError& err) {
      ms = 1100;
      err = makeError(ErrorCode::TlsCertVerifyFailed, NetStage::TlsHandshake, "/device/v1/diagnostics/ping", "T4TLSC",
                      0, 1100);
      return false;
    };
    ConnectionTestReport r;
    EXPECT_FALSE(runConnectionTestStateMachine(p, r, nullptr, "T4TLSC"));
    EXPECT_EQ(r.steps[4].state, ConnectionStepState::Failed);
    EXPECT_EQ(r.failureError.code, ErrorCode::TlsCertVerifyFailed);
    EXPECT_EQ(r.steps[5].state, ConnectionStepState::Skipped);
  }

  // 4. Auth refresh failure
  {
    auto p = makeAllPassProbes();
    p.checkAuth = [](std::string&, uint32_t& ms, ReadBookYError& err) {
      ms = 650;
      err = makeError(ErrorCode::AuthRefreshFailed, NetStage::AuthRefresh, "securetoken/token", "T5AUTH", 400, 650);
      return false;
    };
    ConnectionTestReport r;
    EXPECT_FALSE(runConnectionTestStateMachine(p, r, nullptr, "T5AUTH"));
    EXPECT_EQ(r.steps[5].state, ConnectionStepState::Failed);
    EXPECT_EQ(r.failureError.code, ErrorCode::AuthRefreshFailed);
    EXPECT_EQ(r.steps[6].state, ConnectionStepState::Skipped);
    EXPECT_EQ(r.steps[7].state, ConnectionStepState::Skipped);
  }

  // 5. Server ping HTTP 429 rate-limited -> propagates request ID
  {
    auto p = makeAllPassProbes();
    p.checkServerPing = [](const std::string& reqId, std::string&, uint32_t& ms, ReadBookYError& err) {
      ms = 340;
      err = makeError(ErrorCode::Http429, NetStage::ReadResponse, "/device/v1/diagnostics/ping", reqId, 429, 340);
      return false;
    };
    ConnectionTestReport r;
    EXPECT_FALSE(runConnectionTestStateMachine(p, r, nullptr, "T6RATE"));
    EXPECT_EQ(r.steps[6].state, ConnectionStepState::Failed);
    EXPECT_EQ(r.failureError.code, ErrorCode::Http429);
    EXPECT_EQ(r.failureError.httpStatus, 429);
    EXPECT_FALSE(r.failureError.requestId.empty());
    EXPECT_EQ(r.steps[7].state, ConnectionStepState::Skipped);
  }

  // 6. Slow response (>5 seconds) still passes cleanly without premature timeout!
  {
    auto p = makeAllPassProbes();
    p.checkSyncApi = [](const std::string&, std::string& d, uint32_t& ms, ReadBookYError&) {
      ms = 6800;
      d = formatElapsedShort(ms);
      return true;
    };
    ConnectionTestReport r;
    EXPECT_TRUE(runConnectionTestStateMachine(p, r, nullptr, "T7SLOW"));
    EXPECT_TRUE(r.allPassed);
    EXPECT_EQ(r.steps[7].elapsedMs, 6800U);
    EXPECT_EQ(r.steps[7].detail, "6.8 sec");
  }

  // 7. Total response timeout on Sync API
  {
    auto p = makeAllPassProbes();
    p.checkSyncApi = [](const std::string& reqId, std::string&, uint32_t& ms, ReadBookYError& err) {
      ms = HTTP_SYNC_RESPONSE_TIMEOUT_MS;
      err = makeError(ErrorCode::HttpResponseTimeout, NetStage::ReadHeaders, "/device/v1/library", reqId, 0, ms);
      return false;
    };
    ConnectionTestReport r;
    EXPECT_FALSE(runConnectionTestStateMachine(p, r, nullptr, "T8TOUT"));
    EXPECT_EQ(r.steps[7].state, ConnectionStepState::Failed);
    EXPECT_EQ(r.failureError.code, ErrorCode::HttpResponseTimeout);
    EXPECT_EQ(r.failureError.elapsedMs, HTTP_SYNC_RESPONSE_TIMEOUT_MS);
  }
}

TEST(ReadBookYDiagnosticsTest, FormattingHelpersProduceCleanCompactAscii) {
  EXPECT_EQ(formatShortDeviceId("x4pro-a1b2c3d48f21"), "...d48f21");
  EXPECT_EQ(formatShortDeviceId("ab12"), "ab12");
  EXPECT_EQ(formatShortDeviceId(""), "Unknown");

  EXPECT_EQ(formatRelativeAge(10000, 9980), "< 1 min");
  EXPECT_EQ(formatRelativeAge(10000, 9580), "7 min");
  EXPECT_EQ(formatRelativeAge(20000, 12800), "2 hr");
  EXPECT_EQ(formatRelativeAge(300000, 100000), "2 days");
  EXPECT_EQ(formatRelativeAge(0, 1000), "Unknown");

  EXPECT_EQ(formatElapsedShort(450), "450 ms");
  EXPECT_EQ(formatElapsedShort(1850), "1.9 sec");
  EXPECT_EQ(formatElapsedShort(30000), "30.0 sec");

  EXPECT_EQ(formatKbShort(52000), "50 KB");
  EXPECT_EQ(formatKbShort(0), "0 KB");
  EXPECT_EQ(formatKbShort(16384), "16 KB");
  EXPECT_EQ(formatHexCode(0x8017), "0x8017");
  EXPECT_EQ(formatHexCode(-0x7F00, true), "-0x7F00");
  EXPECT_EQ(std::string(stageName(NetStage::TlsSetup)), "tls_setup");
}

TEST(ReadBookYDiagnosticsTest, WifiLinkClassifierPreventsFalseNegativesAndDistinguishesStates) {
  // 1. Real-device false-negative scenario: ESP-IDF STA is associated with valid IP & gateway,
  //    but Arduino WiFi.status() is stale/WL_IDLE_STATUS (0). MUST classify as ConnectedWithGateway!
  {
    WifiLinkSnapshot snap;
    snap.wifiMode = 1;
    snap.wifiStatus = 0;  // WL_IDLE_STATUS (stale Arduino cache!)
    snap.wifiStatusName = "WL_IDLE_STATUS";
    snap.staNetifExists = true;
    snap.staNetifUp = true;
    snap.espAssociated = true;
    snap.dhcpBound = true;
    snap.hasValidIp = true;
    snap.hasGateway = true;
    snap.rssi = -56;
    snap.ssid = "HomeWiFi";
    snap.localIp = "192.168.1.44";
    snap.gatewayIp = "192.168.1.1";

    EXPECT_EQ(classifyWifiLink(snap), WifiLinkState::ConnectedWithGateway);
    EXPECT_TRUE(isWifiAssociated(snap));
    EXPECT_TRUE(hasUsableWifiNetwork(snap));

    std::string detail;
    ReadBookYError err;
    EXPECT_TRUE(evaluateWifiAssociationProbe(snap, detail, err));
    EXPECT_NE(detail.find("-56 dBm"), std::string::npos);

    detail.clear();
    err = {};
    EXPECT_TRUE(evaluateIpGatewayProbe(snap, detail, err));
    EXPECT_EQ(detail, "192.168.1.44");

    const std::string logLine = formatWifiDiagnosticLogLine(snap);
    EXPECT_TRUE(isPureAscii(logLine));
    EXPECT_NE(logLine.find("state=connected_gw"), std::string::npos);
    EXPECT_NE(logLine.find("assoc=1"), std::string::npos);
    EXPECT_NE(logLine.find("localIp=192.168.1.44"), std::string::npos);
  }

  // 2. Associated with valid IP but no gateway -> still usable IP, annotated with (no gw)
  {
    WifiLinkSnapshot snap;
    snap.wifiMode = 1;
    snap.espAssociated = true;
    snap.hasValidIp = true;
    snap.hasGateway = false;
    snap.localIp = "10.0.0.5";
    EXPECT_EQ(classifyWifiLink(snap), WifiLinkState::AssociatedNoGateway);
    EXPECT_TRUE(hasUsableWifiNetwork(snap));

    std::string detail;
    ReadBookYError err;
    EXPECT_TRUE(evaluateIpGatewayProbe(snap, detail, err));
    EXPECT_NE(detail.find("10.0.0.5"), std::string::npos);
    EXPECT_NE(detail.find("no gw"), std::string::npos);
  }

  // 3. Associated with AP but DHCP not assigned -> Stage 1 passes, Stage 2 fails RBY-WIFI-102
  {
    WifiLinkSnapshot snap;
    snap.wifiMode = 1;
    snap.espAssociated = true;
    snap.hasValidIp = false;
    snap.rssi = -64;
    EXPECT_EQ(classifyWifiLink(snap), WifiLinkState::AssociatedNoIp);
    EXPECT_TRUE(isWifiAssociated(snap));
    EXPECT_FALSE(hasUsableWifiNetwork(snap));

    std::string detail;
    ReadBookYError err;
    EXPECT_TRUE(evaluateWifiAssociationProbe(snap, detail, err));

    detail.clear();
    err = {};
    EXPECT_FALSE(evaluateIpGatewayProbe(snap, detail, err));
    EXPECT_EQ(err.code, ErrorCode::WifiNoIp);
    EXPECT_EQ(err.codeStr, "RBY-WIFI-102");
  }

  // 4. Radio off -> distinct RadioOff classification & clear detail
  {
    WifiLinkSnapshot snap;
    snap.wifiMode = 0;
    EXPECT_EQ(classifyWifiLink(snap), WifiLinkState::RadioOff);
    EXPECT_FALSE(isWifiAssociated(snap));
    EXPECT_FALSE(hasUsableWifiNetwork(snap));

    std::string detail;
    ReadBookYError err;
    EXPECT_FALSE(evaluateWifiAssociationProbe(snap, detail, err));
    EXPECT_EQ(err.code, ErrorCode::WifiDisconnected);
    EXPECT_EQ(detail, "Radio off");
  }

  // 5. Radio on STA mode but not associated -> NotAssociated
  {
    WifiLinkSnapshot snap;
    snap.wifiMode = 1;
    snap.wifiStatusName = "WL_DISCONNECTED";
    snap.espAssociated = false;
    EXPECT_EQ(classifyWifiLink(snap), WifiLinkState::NotAssociated);
    std::string detail;
    ReadBookYError err;
    EXPECT_FALSE(evaluateWifiAssociationProbe(snap, detail, err));
    EXPECT_EQ(err.code, ErrorCode::WifiDisconnected);
    EXPECT_NE(detail.find("Not associated"), std::string::npos);
  }
}

TEST(ReadBookYDiagnosticsTest, ConnectionTestPageOneShowsTerminalFailureLowLevelCodesAndHeap) {
  auto p = makeAllPassProbes();
  p.checkTls = [](std::string& d, uint32_t& ms, ReadBookYError& err) {
    ms = 120;
    d = "TLS 0x8017 / -0x7F00";
    err = makeError(ErrorCode::TlsAllocFailed, NetStage::TlsSetup, "readbooky.social", "T9TLS2", 0, ms,
                    "mbedtls_ssl_setup allocation failed (0x8017)");
    err.espErr = 0x7002;
    err.tlsErr = 0x8017;
    err.mbedtlsErr = -0x7F00;
    err.internalFreeBytes = 52000;
    err.largestInternalBlockBytes = 24576;
    err.psramFreeBytes = 7800000;
    return false;
  };

  ConnectionTestReport r;
  EXPECT_FALSE(runConnectionTestStateMachine(p, r, nullptr, "T9TLS2"));
  EXPECT_EQ(r.failedStepIndex, 4);

  r.wifiSnapshot.wifiMode = 1;
  r.wifiSnapshot.espAssociated = true;
  r.wifiSnapshot.staNetifUp = true;
  r.wifiSnapshot.hasValidIp = true;
  r.wifiSnapshot.hasGateway = true;
  r.wifiSnapshot.localIp = "192.168.1.44";
  r.wifiSnapshot.gatewayIp = "192.168.1.1";
  r.memStart.internalFreeBytes = 76000;
  r.memStart.largestInternalBlockBytes = 40960;
  r.memStart.psramFreeBytes = 7900000;
  r.memEnd.internalFreeBytes = 52000;
  r.memEnd.largestInternalBlockBytes = 24576;
  r.memEnd.psramFreeBytes = 7800000;
  r.memEnd.activeHttpClients = 0;
  r.memEnd.mbedtlsUsingPsram = true;

  const std::string doc = formatConnectionTestReportDocument(r, "1.0.7", "...d48f21");
  EXPECT_TRUE(isPureAscii(doc));

  const size_t splitPos = doc.find("--- DETAILS ---");
  ASSERT_TRUE(splitPos != std::string::npos);
  const std::string page1 = doc.substr(0, splitPos);

  // Page 1 MUST contain terminal result, executed stages up to failure, error/ESP/TLS/mbedTLS,
  // stage, elapsed, request ID, internal heap, largest block, and photo instruction!
  EXPECT_NE(page1.find("Result: FAILED"), std::string::npos);
  EXPECT_NE(page1.find("Test: T9TLS2"), std::string::npos);
  EXPECT_NE(page1.find("FW: 1.0.7"), std::string::npos);
  EXPECT_NE(page1.find("Wi-Fi: OK"), std::string::npos);
  EXPECT_NE(page1.find("TLS: FAIL"), std::string::npos);
  // Skipped stages MUST NOT push terminal failure off Page 1!
  EXPECT_EQ(page1.find("Auth: SKIP"), std::string::npos);
  EXPECT_EQ(page1.find("Sync: SKIP"), std::string::npos);
  EXPECT_NE(page1.find("Error: RBY-TLS-124"), std::string::npos);
  EXPECT_NE(page1.find("ESP: 0x7002"), std::string::npos);
  EXPECT_NE(page1.find("TLS: 0x8017 / mbedTLS: -0x7F00"), std::string::npos);
  EXPECT_NE(page1.find("Stage: tls_setup"), std::string::npos);
  EXPECT_NE(page1.find("Elapsed: 120 ms"), std::string::npos);
  EXPECT_NE(page1.find("Req: T9TLS2"), std::string::npos);
  EXPECT_NE(page1.find("Internal heap: 50 KB"), std::string::npos);
  EXPECT_NE(page1.find("Largest block: 24 KB"), std::string::npos);
  EXPECT_NE(page1.find("PSRAM free: 7617 KB"), std::string::npos);
  EXPECT_NE(page1.find("Photograph this screen"), std::string::npos);

  // Page 1 must stay compact (<= 22 lines) so it fits in one e-ink page without scrolling!
  const size_t lineCount = static_cast<size_t>(std::count(page1.begin(), page1.end(), '\n'));
  EXPECT_LE(lineCount, 22U);

  // Page 2+ must preserve full Wi-Fi diagnostics, heap start/end, active client count, and outbox reassurance.
  const std::string page2 = doc.substr(splitPos);
  EXPECT_NE(page2.find("cli=0"), std::string::npos);
  EXPECT_NE(page2.find("tlsPsram=1"), std::string::npos);
  EXPECT_NE(page2.find("pending outbox remain saved"), std::string::npos);
}

TEST(ReadBookYDiagnosticsTest, RepeatedConnectionTestsResetStateCleanlyWithoutCarryover) {
  ConnectionTestReport report;
  for (int iter = 0; iter < 5; ++iter) {
    auto p = makeAllPassProbes();
    if (iter == 1) {
      p.checkTls = [](std::string& d, uint32_t& ms, ReadBookYError& err) {
        d = "TLS 0x8017";
        ms = 80;
        err = makeError(ErrorCode::TlsAllocFailed, NetStage::TlsSetup, "readbooky.social", "T2FAIL", 0, ms);
        err.tlsErr = 0x8017;
        return false;
      };
      EXPECT_FALSE(runConnectionTestStateMachine(p, report, nullptr, "T2FAIL"));
      EXPECT_EQ(report.failedStepIndex, 4);
      EXPECT_EQ(report.failureError.code, ErrorCode::TlsAllocFailed);
    } else if (iter == 3) {
      p.checkWifi = [](std::string& d, uint32_t& ms, ReadBookYError& err) {
        d = "Radio off";
        ms = 1;
        err = makeError(ErrorCode::WifiDisconnected, NetStage::WifiCheck);
        return false;
      };
      EXPECT_FALSE(runConnectionTestStateMachine(p, report, nullptr, "T4WOFF"));
      EXPECT_EQ(report.failedStepIndex, 0);
      EXPECT_EQ(report.steps[4].state, ConnectionStepState::Skipped);
    } else {
      EXPECT_TRUE(runConnectionTestStateMachine(p, report, nullptr, "T" + std::to_string(iter) + "PASS"));
      EXPECT_TRUE(report.allPassed);
      EXPECT_EQ(report.failedStepIndex, -1);
      EXPECT_FALSE(report.failureError.hasError());
      for (size_t i = 0; i < ConnectionTestReport::STEP_COUNT; ++i) {
        EXPECT_EQ(report.steps[i].state, ConnectionStepState::Passed);
      }
    }
  }
}

TEST(ReadBookYLogTest, LogPreservesMbedtlsErrorCodeAcrossFormatAndParse) {
  DiagnosticLogRecord rec;
  rec.timestampSec = 1765000200LL;
  rec.uptimeMs = 45000ULL;
  rec.severity = LogSeverity::Error;
  rec.category = "TLS";
  rec.event = "TLS_SETUP_FAIL";
  rec.requestId = "R8TLS7";
  rec.errorCode = "RBY-TLS-124";
  rec.stage = "tls_setup";
  rec.elapsedMs = 95;
  rec.espErr = 0x7002;
  rec.tlsErr = 0x8017;
  rec.mbedtlsErr = -0x7F00;
  rec.endpoint = "/device/v1/sync";
  rec.result = "int=48KB,blk=16KB";

  const std::string line = DiagnosticLogEngine::formatLine(rec);
  EXPECT_NE(line.find("tls=0x8017"), std::string::npos);
  EXPECT_NE(line.find("mbedtls=-0x7F00"), std::string::npos);

  DiagnosticLogRecord parsed;
  ASSERT_TRUE(DiagnosticLogEngine::parseLine(line, parsed));
  EXPECT_EQ(parsed.espErr, 0x7002);
  EXPECT_EQ(parsed.tlsErr, 0x8017);
  EXPECT_EQ(parsed.mbedtlsErr, -0x7F00);
  EXPECT_EQ(parsed.errorCode, "RBY-TLS-124");
}

TEST(ReadBookYErrorsTest, CrashSummaryFormatsPhonePhotographableAsciiAndRedactsSecrets) {
  CrashSummaryInput in;
  in.firmwareVersion = "1.0.7";
  in.resetReason = "PANIC";
  in.core = 0;
  in.pc = 0x40383D03U;
  in.taskName = "RbySync";
  in.panicMessage = "abort() Bearer eyJhbGciOiJIUzI1NiJ9.secret.sig";
  in.lastErrorCode = "RBY-TLS-124";
  in.lastStage = "tls_setup";
  in.lastRequestId = "R7M2K9";
  in.lastEspErr = 0x7002;
  in.lastTlsErr = 0x8017;
  in.internalFreeBytes = 49152;
  in.largestInternalBlockBytes = 16384;
  in.psramFreeBytes = 7900000;
  in.backtracePcs[0] = 0x40383D03U;
  in.backtracePcs[1] = 0x40376A12U;
  in.backtracePcs[2] = 0x42041122U;
  in.backtracePcs[3] = 0x42042233U;
  in.backtracePcs[4] = 0x42050000U;
  in.backtracePcs[5] = 0x42060000U;
  in.backtraceCount = 6;

  const std::string summary = formatCrashSummaryForScreen(in);
  EXPECT_TRUE(isPureAscii(summary));
  EXPECT_NE(summary.find("FW: ReadBooky 1.0.7 | Core 0"), std::string::npos);
  EXPECT_NE(summary.find("PC: 0x40383D03 | Task: RbySync"), std::string::npos);
  EXPECT_NE(summary.find("Reset: PANIC"), std::string::npos);
  EXPECT_NE(summary.find("RBY-TLS-124"), std::string::npos);
  EXPECT_NE(summary.find("Req:R7M2K9"), std::string::npos);
  EXPECT_NE(summary.find("ESP: 0x7002 | TLS: 0x8017"), std::string::npos);
  EXPECT_NE(summary.find("Int heap: 48 KB | Max blk: 16 KB"), std::string::npos);
  EXPECT_NE(summary.find("BT: 0x40383D03 0x40376A12 0x42041122 0x42042233 0x42050000 0x42060000"),
            std::string::npos);
  // Secret token MUST be redacted
  EXPECT_EQ(summary.find("eyJhbGciOiJIUzI1NiJ9"), std::string::npos);
  EXPECT_NE(summary.find("[REDACTED]"), std::string::npos);
}

#ifdef READBOOKY_DIAG_STANDALONE_TEST
int main() {
  int passed = 0;
  for (const auto& tc : standalone_test::registry()) {
    const int before = standalone_test::gFailures;
    tc.fn();
    if (standalone_test::gFailures == before) {
      ++passed;
      std::cout << "[PASS] " << tc.suite << "." << tc.name << "\n";
    } else {
      std::cout << "[FAIL] " << tc.suite << "." << tc.name << "\n";
    }
  }
  std::cout << "Summary: " << passed << "/" << standalone_test::registry().size() << " tests passed, "
            << standalone_test::gFailures << " assertion failure(s).\n";
  return standalone_test::gFailures == 0 ? 0 : 1;
}
#endif
