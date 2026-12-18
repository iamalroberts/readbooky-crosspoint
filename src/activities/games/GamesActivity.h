#pragma once

#include <string>
#include <vector>

#include "activities/UiListActivity.h"

namespace games {

// Top-level offline Games hub accessible from the X4 Pro Home screen.
// Uses CrossPoint's native UiListActivity (FreeInkUI touch + physical buttons).
// Strictly offline: zero Wi-Fi, BLE, Firebase, or ReadBookY interaction.
class GamesActivity final : public UiListActivity {
 public:
  GamesActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;

 protected:
  int listCount() const override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  const char* headerTitle() const override;

 private:
  struct GameEntry {
    const char* id;
    const char* title;
    const char* subtitle;
  };

  void rebuildRows();

  std::vector<freeink::ui::ListItem> rowItems_;
  std::vector<std::string> rowBadges_;
};

}  // namespace games
