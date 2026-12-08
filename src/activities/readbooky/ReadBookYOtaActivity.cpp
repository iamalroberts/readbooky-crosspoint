#include "ReadBookYOtaActivity.h"

#ifdef ENABLE_READBOOKY

#include <Arduino.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <Logging.h>
#include <WiFi.h>

#include <cstdio>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "activities/network/WifiSelectionActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "readbooky/ReadBookYClient.h"
#include "readbooky/ReadBookYConfig.h"
#include "readbooky/ReadBookYErrors.h"
#include "readbooky/ReadBookYOutbox.h"
#include "readbooky/ReadBookYPage.h"
#include "readbooky/ReadBookYSync.h"

namespace readbooky {

namespace {

std::string formatSizeMb(const uint64_t bytes) {
  char buf[32];
  const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
  snprintf(buf, sizeof(buf), "%.2f MB", mb);
  return buf;
}

}  // namespace

ReadBookYOtaActivity::ReadBookYOtaActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("ReadBookYOta", renderer, mappedInput), hasPreloaded_(false) {}

ReadBookYOtaActivity::ReadBookYOtaActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                           const OtaReleaseManifest& preloaded)
    : Activity("ReadBookYOta", renderer, mappedInput), hasPreloaded_(preloaded.isValid()), manifest_(preloaded) {}

bool ReadBookYOtaActivity::preventAutoSleep() {
  return state_ == State::Checking || state_ == State::Installing || state_ == State::Finished;
}

void ReadBookYOtaActivity::onEnter() {
  Activity::onEnter();
  READBOOKY_OTA.begin();

  if (hasPreloaded_ && manifest_.isValid()) {
    showUpdateAvailablePrompt();
    return;
  }
  startCheckFlow();
}

void ReadBookYOtaActivity::onExit() { Activity::onExit(); }

void ReadBookYOtaActivity::startCheckFlow() {
  if (ReadBookYClient::isWifiReady()) {
    runUpdateCheck();
    return;
  }
  WiFi.mode(WIFI_STA);
  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput, /*allowAutoConnect=*/true),
                         [this](const ActivityResult& res) {
                           const bool connected = !res.isCancelled && std::holds_alternative<WifiResult>(res.data) &&
                                                  std::get<WifiResult>(res.data).connected;
                           if (!connected && !ReadBookYClient::isWifiReady()) {
                             finish();
                             return;
                           }
                           runUpdateCheck();
                         });
}

void ReadBookYOtaActivity::runUpdateCheck() {
  if (auto* fcm = renderer.getFontCacheManager()) {
    fcm->releaseSdFontCaches();
  }
  {
    RenderLock lock(*this);
    state_ = State::Checking;
    stageMessage_ = "Checking ReadBooky (" + std::string(ReadBookYOta::activeChannelName()) + ")...";
  }
  requestUpdateAndWait();

  OtaReleaseManifest found;
  std::string err;
  const OtaCheckStatus status = READBOOKY_OTA.checkForUpdate(/*manual=*/true, found, err);

  if (status == OtaCheckStatus::UpToDate) {
    {
      RenderLock lock(*this);
      state_ = State::UpToDate;
    }
    requestUpdate();
    return;
  }

  if (status == OtaCheckStatus::UpdateAvailable) {
    manifest_ = std::move(found);
    showUpdateAvailablePrompt();
    return;
  }

  {
    RenderLock lock(*this);
    errorMessage_ = err.empty() ? "Update check failed." : err;
    state_ = State::Failed;
  }
  requestUpdate();
}

void ReadBookYOtaActivity::showUpdateAvailablePrompt() {
  {
    RenderLock lock(*this);
    state_ = State::UpdateAvailable;
  }

  const char* options[] = {"Later", "Install"};
  // Explicit user confirmation required — never install silently.
  popup_.show("Update Available", options, 2, 1, [this](const int idx) {
    if (idx == 1) {
      handleInstallRequested();
    } else {
      READBOOKY_OTA.dismissReleasePrompt(manifest_.releaseId);
      finish();
    }
  });
  requestUpdate();
}

void ReadBookYOtaActivity::handleInstallRequested() {
  const size_t importantSocial = READBOOKY_OUTBOX.importantPendingCount();
  const size_t queuedPage = READBOOKY_PAGE.totalQueuedOfflineCount();

  if (importantSocial > 0 || queuedPage > 0) {
    {
      RenderLock lock(*this);
      state_ = State::ConfirmUnsynced;
    }

    std::string msg = "Unsynced changes waiting:\n";
    if (importantSocial > 0) {
      msg += "- " + std::to_string(importantSocial) + " highlights/comments\n";
    }
    if (queuedPage > 0) {
      msg += "- " + std::to_string(queuedPage) + " Page questions\n";
    }
    msg += "Sync before installing update?";

    const char* opts[] = {"Sync First", "Install Anyway", "Cancel"};
    popup_.showMessage("Unsynced Changes", msg.c_str(), opts, 3, 0, [this](const int idx) {
      if (idx == 0) {
        runSyncThenInstall();
      } else if (idx == 1) {
        ensureWifiAndInstall();
      } else {
        showUpdateAvailablePrompt();
      }
    });
    requestUpdate();
    return;
  }

  ensureWifiAndInstall();
}

void ReadBookYOtaActivity::runSyncThenInstall() {
  if (!ReadBookYClient::isWifiReady()) {
    WiFi.mode(WIFI_STA);
    startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput, /*allowAutoConnect=*/true),
                           [this](const ActivityResult& res) {
                             const bool connected = !res.isCancelled && std::holds_alternative<WifiResult>(res.data) &&
                                                    std::get<WifiResult>(res.data).connected;
                             if (!connected && !ReadBookYClient::isWifiReady()) {
                               showUpdateAvailablePrompt();
                               return;
                             }
                             runSyncThenInstall();
                           });
    return;
  }
  if (auto* fcm = renderer.getFontCacheManager()) {
    fcm->releaseSdFontCaches();
  }

  {
    RenderLock lock(*this);
    state_ = State::Checking;
    stageMessage_ = "Syncing ReadBooky changes...";
  }
  requestUpdateAndWait();

  std::string syncErr;
  const bool ok = READBOOKY_SYNC.syncAllNow(syncErr);
  if (!ok) {
    {
      RenderLock lock(*this);
      state_ = State::ConfirmUnsynced;
    }
    const ReadBookYError diagErr = READBOOKY_SYNC.lastDiagError();
    const std::string detail = diagErr.hasError() ? formatCompactErrorSummary(diagErr)
                                                  : (syncErr.empty() ? std::string("error") : syncErr);
    std::string msg = "Sync did not finish: " + detail + "\nYour data on SD stays intact. Install anyway?";
    const char* opts[] = {"Install Anyway", "Cancel"};
    popup_.showMessage("Sync Warning", msg.c_str(), opts, 2, 1, [this](const int idx) {
      if (idx == 0) {
        ensureWifiAndInstall();
      } else {
        showUpdateAvailablePrompt();
      }
    });
    requestUpdate();
    return;
  }

  ensureWifiAndInstall();
}

void ReadBookYOtaActivity::ensureWifiAndInstall() {
  if (ReadBookYClient::isWifiReady()) {
    executeInstall();
    return;
  }
  WiFi.mode(WIFI_STA);
  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput, /*allowAutoConnect=*/true),
                         [this](const ActivityResult& res) {
                           const bool connected = !res.isCancelled && std::holds_alternative<WifiResult>(res.data) &&
                                                  std::get<WifiResult>(res.data).connected;
                           if (!connected && !ReadBookYClient::isWifiReady()) {
                             showUpdateAvailablePrompt();
                             return;
                           }
                           executeInstall();
                         });
}

void ReadBookYOtaActivity::executeInstall() {
  if (auto* fcm = renderer.getFontCacheManager()) {
    fcm->releaseSdFontCaches();
  }
  {
    RenderLock lock(*this);
    state_ = State::Installing;
    installStage_ = OtaInstallStage::Preparing;
    progressDone_ = 0;
    progressTotal_ = manifest_.size;
    lastRenderedPercent_ = -1;
    stageMessage_ = "Preparing update...";
  }
  requestUpdateAndWait();

  std::string err;
  const bool ok = READBOOKY_OTA.installRelease(
      manifest_,
      [this](const OtaInstallStage stage, const uint64_t done, const uint64_t total, const char* msg) {
        const int pct = (total > 0) ? static_cast<int>((done * 100ULL) / total) : 0;
        const bool stageChanged = (stage != installStage_);
        const bool pctStep = (pct >= lastRenderedPercent_ + 4) || (pct == 100 && lastRenderedPercent_ != 100);
        if (!stageChanged && !pctStep) return;

        {
          RenderLock lock(*this);
          installStage_ = stage;
          progressDone_ = done;
          progressTotal_ = total;
          lastRenderedPercent_ = stageChanged ? 0 : pct;
          stageMessage_ = msg ? msg : "";
        }
        requestUpdate(true);
      },
      err);

  if (!ok) {
    {
      RenderLock lock(*this);
      errorMessage_ = err.empty() ? "Update installation failed." : err;
      state_ = State::Failed;
    }
    requestUpdate();
    return;
  }

  {
    RenderLock lock(*this);
    state_ = State::Finished;
  }
  requestUpdateAndWait();
  delay(2500);
  {
    RenderLock lock(*this);
    state_ = State::ShuttingDown;
  }
}

void ReadBookYOtaActivity::render(RenderLock&&) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int pageWidth = renderer.getScreenWidth();
  const int pageHeight = renderer.getScreenHeight();
  const int lineH = renderer.getLineHeight(UI_10_FONT_ID);
  const int midY = (pageHeight - lineH) / 2;

  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, "ReadBooky Update");

  if (state_ == State::Checking) {
    renderer.drawCenteredText(UI_10_FONT_ID, midY, stageMessage_.c_str());
  } else if (state_ == State::UpToDate) {
    renderer.drawCenteredText(UI_10_FONT_ID, midY - lineH, "Up to Date", true, EpdFontFamily::BOLD);
    std::string line1 = "ReadBooky v" + std::string(READBOOKY_FIRMWARE_VERSION) + " (" +
                        ReadBookYOta::activeChannelName() + ")";
    renderer.drawCenteredText(UI_10_FONT_ID, midY + metrics.verticalSpacing, line1.c_str());
    std::string line2 = "CrossPoint Base: " + std::string(CROSSPOINT_VERSION);
    renderer.drawCenteredText(SMALL_FONT_ID, midY + lineH + metrics.verticalSpacing * 2, line2.c_str());
    const auto labels = mappedInput.mapLabels("Back", "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  } else if (state_ == State::UpdateAvailable || state_ == State::ConfirmUnsynced) {
    int y = metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing * 2;
    const int side = metrics.contentSidePadding;

    std::string verLine = "Current: v" + std::string(READBOOKY_FIRMWARE_VERSION) + "  ->  New: v" + manifest_.version;
    renderer.drawText(UI_10_FONT_ID, side, y, verLine.c_str(), true, EpdFontFamily::BOLD);
    y += lineH + metrics.verticalSpacing;

    std::string metaLine = "Channel: " + manifest_.channel + "   Size: " + formatSizeMb(manifest_.size) +
                           (manifest_.required ? "   [Required]" : "   [Optional]");
    renderer.drawText(SMALL_FONT_ID, side, y, metaLine.c_str());
    y += lineH + metrics.verticalSpacing;

    if (!manifest_.crosspointBaseVersion.empty()) {
      std::string baseLine = "CrossPoint Base: " + manifest_.crosspointBaseVersion;
      renderer.drawText(SMALL_FONT_ID, side, y, baseLine.c_str());
      y += lineH + metrics.verticalSpacing;
    }

    if (!manifest_.releaseNotes.empty()) {
      const Rect notesBounds{side, y, pageWidth - side * 2, std::max(40, (pageHeight / 2) - y - 10)};
      UITheme::drawCenteredWrappedText(renderer, notesBounds, SMALL_FONT_ID, manifest_.releaseNotes.c_str(), 4, true,
                                       EpdFontFamily::REGULAR, UITheme::TextVerticalAlignment::TOP);
    }

    if (popup_.processRender(renderer, mappedInput)) return;
  } else if (state_ == State::Installing) {
    const char* title = "Updating ReadBooky";
    if (installStage_ == OtaInstallStage::Downloading) title = "Downloading Update";
    else if (installStage_ == OtaInstallStage::Verifying) title = "Verifying Firmware";
    else if (installStage_ == OtaInstallStage::Flashing) title = "Installing Update";

    renderer.drawCenteredText(UI_10_FONT_ID, midY - lineH * 2, title, true, EpdFontFamily::BOLD);
    renderer.drawCenteredText(SMALL_FONT_ID, midY - lineH, stageMessage_.c_str());

    if (installStage_ == OtaInstallStage::Downloading || installStage_ == OtaInstallStage::Flashing) {
      const int pct = (progressTotal_ > 0) ? static_cast<int>((progressDone_ * 100ULL) / progressTotal_) : 0;
      int y = midY + metrics.verticalSpacing;
      GUI.drawProgressBar(
          renderer, Rect{metrics.contentSidePadding, y, pageWidth - metrics.contentSidePadding * 2, metrics.progressBarHeight},
          pct, 100);
      y += metrics.progressBarHeight + lineH + metrics.verticalSpacing * 2;
      std::string byteLine = formatSizeMb(progressDone_) + " / " + formatSizeMb(progressTotal_);
      renderer.drawCenteredText(SMALL_FONT_ID, y, byteLine.c_str());
    }
  } else if (state_ == State::Finished) {
    renderer.drawCenteredText(UI_10_FONT_ID, midY - lineH, "Update Installed", true, EpdFontFamily::BOLD);
    std::string msg = "Restarting into ReadBooky v" + manifest_.version + "...";
    renderer.drawCenteredText(UI_10_FONT_ID, midY + metrics.verticalSpacing, msg.c_str());
  } else if (state_ == State::Failed) {
    renderer.drawCenteredText(UI_10_FONT_ID, midY - lineH * 2, "Update Failed", true, EpdFontFamily::BOLD);
    const Rect errBounds{metrics.contentSidePadding, midY, pageWidth - metrics.contentSidePadding * 2,
                         pageHeight - midY - metrics.buttonHintsHeight};
    UITheme::drawCenteredWrappedText(renderer, errBounds, UI_10_FONT_ID, errorMessage_.c_str(), 5, true,
                                     EpdFontFamily::REGULAR, UITheme::TextVerticalAlignment::TOP);
    const auto labels = mappedInput.mapLabels("Back", "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }

  renderer.displayBuffer();
}

void ReadBookYOtaActivity::loop() {
  if (state_ == State::UpdateAvailable || state_ == State::ConfirmUnsynced) {
    if (popup_.handleInput(mappedInput, [this] { requestUpdate(); })) return;
    finish();
    return;
  }

  if (state_ == State::UpToDate || state_ == State::Failed) {
    int x = 0;
    int y = 0;
    if (mappedInput.wasPressed(MappedInputManager::Button::Back) || mappedInput.wasScreenTapped(x, y)) {
      finish();
    }
    return;
  }

  if (state_ == State::ShuttingDown) {
    ESP.restart();
  }
}

}  // namespace readbooky

#endif  // ENABLE_READBOOKY
