#pragma once

#include <string>
#include <vector>

#include "activities/UiListActivity.h"
#include "readbooky/ReadBookYLog.h"

namespace readbooky {

// Lightweight viewer displaying the most recent 20 ReadBookY errors directly
// from the rotating persistent diagnostic log (`/.readbooky/logs/`).
class ReadBookYRecentErrorsActivity final : public UiListActivity {
 public:
  ReadBookYRecentErrorsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;

 protected:
  int listCount() const override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  const char* headerTitle() const override;

 private:
  static void provideRowTrampoline(void* ctx, uint16_t index, freeink::ui::ListItem& item);
  void provideRow(uint16_t index, freeink::ui::ListItem& item);
  void reloadErrors();
  void openErrorDetail(size_t index);

  std::vector<DiagnosticLogRecord> records_;
  freeink::ui::ListProps listProps_{};
  std::string scratchLabel_;
  std::string scratchSubtitle_;
  std::string scratchValue_;
};

}  // namespace readbooky
