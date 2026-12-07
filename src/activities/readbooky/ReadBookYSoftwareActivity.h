#pragma once

#include <string>
#include <vector>

#include "activities/UiListActivity.h"
#include "components/OptionPopup.h"

namespace readbooky {

// ReadBooky Settings -> Software
// Exposes Check for Updates, Update Channel (Stable / Beta), Auto-Check Daily,
// independent ReadBooky firmware version, CrossPoint upstream base version,
// OTA partition/verification status, and last check timestamp.
class ReadBookYSoftwareActivity final : public UiListActivity {
 public:
  ReadBookYSoftwareActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void render(RenderLock&& lock) override;

 protected:
  int listCount() const override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  bool handleCustomInput() override;
  const char* headerTitle() const override;

 private:
  void rebuildRows();

  std::vector<std::string> rowValues_;
  std::vector<freeink::ui::ListItem> rowItems_;
  OptionPopup popup_;
};

}  // namespace readbooky
