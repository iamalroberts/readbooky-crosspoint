#include "ReadBookYDiagnosticsActivity.h"

#ifdef ENABLE_READBOOKY

#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <Memory.h>
#include <TrustedTime.h>
#include <WiFi.h>

#include <algorithm>
#include <cstdio>
#include <ctime>

#include "MappedInputManager.h"
#include "ReadBookYRecentErrorsActivity.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/reader/DictionaryDefinitionActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "readbooky/ReadBookYAuth.h"
#include "readbooky/ReadBookYClient.h"
#include "readbooky/ReadBookYConfig.h"
#include "readbooky/ReadBookYLog.h"
#include "readbooky/ReadBookYNotifications.h"
#include "readbooky/ReadBookYOutbox.h"
#include "readbooky/ReadBookYPage.h"
#include "util/Timezones.h"

namespace fui = freeink::ui;

namespace readbooky {

namespace {

constexpr int ACTION_CONN_TEST = 0;
constexpr int ACTION_SYNC_TEST = 1;
constexpr int ACTION_RECENT_ERRORS = 2;
constexpr int ACTION_BACK = 3;
constexpr int ACTION_COUNT = 4;

std::string formatLocalClockShort(const int64_t epochSec, const uint64_t uptimeMs) {
  if (epochSec > 0) {
    const time_t t = static_cast<time_t>(epochSec);
    struct tm tmBuf {};
    if (localtime_r(&t, &tmBuf)) {
      char buf[32];
      snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d", tmBuf.tm_year + 1900, tmBuf.tm_mon + 1, tmBuf.tm_mday,
               tmBuf.tm_hour, tmBuf.tm_min);
      return buf;
    }
  }
  return "Untrusted (up " + DiagnosticLogEngine::formatUptime(uptimeMs) + ")";
}

std::string formatLocalTimeOfDay(const int64_t epochSec, const uint64_t uptimeMs) {
  if (epochSec > 0) {
    const time_t t = static_cast<time_t>(epochSec);
    struct tm tmBuf {};
    if (localtime_r(&t, &tmBuf)) {
      char buf[24];
      snprintf(buf, sizeof(buf), "%02d:%02d:%02d", tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec);
      return buf;
    }
  }
  if (uptimeMs > 0) {
    return "up " + DiagnosticLogEngine::formatUptime(uptimeMs);
  }
  return "Never";
}

const char* stepBadge(const ConnectionStepState state) {
  switch (state) {
    case ConnectionStepState::Passed:
      return "[OK] ";
    case ConnectionStepState::Failed:
      return "[FAIL] ";
    case ConnectionStepState::Running:
      return "[..] ";
    case ConnectionStepState::Skipped:
      return "[--] ";
    case ConnectionStepState::Pending:
    default:
      return "[  ] ";
  }
}

std::string formatSyncReportDocument(const SyncTestReport& report) {
  std::string doc;
  doc += "READBOOKY SYNC TEST\n";
  doc += "Test ID: " + report.testId + " | FW: " + std::string(READBOOKY_FIRMWARE_VERSION) + "\n";
  if (!report.requestId.empty()) {
    doc += "Request: " + report.requestId + "\n";
  }
  doc += "Result: ";
  doc += report.ok ? (report.rejected > 0 ? "PARTIAL REJECT" : "SUCCESS") : "FAILED";
  if (report.httpStatus > 0) {
    doc += " (HTTP " + std::to_string(report.httpStatus) + ")";
  }
  doc += "\n";
  doc += "Elapsed: " + formatElapsedShort(report.elapsedMs);
  if (!report.stageSummary.empty()) {
    doc += " | Stage: " + sanitizeDiagAscii(report.stageSummary, 40);
  }
  doc += "\n";

  if (!report.ok && report.error.hasError()) {
    doc += "\nERROR\n";
    doc += "Code: " + report.error.codeStr + "\n";
    if (report.error.espErr != 0) {
      doc += "ESP: " + formatHexCode(report.error.espErr) + "\n";
    }
    if (report.error.tlsErr != 0 || report.error.mbedtlsErr != 0) {
      doc += "TLS: " + formatHexCode(report.error.tlsErr);
      if (report.error.mbedtlsErr != 0) {
        doc += " / mbedTLS: " + formatHexCode(report.error.mbedtlsErr, true);
      }
      doc += "\n";
    }
    doc += "Stage: " + std::string(stageName(report.error.stage)) + "\n";
    if (!report.error.detail.empty()) {
      doc += sanitizeDiagAscii(report.error.detail, 120) + "\n";
    }
  }

  const MemoryTelemetry mem = ReadBookYClient::captureMemoryTelemetry();
  const uint32_t intFree =
      report.error.internalFreeBytes > 0 ? report.error.internalFreeBytes : mem.internalFreeBytes;
  const uint32_t maxBlk = report.error.largestInternalBlockBytes > 0 ? report.error.largestInternalBlockBytes
                                                                     : mem.largestInternalBlockBytes;
  const uint32_t psramFree = report.error.psramFreeBytes > 0 ? report.error.psramFreeBytes : mem.psramFreeBytes;
  doc += "\nInternal heap: " + formatKbShort(intFree) + " | Max blk: " + formatKbShort(maxBlk) + "\n";
  if (psramFree > 0) {
    doc += "PSRAM free: " + formatKbShort(psramFree) + "\n";
  }

  doc += "\nQUEUE & CHANGES\n";
  doc += "Pending before: " + std::to_string(report.pendingBefore) +
         " | After: " + std::to_string(report.pendingAfter) + "\n";
  doc += "Uploaded: " + std::to_string(report.uploaded) + " (accepted " + std::to_string(report.accepted) +
         ", rejected " + std::to_string(report.rejected) + ")\n";
  doc += "Changes returned: " + std::to_string(report.changesReturned) + "\n";

  if (!report.ok) {
    doc += "\nAll pending local changes were kept safely on this device.\n";
  }

  doc += "\nPhotograph this screen and send it to ReadBooky support.\n";
  return doc;
}

}  // namespace

ReadBookYDiagnosticsActivity::ReadBookYDiagnosticsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                           const LaunchMode mode)
    : UiListActivity("ReadBookYDiagnostics", renderer, mappedInput),
      launchMode_(mode),
      pendingAutoRun_(mode != LaunchMode::Overview) {}

void ReadBookYDiagnosticsActivity::onEnter() {
  UiListActivity::onEnter();
  READBOOKY_DIAG.begin();
  refreshSnapshot();
}

void ReadBookYDiagnosticsActivity::loop() {
  if (pendingAutoRun_) {
    pendingAutoRun_ = false;
    if (launchMode_ == LaunchMode::AutoRunConnectionTest) {
      runConnectionTest();
      return;
    }
    if (launchMode_ == LaunchMode::AutoRunSyncTest) {
      runSyncTest();
      return;
    }
  }
  UiListActivity::loop();
}

int ReadBookYDiagnosticsActivity::listCount() const { return ACTION_COUNT; }

const char* ReadBookYDiagnosticsActivity::headerTitle() const { return "ReadBooky Diagnostics"; }

bool ReadBookYDiagnosticsActivity::handleCustomInput() {
  return popup_.handleInput(mappedInput, [this] { requestUpdate(); });
}

void ReadBookYDiagnosticsActivity::refreshSnapshot() {
  summaryLines_.clear();
  const DiagnosticStatus st = READBOOKY_DIAG.status();
  const WifiLinkSnapshot wifi = ReadBookYClient::captureWifiSnapshot();
  const WifiLinkState linkState = classifyWifiLink(wifi);
  const MemoryTelemetry mem = ReadBookYClient::captureMemoryTelemetry();
  const int64_t trustedSec = trustedtime::trustedNow();
  const uint64_t upMs = ReadBookYLog::currentUptimeMs();

  char tzBuf[24] = "UTC";
  timezones::formatOffset(timezones::activeIndex(), tzBuf, sizeof(tzBuf));

  // 1. Device & firmware
  summaryLines_.push_back(std::string("Device: X4 Pro | RBY ") + READBOOKY_FIRMWARE_VERSION + " | ID " +
                          formatShortDeviceId(READBOOKY_AUTH.deviceId()));

  // 2. Ground-truth Wi-Fi & IP (SSID shown locally on-device only, never sent to backend)
  if (linkState == WifiLinkState::ConnectedWithGateway || linkState == WifiLinkState::AssociatedNoGateway) {
    const std::string ssid = sanitizeDiagAscii(wifi.ssid, 20);
    summaryLines_.push_back("Wi-Fi: Connected | " + (ssid.empty() ? "Hidden" : ssid) + " | " +
                            std::to_string(wifi.rssi) + " dBm");
    summaryLines_.push_back("IP: " + wifi.localIp + " | GW: " + (wifi.hasGateway ? wifi.gatewayIp : std::string("None")));
  } else if (linkState == WifiLinkState::AssociatedNoIp) {
    const std::string ssid = sanitizeDiagAscii(wifi.ssid, 20);
    summaryLines_.push_back("Wi-Fi: Assoc (no IP) | " + (ssid.empty() ? "Hidden" : ssid));
    summaryLines_.push_back("IP: Waiting DHCP");
  } else if (linkState == WifiLinkState::RadioOff) {
    summaryLines_.push_back("Wi-Fi: Radio off (connects on test)");
    summaryLines_.push_back("IP: None");
  } else {
    summaryLines_.push_back("Wi-Fi: Not associated");
    summaryLines_.push_back("IP: None");
  }

  // 3. Memory telemetry (internal DRAM + largest block + PSRAM)
  summaryLines_.push_back("Heap: Int " + formatKbShort(mem.internalFreeBytes) + " | Max " +
                          formatKbShort(mem.largestInternalBlockBytes) + " | PSRAM " +
                          formatKbShort(mem.psramFreeBytes));

  // 4. Clock & timezone
  summaryLines_.push_back("Clock: " + formatLocalClockShort(trustedSec, upMs));
  summaryLines_.push_back(std::string("Time trusted: ") + (trustedSec > 0 ? "YES" : "NO") + " | TZ: " + tzBuf);

  // 5. Last server contact
  if (st.lastServerContactSec > 0 || st.lastServerContactUptimeMs > 0) {
    std::string contact = "Last contact: " + formatLocalTimeOfDay(st.lastServerContactSec, st.lastServerContactUptimeMs);
    contact += st.lastServerContactOk ? " - OK" : " - FAIL";
    if (st.lastServerContactHttp > 0) contact += " (" + std::to_string(st.lastServerContactHttp) + ")";
    summaryLines_.push_back(contact);
  } else {
    summaryLines_.push_back("Last contact: Never");
  }

  // 6. Last successful sync
  if (st.lastSyncSuccessSec > 0 || st.lastSyncSuccessUptimeMs > 0) {
    std::string syncLine = "Last sync: " + formatLocalTimeOfDay(st.lastSyncSuccessSec, st.lastSyncSuccessUptimeMs);
    if (st.lastSyncDurationMs > 0) syncLine += " (" + formatElapsedShort(st.lastSyncDurationMs) + ")";
    if (!st.lastSyncRequestId.empty()) syncLine += " " + st.lastSyncRequestId;
    summaryLines_.push_back(syncLine);
  } else {
    summaryLines_.push_back("Last sync: Never");
  }

  // 6b. Notifications status & last notification sync
  {
    const size_t notifUnread = READBOOKY_NOTIFS.totalUnreadCount();
    const size_t notifPending = READBOOKY_NOTIFS.pendingReadOpCount();
    std::string nLine = "Notifs: " + std::to_string(notifUnread) + " unread";
    if (notifPending > 0) nLine += " (" + std::to_string(notifPending) + " read queued)";
    if (st.lastNotifSyncSec > 0 || st.lastNotifSyncUptimeMs > 0) {
      if (st.lastNotifSyncOk) {
        nLine += " | OK";
        if (trustedSec > 0 && st.lastNotifSyncSec > 0) {
          nLine += " (" + formatRelativeAge(trustedSec, st.lastNotifSyncSec) + " ago)";
        }
      } else {
        nLine += " | FAIL";
        if (!st.lastNotifErrorCode.empty()) nLine += " " + st.lastNotifErrorCode;
        if (!st.lastNotifRequestId.empty()) nLine += " " + st.lastNotifRequestId;
      }
    }
    summaryLines_.push_back(nLine);
  }

  // 7. Pending queue & oldest pending age
  const size_t pendingOps = READBOOKY_OUTBOX.pendingCount();
  const size_t pendingPage = READBOOKY_PAGE.totalQueuedOfflineCount();
  std::string qLine = "Pending: " + std::to_string(pendingOps) + " ops";
  if (pendingPage > 0) qLine += ", " + std::to_string(pendingPage) + " Page";
  if (pendingOps > 0) {
    const int64_t oldestMs = READBOOKY_OUTBOX.oldestPendingCreatedAtMs();
    if (oldestMs > 0 && trustedSec > 0) {
      qLine += " (oldest " + formatRelativeAge(trustedSec, oldestMs / 1000LL) + ")";
    }
  }
  summaryLines_.push_back(qLine);

  // 8. Last error summary (code + stage + low-level ESP/TLS + request ID)
  if (st.lastError.hasError()) {
    summaryLines_.push_back("Last error: " + st.lastError.codeStr + " - " +
                            errorDescriptor(st.lastError.code).shortSummary);
    std::string meta = "Stage: " + std::string(stageName(st.lastError.stage));
    if (st.lastError.tlsErr != 0) meta += " | TLS " + formatHexCode(st.lastError.tlsErr);
    else if (st.lastError.espErr != 0) meta += " | ESP " + formatHexCode(st.lastError.espErr);
    if (!st.lastError.requestId.empty()) meta += " | " + st.lastError.requestId;
    summaryLines_.push_back(meta);
  } else {
    summaryLines_.push_back("Last error: None");
  }

  // Update recent error count badge
  std::vector<DiagnosticLogRecord> recent;
  READBOOKY_LOG.readRecentErrors(recent, DIAG_RECENT_ERRORS_LIMIT);
  recentErrorCount_ = recent.size();
  recentErrorsBadge_ = std::to_string(recentErrorCount_);

  const char* labels[ACTION_COUNT] = {"Run Connection Test", "Run Sync Test", "Recent Errors", "Back"};
  for (int i = 0; i < ACTION_COUNT; ++i) {
    actionItems_[i] = {};
    actionItems_[i].label = labels[i];
    actionItems_[i].value = (i == ACTION_RECENT_ERRORS && recentErrorCount_ > 0) ? recentErrorsBadge_.c_str() : nullptr;
    actionItems_[i].actionValue = static_cast<int16_t>(i);
  }
}

void ReadBookYDiagnosticsActivity::buildScreen(UiScreen& screen) {
  refreshSnapshot();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  screen.setContentMarginFromScreen(fui::Insets{
      static_cast<int16_t>(safe.y + metrics.topPadding + metrics.headerHeight),
      static_cast<int16_t>(renderer.getScreenWidth() - (safe.x + safe.width)),
      static_cast<int16_t>(renderer.getScreenHeight() - (safe.y + safe.height)), static_cast<int16_t>(safe.x)});

  const fui::TextStyle lineStyle = screen.theme().smallText;
  const int16_t lineH = static_cast<int16_t>(std::max<int>(18, screen.target().lineHeight(lineStyle.font) + 3));
  const int16_t pad = screen.theme().headerSidePadding;

  // Reserve room for the 4 action rows at the bottom while displaying as many summary lines as fit cleanly.
  const int16_t availableH = screen.contentRect().height;
  const int16_t minActionBandH = static_cast<int16_t>(std::min<int>(availableH / 2, 220));
  const int16_t maxSummaryH = static_cast<int16_t>(std::max<int>(lineH * 4, availableH - minActionBandH));
  const size_t maxLines = static_cast<size_t>(std::max<int>(1, (maxSummaryH - 12) / lineH));
  const size_t drawCount = std::min(summaryLines_.size(), maxLines);

  screen.spacer(4);
  for (size_t i = 0; i < drawCount; ++i) {
    const fui::Rect row = screen.takeTop(lineH);
    screen.target().text(row.inset(fui::Insets{0, pad, 0, pad}), summaryLines_[i].c_str(), lineStyle);
  }

  const fui::Rect rule = screen.takeTop(8);
  screen.target().fill(fui::Rect{static_cast<int16_t>(rule.x + pad), static_cast<int16_t>(rule.y + 3),
                                 static_cast<int16_t>(std::max<int>(0, rule.width - pad * 2)), 1},
                       fui::Paint::solid(fui::Color::Black));

  listProps_ = {};
  listProps_.items = actionItems_;
  listProps_.count = ACTION_COUNT;
  listProps_.action = ACTION_ROW;
  listProps_.inputMask = fui::InputTouch;
  listProps_.valueInset = 8;
  listProps_.labelText = screen.theme().smallText;
  syncListViewport(screen, listProps_);
  screen.list(listProps_);
}

void ReadBookYDiagnosticsActivity::drawChrome() {
  GUI.drawHeader(renderer, UITheme::getInstance().getHeaderRect(renderer, true, false), headerTitle());
}

void ReadBookYDiagnosticsActivity::render(RenderLock&& lock) {
  if (popup_.processRender(renderer, mappedInput)) return;
  UiListActivity::render(std::move(lock));
}

void ReadBookYDiagnosticsActivity::paintConnectionTestProgress(const ConnectionTestReport& report) {
  RenderLock lock;
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  renderer.clearScreen();
  GUI.drawHeader(renderer, UITheme::getInstance().getHeaderRect(renderer, true, false), "Connection Test");

  int y = safe.y + metrics.topPadding + metrics.headerHeight + 14;
  const int x = safe.x + metrics.contentSidePadding;
  const int stepY = std::max(24, renderer.getLineHeight(UI_10_FONT_ID) + 8);

  const std::string idLine = "Test ID: " + report.testId;
  renderer.drawText(UI_10_FONT_ID, x, y, idLine.c_str());
  y += stepY + 4;

  for (size_t i = 0; i < ConnectionTestReport::STEP_COUNT; ++i) {
    const auto& step = report.steps[i];
    std::string line = std::string(stepBadge(step.state)) + step.label;
    if (!step.detail.empty()) {
      line += " - " + step.detail;
    }
    renderer.drawText(UI_10_FONT_ID, x, y, line.c_str());
    y += stepY;
  }

  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void ReadBookYDiagnosticsActivity::showReportDocument(const std::string& title, const std::string& body) {
  auto viewer = makeUniqueNoThrow<DictionaryDefinitionActivity>(renderer, mappedInput, title, body);
  if (viewer) {
    startActivityForResult(std::move(viewer), [this](const ActivityResult&) { requestUpdate(true); });
  } else {
    const char* opts[] = {"OK"};
    popup_.showMessage(title.c_str(), body.c_str(), opts, 1, 0, [](int) {});
    requestUpdate();
  }
}

void ReadBookYDiagnosticsActivity::runConnectionTest(const bool allowWifiPrompt) {
  if (auto* fcm = renderer.getFontCacheManager()) {
    fcm->releaseSdFontCaches();
  }
  const WifiLinkSnapshot snap = ReadBookYClient::captureWifiSnapshot();
  if (allowWifiPrompt && !isWifiAssociated(snap)) {
    // CrossPoint turns Wi-Fi off across reboots / settings exits; auto-connect saved Wi-Fi first
    // so Connection Test tests the real network instead of failing immediately on an idle radio.
    startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput, /*allowAutoConnect=*/true),
                           [this](const ActivityResult&) { runConnectionTest(/*allowWifiPrompt=*/false); });
    return;
  }

  ConnectionTestReport report;
  READBOOKY_DIAG.runHardwareConnectionTest(
      report, [this](const ConnectionTestReport& progress) { paintConnectionTestProgress(progress); });
  showReportDocument(
      report.allPassed ? "Connection Test OK" : "Connection Test Failed",
      formatConnectionTestReportDocument(report, READBOOKY_FIRMWARE_VERSION,
                                         formatShortDeviceId(READBOOKY_AUTH.deviceId())));
}

void ReadBookYDiagnosticsActivity::runSyncTest(const bool allowWifiPrompt) {
  if (auto* fcm = renderer.getFontCacheManager()) {
    fcm->releaseSdFontCaches();
  }
  if (allowWifiPrompt && !ReadBookYClient::isWifiReady()) {
    startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput, /*allowAutoConnect=*/true),
                           [this](const ActivityResult& res) {
                             if (!res.isCancelled || ReadBookYClient::isWifiReady()) {
                               runSyncTest(/*allowWifiPrompt=*/false);
                             } else {
                               requestUpdate();
                             }
                           });
    return;
  }

  SyncTestReport report;
  READBOOKY_DIAG.runHardwareSyncTest(report, [this](const char* stageText) {
    RenderLock lock;
    GUI.drawPopup(renderer, stageText ? stageText : "Running Sync Test...");
  });
  showReportDocument(report.ok ? "Sync Test Complete" : "Sync Test Failed", formatSyncReportDocument(report));
}

void ReadBookYDiagnosticsActivity::activateIndex(const int index) {
  if (popup_.isActive()) return;
  app.clearTapFlash();
  if (index == ACTION_CONN_TEST) {
    runConnectionTest();
  } else if (index == ACTION_SYNC_TEST) {
    runSyncTest();
  } else if (index == ACTION_RECENT_ERRORS) {
    startActivityForResult(std::make_unique<ReadBookYRecentErrorsActivity>(renderer, mappedInput),
                           [this](const ActivityResult&) { requestUpdate(); });
  } else if (index == ACTION_BACK) {
    finish();
  }
}

}  // namespace readbooky

#endif  // ENABLE_READBOOKY
