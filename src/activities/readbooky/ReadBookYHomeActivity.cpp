#include "ReadBookYHomeActivity.h"

#ifdef ENABLE_READBOOKY

#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <Logging.h>
#include <WiFi.h>

#include <cstdio>

#include "MappedInputManager.h"
#include "ReadBookYDiagnosticsActivity.h"
#include "ReadBookYLibraryActivity.h"
#include "ReadBookYLoginActivity.h"
#include "ReadBookYNotificationsActivity.h"
#include "ReadBookYOtaActivity.h"
#include "ReadBookYPageHistoryActivity.h"
#include "ReadBookYSettingsActivity.h"
#include "activities/network/WifiSelectionActivity.h"
#include "components/UITheme.h"
#include "readbooky/ReadBookYAuth.h"
#include "readbooky/ReadBookYClient.h"
#include "readbooky/ReadBookYDiagnostics.h"
#include "readbooky/ReadBookYErrors.h"
#include "readbooky/ReadBookYNotifications.h"
#include "readbooky/ReadBookYOta.h"
#include "readbooky/ReadBookYOutbox.h"
#include "readbooky/ReadBookYPage.h"
#include "readbooky/ReadBookYStorage.h"
#include "readbooky/ReadBookYSync.h"

namespace fui = freeink::ui;

namespace readbooky {

ReadBookYHomeActivity::ReadBookYHomeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("ReadBookYHome", renderer, mappedInput) {}

void ReadBookYHomeActivity::onEnter() {
  UiListActivity::onEnter();
  READBOOKY_SYNC.begin();
  READBOOKY_OTA.begin();
  rebuildRows();

  const std::string rollbackMsg = READBOOKY_OTA.consumeRollbackNotice();
  if (!rollbackMsg.empty()) {
    const char* opts[] = {"OK"};
    popup_.showMessage("Update Rolled Back", rollbackMsg.c_str(), opts, 1, 0, [](int) {});
    requestUpdate();
  }
}

int ReadBookYHomeActivity::listCount() const { return static_cast<int>(rows_.size()); }

const char* ReadBookYHomeActivity::headerTitle() const { return "ReadBooky"; }

bool ReadBookYHomeActivity::handleCustomInput() {
  return popup_.handleInput(mappedInput, [this] { requestUpdate(); });
}

void ReadBookYHomeActivity::rebuildRows() {
  rows_.clear();
  hasContinueBook_ = false;
  hasPendingUpdate_ = READBOOKY_OTA.hasPendingPrompt(pendingUpdate_);

  if (hasPendingUpdate_) {
    rows_.push_back({RowKind::UpdateAvailable, "Update Available: v" + pendingUpdate_.version,
                     "ReadBooky (" + pendingUpdate_.channel + ") - Install or dismiss",
                     pendingUpdate_.required ? "Required" : "Install"});
  }

  if (!READBOOKY_AUTH.isSignedIn()) {
    rows_.push_back({RowKind::SignIn, "Sign In to ReadBooky", "Use your ReadBooky email and password", ""});
    rows_.push_back({RowKind::Settings, "ReadBooky Settings", "Software updates, Wi-Fi, dictionary, device info", ""});
  } else {
    std::vector<ReadBookYBookMeta> lib;
    if (ReadBookYStorage::loadLibraryCache(lib)) {
      for (const auto& b : lib) {
        if (b.downloaded && !b.localPath.empty() && Storage.exists(b.localPath.c_str())) {
          continueBook_ = b;
          hasContinueBook_ = true;
          READBOOKY_PAGE.refreshUnreadFlagForJourney(b.journeyId);
          break;
        }
      }
    }

    if (hasContinueBook_) {
      char pctBuf[24];
      snprintf(pctBuf, sizeof(pctBuf), "%.0f%%", continueBook_.progress.progressPercent);
      std::string sub = continueBook_.author.empty() ? continueBook_.journeyName : continueBook_.author;
      const size_t bookUnread = READBOOKY_NOTIFS.unreadCountForJourney(continueBook_.journeyId);
      if (bookUnread > 0) {
        if (!sub.empty()) sub += " - ";
        sub += std::to_string(bookUnread) + " new";
      }
      if (READBOOKY_PAGE.hasUnreadForJourney(continueBook_.journeyId)) {
        sub += " - Page found an answer";
      }
      rows_.push_back({RowKind::ContinueReading, "Continue: " + continueBook_.title, sub, pctBuf});
    }

    {
      const size_t totalUnread = READBOOKY_NOTIFS.totalUnreadCount();
      std::string actLabel = totalUnread > 0 ? ("* Activity (" + std::to_string(totalUnread) + ")") : "Activity";
      std::string actSub =
          totalUnread > 0
              ? (std::to_string(totalUnread) + " unread notification" + (totalUnread == 1 ? "" : "s"))
              : "Recent comments and replies";
      std::string actVal = totalUnread > 0 ? (std::to_string(totalUnread) + " NEW") : "";
      rows_.push_back({RowKind::Activity, actLabel, actSub, actVal});
    }

    rows_.push_back({RowKind::Library, "ReadBooky Library", "Browse and download books", ""});

    std::string syncSub = READBOOKY_SYNC.statusSummary();
    rows_.push_back({RowKind::SyncNow, "Sync Now", syncSub,
                     ReadBookYClient::isWifiReady() ? "Online" : "Offline"});

    if (hasContinueBook_) {
      const bool unread = READBOOKY_PAGE.hasUnreadForJourney(continueBook_.journeyId);
      rows_.push_back({RowKind::PageHistory, "Page History",
                       unread ? "Page found an answer" : "Saved Q&A for " + continueBook_.title,
                       unread ? "NEW" : ""});
    }

    const auto sess = READBOOKY_AUTH.session();
    rows_.push_back({RowKind::Settings, "ReadBooky Settings", sess.email, ""});
  }

  rowItems_.resize(rows_.size());
  for (size_t i = 0; i < rows_.size(); ++i) {
    rowItems_[i] = {};
    rowItems_[i].label = rows_[i].label.c_str();
    rowItems_[i].subtitle = rows_[i].subtitle.empty() ? nullptr : rows_[i].subtitle.c_str();
    rowItems_[i].value = rows_[i].value.empty() ? nullptr : rows_[i].value.c_str();
    rowItems_[i].actionValue = static_cast<int16_t>(i);
  }
}

void ReadBookYHomeActivity::buildScreen(UiScreen& screen) {
  rebuildRows();
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  fui::ListProps props;
  props.items = rowItems_.data();
  props.count = static_cast<uint16_t>(rowItems_.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  syncListViewport(screen, props);
  screen.list(props);
}

void ReadBookYHomeActivity::render(RenderLock&& lock) {
  if (popup_.processRender(renderer, mappedInput)) return;
  UiListActivity::render(std::move(lock));
}

void ReadBookYHomeActivity::runSyncNow() {
  if (!ReadBookYClient::isWifiReady()) {
    startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput, /*allowAutoConnect=*/true),
                           [this](const ActivityResult& res) {
                             if (!res.isCancelled && std::holds_alternative<WifiResult>(res.data) &&
                                 std::get<WifiResult>(res.data).connected) {
                               runSyncNow();
                             } else {
                               requestUpdate();
                             }
                           });
    return;
  }

  if (auto* fcm = renderer.getFontCacheManager()) {
    fcm->releaseSdFontCaches();
  }

  {
    RenderLock lock;
    GUI.drawPopup(renderer, "Syncing ReadBooky...");
  }
  std::string err;
  NotificationSyncSummary notifSummary;
  const bool ok = READBOOKY_SYNC.syncAllNow(err, &notifSummary);
  if (ok) {
    const std::string msg = formatSyncCompleteBody(notifSummary, true, READBOOKY_OUTBOX.pendingCount());
    if (notifSummary.notificationsUnavailable) {
      const char* opts[] = {"Diagnostics", "OK"};
      popup_.showMessage("SYNC COMPLETE", msg.c_str(), opts, 2, 1, [this](const int idx) {
        if (idx == 0) {
          startActivityForResult(std::make_unique<ReadBookYDiagnosticsActivity>(
                                     renderer, mappedInput, ReadBookYDiagnosticsActivity::LaunchMode::Overview),
                                 [this](const ActivityResult&) { requestUpdate(); });
        }
      });
    } else if (notifSummary.newNotifications > 0 || notifSummary.totalUnread > 0) {
      const char* opts[] = {"View Activity", "OK"};
      popup_.showMessage("SYNC COMPLETE", msg.c_str(), opts, 2, 0, [this](const int idx) {
        if (idx == 0) {
          startActivityForResult(std::make_unique<ReadBookYNotificationsActivity>(renderer, mappedInput),
                                 [this](const ActivityResult&) { requestUpdate(); });
        }
      });
    } else {
      const char* opts[] = {"OK"};
      popup_.showMessage("SYNC COMPLETE", msg.c_str(), opts, 1, 0, [](int) {});
    }
  } else {
    ReadBookYError diagErr = READBOOKY_SYNC.lastDiagError();
    if (!diagErr.hasError()) {
      diagErr = makeError(ErrorCode::SyncFailed, NetStage::None, "/device/v1/sync", "", 0, 0, err);
    }
    const UserErrorPopup ui = formatUserErrorPopup(diagErr, "finish syncing", ReadBookYClient::isWifiReady());
    const char* opts[3] = {ui.primaryAction.c_str(), ui.secondaryAction.c_str(), "Close"};
    const bool showSignIn = ui.showSignIn;
    const bool showConnTest = ui.showConnectionTest;
    popup_.showMessage(ui.title.c_str(), ui.body.c_str(), opts, 3, 0, [this, showSignIn, showConnTest](const int idx) {
      if (idx == 0) {
        if (showSignIn) {
          startActivityForResult(std::make_unique<ReadBookYLoginActivity>(renderer, mappedInput),
                                 [this](const ActivityResult&) { requestUpdate(); });
        } else {
          runSyncNow();
        }
      } else if (idx == 1) {
        const auto mode = showConnTest ? ReadBookYDiagnosticsActivity::LaunchMode::AutoRunConnectionTest
                                       : ReadBookYDiagnosticsActivity::LaunchMode::Overview;
        startActivityForResult(std::make_unique<ReadBookYDiagnosticsActivity>(renderer, mappedInput, mode),
                               [this](const ActivityResult&) { requestUpdate(); });
      }
    });
  }
  requestUpdate();
}

void ReadBookYHomeActivity::activateIndex(const int index) {
  if (popup_.isActive() || index < 0 || index >= static_cast<int>(rows_.size())) return;
  app.clearTapFlash();

  switch (rows_[index].kind) {
    case RowKind::UpdateAvailable:
      if (hasPendingUpdate_) {
        startActivityForResult(std::make_unique<ReadBookYOtaActivity>(renderer, mappedInput, pendingUpdate_),
                               [this](const ActivityResult&) { requestUpdate(); });
      }
      break;
    case RowKind::SignIn:
      startActivityForResult(std::make_unique<ReadBookYLoginActivity>(renderer, mappedInput),
                             [this](const ActivityResult&) { requestUpdate(); });
      break;
    case RowKind::ContinueReading:
      if (hasContinueBook_ && !continueBook_.localPath.empty()) {
        activityManager.goToReader(continueBook_.localPath);
      }
      break;
    case RowKind::Activity:
      startActivityForResult(std::make_unique<ReadBookYNotificationsActivity>(renderer, mappedInput),
                             [this](const ActivityResult&) { requestUpdate(); });
      break;
    case RowKind::Library:
      startActivityForResult(std::make_unique<ReadBookYLibraryActivity>(renderer, mappedInput),
                             [this](const ActivityResult&) { requestUpdate(); });
      break;
    case RowKind::SyncNow:
      runSyncNow();
      break;
    case RowKind::PageHistory:
      if (hasContinueBook_) {
        ReadBookYSidecar sc;
        sc.journeyId = continueBook_.journeyId;
        sc.bookId = continueBook_.bookId;
        sc.editionId = continueBook_.editionId;
        sc.title = continueBook_.title;
        startActivityForResult(std::make_unique<ReadBookYPageHistoryActivity>(renderer, mappedInput, sc),
                               [this](const ActivityResult&) { requestUpdate(); });
      }
      break;
    case RowKind::Settings:
      startActivityForResult(std::make_unique<ReadBookYSettingsActivity>(renderer, mappedInput),
                             [this](const ActivityResult&) { requestUpdate(); });
      break;
  }
}

}  // namespace readbooky

#endif  // ENABLE_READBOOKY
