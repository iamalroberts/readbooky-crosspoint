#include "ReadBookYSoftwareActivity.h"

#ifdef ENABLE_READBOOKY

#include <GfxRenderer.h>

#include <cstdio>
#include <ctime>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "ReadBookYOtaActivity.h"
#include "components/UITheme.h"
#include "readbooky/ReadBookYConfig.h"
#include "readbooky/ReadBookYOta.h"

namespace fui = freeink::ui;

namespace readbooky {

namespace {
constexpr int ROW_CHECK_UPDATES = 0;
constexpr int ROW_CHANNEL = 1;
constexpr int ROW_AUTO_CHECK = 2;
constexpr int ROW_RBY_VERSION = 3;
constexpr int ROW_CP_BASE = 4;
constexpr int ROW_SLOT_HEALTH = 5;
constexpr int ROW_LAST_CHECK = 6;
constexpr int ROW_COUNT = 7;

std::string formatEpochShort(const int64_t epochSec) {
  if (epochSec <= 0) return "Never";
  const time_t t = static_cast<time_t>(epochSec);
  struct tm tmBuf {};
  if (!gmtime_r(&t, &tmBuf)) return "Recorded";
  char buf[32];
  snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d UTC", tmBuf.tm_year + 1900, tmBuf.tm_mon + 1, tmBuf.tm_mday,
           tmBuf.tm_hour, tmBuf.tm_min);
  return buf;
}
}  // namespace

ReadBookYSoftwareActivity::ReadBookYSoftwareActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("ReadBookYSoftware", renderer, mappedInput) {
  rowValues_.resize(ROW_COUNT);
  rowItems_.resize(ROW_COUNT);
}

void ReadBookYSoftwareActivity::onEnter() {
  UiListActivity::onEnter();
  READBOOKY_OTA.begin();
  rebuildRows();
}

int ReadBookYSoftwareActivity::listCount() const { return ROW_COUNT; }

const char* ReadBookYSoftwareActivity::headerTitle() const { return "Software"; }

bool ReadBookYSoftwareActivity::handleCustomInput() {
  return popup_.handleInput(mappedInput, [this] { requestUpdate(); });
}

void ReadBookYSoftwareActivity::rebuildRows() {
  OtaPersistedState st;
  READBOOKY_OTA.loadState(st);

  OtaReleaseManifest pending;
  const bool hasPending = READBOOKY_OTA.hasPendingPrompt(pending);

  rowValues_[ROW_CHECK_UPDATES] = hasPending ? ("Update v" + pending.version) : "Tap to check";
  rowValues_[ROW_CHANNEL] = (SETTINGS.readbookyOtaChannel == 1) ? "Beta" : "Stable";
  rowValues_[ROW_AUTO_CHECK] = SETTINGS.readbookyOtaAutoCheck ? "On (Wi-Fi only)" : "Off";
  rowValues_[ROW_RBY_VERSION] = READBOOKY_FIRMWARE_VERSION;
  rowValues_[ROW_CP_BASE] = CROSSPOINT_VERSION;
  rowValues_[ROW_SLOT_HEALTH] = READBOOKY_OTA.otaHealthSummary();
  rowValues_[ROW_LAST_CHECK] = formatEpochShort(st.lastCheckEpochSec);

  const char* labels[ROW_COUNT] = {
      "Check for Updates", "Update Channel", "Auto-Check Daily", "ReadBooky Firmware",
      "CrossPoint Base",   "System Slot",    "Last Checked",
  };

  for (int i = 0; i < ROW_COUNT; ++i) {
    rowItems_[i] = {};
    rowItems_[i].label = labels[i];
    rowItems_[i].value = rowValues_[i].c_str();
    rowItems_[i].actionValue = static_cast<int16_t>(i);
  }
}

void ReadBookYSoftwareActivity::buildScreen(UiScreen& screen) {
  rebuildRows();
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  fui::ListProps props;
  props.items = rowItems_.data();
  props.count = static_cast<uint16_t>(ROW_COUNT);
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  syncListViewport(screen, props);
  screen.list(props);
}

void ReadBookYSoftwareActivity::render(RenderLock&& lock) {
  if (popup_.processRender(renderer, mappedInput)) return;
  UiListActivity::render(std::move(lock));
}

void ReadBookYSoftwareActivity::activateIndex(const int index) {
  if (popup_.isActive()) return;
  app.clearTapFlash();

  if (index == ROW_CHECK_UPDATES) {
    startActivityForResult(std::make_unique<ReadBookYOtaActivity>(renderer, mappedInput),
                           [this](const ActivityResult&) { requestUpdate(); });
  } else if (index == ROW_CHANNEL) {
    if (SETTINGS.readbookyOtaChannel == 0) {
      const char* opts[] = {"Cancel", "Switch to Beta"};
      popup_.showMessage("Switch to Beta Channel?",
                         "Beta releases are for testing and require an authorized ReadBooky account. "
                         "Keep Stable for everyday reading.",
                         opts, 2, 0, [this](const int choice) {
                           if (choice == 1) {
                             SETTINGS.readbookyOtaChannel = 1;
                             SETTINGS.saveToFile();
                             READBOOKY_OTA.clearCachedUpdate();
                           }
                           requestUpdate();
                         });
      requestUpdate();
    } else {
      SETTINGS.readbookyOtaChannel = 0;
      SETTINGS.saveToFile();
      READBOOKY_OTA.clearCachedUpdate();
      requestUpdate();
    }
  } else if (index == ROW_AUTO_CHECK) {
    SETTINGS.readbookyOtaAutoCheck = SETTINGS.readbookyOtaAutoCheck ? 0 : 1;
    SETTINGS.saveToFile();
    requestUpdate();
  }
}

}  // namespace readbooky

#endif  // ENABLE_READBOOKY
