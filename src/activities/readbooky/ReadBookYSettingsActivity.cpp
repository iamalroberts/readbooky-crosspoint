#include "ReadBookYSettingsActivity.h"

#ifdef ENABLE_READBOOKY

#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <Logging.h>
#include <WiFi.h>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "ReadBookYDiagnosticsActivity.h"
#include "ReadBookYLoginActivity.h"
#include "ReadBookYSoftwareActivity.h"
#include "activities/network/WifiSelectionActivity.h"
#include "components/UITheme.h"
#include "readbooky/ReadBookYAuth.h"
#include "readbooky/ReadBookYClient.h"
#include "readbooky/ReadBookYConfig.h"
#include "readbooky/ReadBookYDiagnostics.h"
#include "readbooky/ReadBookYErrors.h"
#include "readbooky/ReadBookYOta.h"
#include "readbooky/ReadBookYOutbox.h"
#include "readbooky/ReadBookYPage.h"
#include "readbooky/ReadBookYSync.h"
#include "util/DictionaryRegistry.h"

namespace fui = freeink::ui;

namespace readbooky {

namespace {
constexpr int ROW_ACCOUNT = 0;
constexpr int ROW_DEVICE = 1;
constexpr int ROW_SOFTWARE = 2;
constexpr int ROW_SYNC_NOW = 3;
constexpr int ROW_DIAGNOSTICS = 4;
constexpr int ROW_OUTBOX = 5;
constexpr int ROW_REJECTED = 6;
constexpr int ROW_SYNC_SLEEP = 7;
constexpr int ROW_PROGRESS_DISPLAY = 8;
constexpr int ROW_DICTIONARY = 9;
constexpr int ROW_SIGN_OUT = 10;
constexpr int ROW_COUNT = 11;

std::string formatDictSizeMb(const uint64_t bytes) {
  char buf[24];
  const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
  snprintf(buf, sizeof(buf), "%.1f MB", mb);
  return buf;
}

// Normalizes dialog text to plain printable ASCII + '\n' so CrossPoint's
// built-in e-ink UI fonts never render missing-glyph replacement boxes.
std::string sanitizeUiAscii(const std::string& raw) {
  std::string out;
  out.reserve(raw.size());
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
    // Map common UTF-8 punctuation/separators to plain ASCII equivalents
    if (c == 0xC2 && i + 1 < raw.size()) {
      const unsigned char c1 = static_cast<unsigned char>(raw[i + 1]);
      if (c1 == 0xB7) {  // U+00B7 middle dot
        out.push_back('-');
      } else if (c1 == 0xA0) {  // U+00A0 NBSP
        out.push_back(' ');
      }
      i += 2;
      continue;
    }
    if (c == 0xE2 && i + 2 < raw.size()) {
      const unsigned char c1 = static_cast<unsigned char>(raw[i + 1]);
      const unsigned char c2 = static_cast<unsigned char>(raw[i + 2]);
      if (c1 == 0x80 && (c2 == 0x93 || c2 == 0x94 || c2 == 0xA2)) {  // en-dash, em-dash, bullet
        out.push_back('-');
      } else if (c1 == 0x80 && c2 == 0xA6) {  // ellipsis
        out += "...";
      } else if (c1 == 0x86 && c2 == 0x92) {  // right arrow
        out += "->";
      }
      i += 3;
      continue;
    }
    // Skip any other multi-byte UTF-8 sequence cleanly
    if ((c & 0xE0) == 0xC0) {
      i += 2;
    } else if ((c & 0xF0) == 0xE0) {
      i += 3;
    } else if ((c & 0xF8) == 0xF0) {
      i += 4;
    } else {
      ++i;
    }
  }
  return out;
}
}  // namespace

ReadBookYSettingsActivity::ReadBookYSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("ReadBookYSettings", renderer, mappedInput) {
  rowValues_.resize(ROW_COUNT);
  rowItems_.resize(ROW_COUNT);
}

void ReadBookYSettingsActivity::onEnter() {
  UiListActivity::onEnter();
  rebuildRows();
}

int ReadBookYSettingsActivity::listCount() const { return READBOOKY_AUTH.isSignedIn() ? ROW_COUNT : (ROW_COUNT - 1); }

const char* ReadBookYSettingsActivity::headerTitle() const { return "ReadBooky Settings"; }

bool ReadBookYSettingsActivity::handleCustomInput() {
  return popup_.handleInput(mappedInput, [this] { requestUpdate(); });
}

void ReadBookYSettingsActivity::rebuildRows() {
  const auto sess = READBOOKY_AUTH.session();
  OtaReleaseManifest pendingUpdate;
  const bool hasUpdate = READBOOKY_OTA.hasPendingPrompt(pendingUpdate);

  rowValues_[ROW_ACCOUNT] = sess.signedIn ? (sess.email.empty() ? sess.uid : sess.email) : "Tap to sign in";
  rowValues_[ROW_DEVICE] = sess.deviceId.empty() ? DEVICE_MODEL : (sess.deviceId + " (X4 Pro)");
  rowValues_[ROW_SOFTWARE] = hasUpdate ? ("Update v" + pendingUpdate.version) : ("v" + std::string(READBOOKY_FIRMWARE_VERSION));
  rowValues_[ROW_SYNC_NOW] = READBOOKY_SYNC.statusSummary();
  const ReadBookYError lastDiagErr = READBOOKY_DIAG.lastError();
  rowValues_[ROW_DIAGNOSTICS] = lastDiagErr.hasError() ? ("Last: " + lastDiagErr.codeStr) : "Connection & logs";
  rowValues_[ROW_OUTBOX] = std::to_string(READBOOKY_OUTBOX.pendingCount()) + " ops, " +
                           std::to_string(READBOOKY_PAGE.totalQueuedOfflineCount()) + " Page";
  rowValues_[ROW_REJECTED] = std::to_string(READBOOKY_OUTBOX.rejectedCount()) + " items";
  rowValues_[ROW_SYNC_SLEEP] = SETTINGS.readbookySyncOnSleep ? "On" : "Off";
  rowValues_[ROW_PROGRESS_DISPLAY] =
      SETTINGS.readbookyProgressDisplay == CrossPointSettings::READBOOKY_PROGRESS_PERCENT ? "Percent" : "Page Numbers";
  ReadBookYInstalledDictionary installedDict;
  if (READBOOKY_SYNC.loadInstalledDictionary(installedDict)) {
    const std::string label = sanitizeUiAscii(installedDict.shortName.empty() ? installedDict.folderName
                                                                              : installedDict.shortName);
    rowValues_[ROW_DICTIONARY] = label + " installed";
  } else if (SETTINGS.dictionaryName[0] != '\0') {
    std::string resolved;
    rowValues_[ROW_DICTIONARY] = DictionaryRegistry::resolveBasePath(SETTINGS.dictionaryName, resolved)
                                     ? std::string(SETTINGS.dictionaryName)
                                     : "Install StarDict";
  } else {
    rowValues_[ROW_DICTIONARY] = "Install StarDict";
  }
  rowValues_[ROW_SIGN_OUT] = "Remove device tokens";

  const char* labels[ROW_COUNT] = {
      "Account",        "Device ID",         "Software",          "Sync Now",         "Diagnostics",
      "Pending Queue",  "Failed Sync Items", "Sync Before Sleep", "Progress Display", "Offline Dictionary",
      "Sign Out",
  };
  for (int i = 0; i < ROW_COUNT; ++i) {
    rowItems_[i] = {};
    rowItems_[i].label = labels[i];
    rowItems_[i].value = rowValues_[i].c_str();
    rowItems_[i].actionValue = static_cast<int16_t>(i);
  }
}

void ReadBookYSettingsActivity::buildScreen(UiScreen& screen) {
  rebuildRows();
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  fui::ListProps props;
  props.items = rowItems_.data();
  props.count = static_cast<uint16_t>(listCount());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  syncListViewport(screen, props);
  screen.list(props);
}

void ReadBookYSettingsActivity::render(RenderLock&& lock) {
  if (popup_.processRender(renderer, mappedInput)) return;
  UiListActivity::render(std::move(lock));
}

void ReadBookYSettingsActivity::runManualSync() {
  if (!READBOOKY_AUTH.isSignedIn()) return;
  if (!ReadBookYClient::isWifiReady()) {
    startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput, /*allowAutoConnect=*/true),
                           [this](const ActivityResult& res) {
                             if (!res.isCancelled && std::holds_alternative<WifiResult>(res.data) &&
                                 std::get<WifiResult>(res.data).connected) {
                               runManualSync();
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
  const bool ok = READBOOKY_SYNC.syncAllNow(err);
  if (!ok) {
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
          runManualSync();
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

void ReadBookYSettingsActivity::showRejectedOps() {
  std::vector<ReadBookYOutboxOp> rejected;
  READBOOKY_OUTBOX.loadRejected(rejected);
  if (rejected.empty()) {
    const char* opts[] = {"OK"};
    popup_.showMessage("Failed Sync Items", "No rejected operations.", opts, 1, 0, [](int) {});
    requestUpdate();
    return;
  }

  std::string msg;
  const size_t showN = std::min<size_t>(rejected.size(), 4);
  for (size_t i = 0; i < showN; ++i) {
    msg += "- " + rejected[i].type + ": " + (rejected[i].lastError.empty() ? "rejected" : rejected[i].lastError) + "\n";
  }
  const char* opts[] = {"Keep", "Dismiss All"};
  popup_.showMessage("Failed Sync Items", msg.c_str(), opts, 2, 0, [this](const int idx) {
    if (idx == 1) {
      READBOOKY_OUTBOX.clearRejected();
    }
    requestUpdate();
  });
  requestUpdate();
}

void ReadBookYSettingsActivity::runDictionaryInstaller() {
  if (!READBOOKY_AUTH.isSignedIn()) {
    const char* opts[] = {"OK"};
    popup_.showMessage("Dictionary", "Sign in to ReadBooky or copy StarDict files into /dictionaries/ on SD.", opts, 1,
                       0, [](int) {});
    requestUpdate();
    return;
  }
  if (!ReadBookYClient::isWifiReady()) {
    startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput, /*allowAutoConnect=*/true),
                           [this](const ActivityResult& res) {
                             if (!res.isCancelled && std::holds_alternative<WifiResult>(res.data) &&
                                 std::get<WifiResult>(res.data).connected) {
                               runDictionaryInstaller();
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
    GUI.drawPopup(renderer, "Checking dictionaries...");
  }
  std::string err;
  fetchedDicts_.clear();
  const bool fetched = READBOOKY_SYNC.fetchDictionaries(fetchedDicts_, err);
  if (!fetched) {
    ReadBookYError diagErr = READBOOKY_SYNC.lastDiagError();
    if (!diagErr.hasError()) {
      diagErr = makeError(ErrorCode::Http5xx, NetStage::None, "/device/v1/dictionaries", "", 0, 0, err);
    }
    const UserErrorPopup ui = formatUserErrorPopup(diagErr, "check dictionaries", ReadBookYClient::isWifiReady());
    const char* opts[3] = {ui.primaryAction.c_str(), ui.secondaryAction.c_str(), "Close"};
    const bool showSignIn = ui.showSignIn;
    const bool showConnTest = ui.showConnectionTest;
    popup_.showMessage(ui.title.c_str(), ui.body.c_str(), opts, 3, 0, [this, showSignIn, showConnTest](const int idx) {
      if (idx == 0) {
        if (showSignIn) {
          startActivityForResult(std::make_unique<ReadBookYLoginActivity>(renderer, mappedInput),
                                 [this](const ActivityResult&) { requestUpdate(); });
        } else {
          runDictionaryInstaller();
        }
      } else if (idx == 1) {
        const auto mode = showConnTest ? ReadBookYDiagnosticsActivity::LaunchMode::AutoRunConnectionTest
                                       : ReadBookYDiagnosticsActivity::LaunchMode::Overview;
        startActivityForResult(std::make_unique<ReadBookYDiagnosticsActivity>(renderer, mappedInput, mode),
                               [this](const ActivityResult&) { requestUpdate(); });
      }
    });
    requestUpdate();
    return;
  }
  if (fetchedDicts_.empty()) {
    const char* opts[] = {"OK"};
    const std::string msg = err.empty() ? "No server dictionary pack published. Place StarDict files in /dictionaries/."
                                        : err;
    popup_.showMessage("Offline Dictionary", msg.c_str(), opts, 1, 0, [](int) {});
    requestUpdate();
    return;
  }

  const auto& pack = fetchedDicts_[0];
  const std::string sizeStr = formatDictSizeMb(pack.totalBytes);
  ReadBookYInstalledDictionary installed;
  const bool hasInstalled = READBOOKY_SYNC.loadInstalledDictionary(installed);
  const bool alreadyCurrent = hasInstalled && installed.id == pack.id && installed.version == pack.version;
  const bool isUpdate = hasInstalled && installed.id == pack.id && installed.version != pack.version;

  auto startDownloadAndInstall = [this]() {
    if (fetchedDicts_.empty()) return;
    const auto packCopy = fetchedDicts_[0];
    Rect popupRect;
    {
      RenderLock lock;
      popupRect = GUI.drawPopup(renderer, "Downloading dictionary...");
      GUI.fillPopupProgress(renderer, popupRect, 0);
    }
    std::string dlErr;
    const bool ok = READBOOKY_SYNC.installDictionaryPack(
        packCopy, dlErr, [this, popupRect](uint64_t done, uint64_t total) {
          if (total > 0) {
            RenderLock lock;
            GUI.fillPopupProgress(renderer, popupRect, static_cast<int>((done * 100ULL) / total));
          }
        });
    if (ok) {
      const char* okOpts[] = {"OK"};
      const std::string shortLabel = sanitizeUiAscii(packCopy.shortName.empty() ? packCopy.name : packCopy.shortName);
      const std::string doneMsg = shortLabel + " " + sanitizeUiAscii(packCopy.version) +
                                  " verified and enabled.\nSelect a word while reading and choose Look Up to use offline.";
      popup_.showMessage("Dictionary Ready", doneMsg.c_str(), okOpts, 1, 0, [](int) {});
    } else {
      ReadBookYError diagErr = READBOOKY_SYNC.lastDiagError();
      if (!diagErr.hasError()) {
        diagErr =
            makeError(ErrorCode::DownloadFailed, NetStage::DownloadStream, "/device/v1/dictionaries", "", 0, 0, dlErr);
      }
      const UserErrorPopup ui = formatUserErrorPopup(diagErr, "install dictionary", ReadBookYClient::isWifiReady());
      const char* errOpts[3] = {ui.primaryAction.c_str(), ui.secondaryAction.c_str(), "Close"};
      const bool showSignIn = ui.showSignIn;
      const bool showConnTest = ui.showConnectionTest;
      popup_.showMessage(ui.title.c_str(), ui.body.c_str(), errOpts, 3, 0,
                         [this, showSignIn, showConnTest](const int idx) {
                           if (idx == 0) {
                             if (showSignIn) {
                               startActivityForResult(std::make_unique<ReadBookYLoginActivity>(renderer, mappedInput),
                                                      [this](const ActivityResult&) { requestUpdate(); });
                             } else {
                               runDictionaryInstaller();
                             }
                           } else if (idx == 1) {
                             const auto mode = showConnTest
                                                   ? ReadBookYDiagnosticsActivity::LaunchMode::AutoRunConnectionTest
                                                   : ReadBookYDiagnosticsActivity::LaunchMode::Overview;
                             startActivityForResult(
                                 std::make_unique<ReadBookYDiagnosticsActivity>(renderer, mappedInput, mode),
                                 [this](const ActivityResult&) { requestUpdate(); });
                           }
                         });
    }
    requestUpdate();
  };

  const std::string displayName = sanitizeUiAscii(pack.name);
  const std::string displayVersion = sanitizeUiAscii(pack.version);
  const std::string displayLicense = sanitizeUiAscii(pack.license);

  if (alreadyCurrent) {
    std::string msg = displayName + "\n\nVersion: " + displayVersion + " (installed)\nDownload: ~" + sizeStr +
                      "\nLicense: " + displayLicense;
    const char* opts[] = {"OK", "Reinstall"};
    popup_.showMessage("Dictionary Up to Date", msg.c_str(), opts, 2, 0,
                       [startDownloadAndInstall](const int idx) {
                         if (idx == 1) startDownloadAndInstall();
                       });
  } else if (isUpdate) {
    std::string msg = displayName + "\n\nInstalled: " + sanitizeUiAscii(installed.version) + "\nNew Version: " +
                      displayVersion + "\nDownload: ~" + sizeStr + "\nLicense: " + displayLicense;
    const char* opts[] = {"Update", "Cancel"};
    popup_.showMessage("Update Dictionary?", msg.c_str(), opts, 2, 0,
                       [startDownloadAndInstall](const int idx) {
                         if (idx == 0) startDownloadAndInstall();
                       });
  } else {
    std::string msg = displayName + "\n\nVersion: " + displayVersion + "\nDownload: ~" + sizeStr +
                      "\nLicense: " + displayLicense;
    const char* opts[] = {"Install", "Cancel"};
    popup_.showMessage("Install Dictionary?", msg.c_str(), opts, 2, 0,
                       [startDownloadAndInstall](const int idx) {
                         if (idx == 0) startDownloadAndInstall();
                       });
  }
  requestUpdate();
}

void ReadBookYSettingsActivity::activateIndex(const int index) {
  if (popup_.isActive()) return;
  app.clearTapFlash();

  if (index == ROW_ACCOUNT) {
    startActivityForResult(std::make_unique<ReadBookYLoginActivity>(renderer, mappedInput),
                           [this](const ActivityResult&) { requestUpdate(); });
  } else if (index == ROW_SOFTWARE) {
    startActivityForResult(std::make_unique<ReadBookYSoftwareActivity>(renderer, mappedInput),
                           [this](const ActivityResult&) { requestUpdate(); });
  } else if (index == ROW_SYNC_NOW) {
    runManualSync();
  } else if (index == ROW_DIAGNOSTICS) {
    startActivityForResult(std::make_unique<ReadBookYDiagnosticsActivity>(renderer, mappedInput),
                           [this](const ActivityResult&) { requestUpdate(); });
  } else if (index == ROW_REJECTED) {
    showRejectedOps();
  } else if (index == ROW_SYNC_SLEEP) {
    SETTINGS.readbookySyncOnSleep = SETTINGS.readbookySyncOnSleep ? 0 : 1;
    SETTINGS.saveToFile();
    requestUpdate();
  } else if (index == ROW_PROGRESS_DISPLAY) {
    SETTINGS.readbookyProgressDisplay =
        SETTINGS.readbookyProgressDisplay == CrossPointSettings::READBOOKY_PROGRESS_PERCENT
            ? CrossPointSettings::READBOOKY_PROGRESS_PAGES
            : CrossPointSettings::READBOOKY_PROGRESS_PERCENT;
    SETTINGS.saveToFile();
    requestUpdate();
  } else if (index == ROW_DICTIONARY) {
    runDictionaryInstaller();
  } else if (index == ROW_SIGN_OUT && READBOOKY_AUTH.isSignedIn()) {
    const char* opts[] = {"Cancel", "Sign Out"};
    popup_.showMessage("Sign Out?", "Removes stored ReadBooky tokens and cached social data. Local EPUBs stay on SD.",
                       opts, 2, 0, [this](const int choice) {
                         if (choice == 1) {
                           READBOOKY_AUTH.signOut(/*clearCaches=*/true);
                           nav.reset(0);
                         }
                         requestUpdate();
                       });
    requestUpdate();
  }
}

}  // namespace readbooky

#endif  // ENABLE_READBOOKY
