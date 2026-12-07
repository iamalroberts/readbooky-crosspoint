#pragma once

#include <string>

#include "activities/Activity.h"
#include "components/OptionPopup.h"
#include "readbooky/ReadBookYOta.h"

namespace readbooky {

// Interactive ReadBooky OTA Update Activity for XTEINK X4 Pro.
// Handles:
//  - Checking `https://readbooky.social/device/v1/firmware/latest?device=x4pro&channel=<channel>`
//  - Displaying version, channel, size, release notes, and explicit Install / Later prompt
//  - Warning before install when unsynced social mutations or offline Page questions exist
//  - Staged resumable download, SHA-256 + ECDSA P-256 + hardware/flavor verification, and flashing
//  - Never installs silently.
class ReadBookYOtaActivity final : public Activity {
 public:
  // Checks for updates immediately after ensuring Wi-Fi connectivity.
  ReadBookYOtaActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  // Opens directly on the `Update Available -> Install / Later` confirmation screen
  // for a cached release (e.g. tapped from ReadBooky Home banner).
  ReadBookYOtaActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const OtaReleaseManifest& preloaded);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&& lock) override;
  bool preventAutoSleep() override;

 private:
  enum class State : uint8_t {
    Checking = 0,
    UpToDate,
    UpdateAvailable,
    ConfirmUnsynced,
    Installing,
    Finished,
    Failed,
    ShuttingDown,
  };

  void startCheckFlow();
  void runUpdateCheck();
  void showUpdateAvailablePrompt();
  void handleInstallRequested();
  void ensureWifiAndInstall();
  void runSyncThenInstall();
  void executeInstall();

  bool hasPreloaded_ = false;
  OtaReleaseManifest manifest_;
  State state_ = State::Checking;
  OtaInstallStage installStage_ = OtaInstallStage::Preparing;
  uint64_t progressDone_ = 0;
  uint64_t progressTotal_ = 0;
  int lastRenderedPercent_ = -1;
  std::string stageMessage_;
  std::string errorMessage_;
  OptionPopup popup_;
};

}  // namespace readbooky
