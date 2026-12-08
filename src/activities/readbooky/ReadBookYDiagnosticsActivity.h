#pragma once

#include <string>
#include <vector>

#include "activities/UiListActivity.h"
#include "components/OptionPopup.h"
#include "readbooky/ReadBookYDiagnostics.h"

namespace readbooky {

// Photograph-friendly ReadBooky Diagnostics screen for remote support.
// Displays device, Wi-Fi, clock/timezone, last server contact, last sync, pending queue,
// and last error/request ID on one clean e-ink screen with Connection Test, Sync Test,
// and Recent Errors actions.
class ReadBookYDiagnosticsActivity final : public UiListActivity {
 public:
  enum class LaunchMode : uint8_t {
    Overview = 0,
    AutoRunConnectionTest = 1,
    AutoRunSyncTest = 2,
  };

  ReadBookYDiagnosticsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                               LaunchMode mode = LaunchMode::Overview);

  void onEnter() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 protected:
  int listCount() const override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  bool handleCustomInput() override;
  const char* headerTitle() const override;
  void drawChrome() override;

 private:
  void refreshSnapshot();
  void runConnectionTest(bool allowWifiPrompt = true);
  void runSyncTest(bool allowWifiPrompt = true);
  void paintConnectionTestProgress(const ConnectionTestReport& report);
  void showReportDocument(const std::string& title, const std::string& body);

  LaunchMode launchMode_ = LaunchMode::Overview;
  bool pendingAutoRun_ = false;
  size_t recentErrorCount_ = 0;

  std::vector<std::string> summaryLines_;
  freeink::ui::ListItem actionItems_[4]{};
  std::string recentErrorsBadge_;
  freeink::ui::ListProps listProps_{};
  OptionPopup popup_;
};

}  // namespace readbooky
