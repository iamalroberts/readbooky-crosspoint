#pragma once

#include <string>
#include <vector>

#include "activities/UiTabListActivity.h"
#include "components/OptionPopup.h"
#include "readbooky/ReadBookYModels.h"
#include "readbooky/ReadBookYNotebook.h"

namespace readbooky {

// Consolidated offline-capable Notebook for the currently open ReadBooky book.
// Uses CrossPoint's native FreeInkUI UiTabListActivity for monochrome e-ink
// pagination, touch + physical button support, and bounded row rendering.
class ReadBookYNotebookActivity final : public UiTabListActivity {
 public:
  ReadBookYNotebookActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, ReadBookYSidecar sidecar);

  void onEnter() override;
  void render(RenderLock&& lock) override;

 protected:
  int listCount() const override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  bool handleCustomInput() override;
  bool handleButtons() override;
  const char* headerTitle() const override;
  void drawChrome() override;
  void drawFooter() override;

  int tabCount() const override;
  int activeTab() const override;
  const char* tabLabel(int index) const override;
  void onTabAction(int index) override;
  void stepTab(int direction) override;

 private:
  static constexpr freeink::ui::ActionId ACTION_PAGE_PREV = ACTION_TAB_USER;
  static constexpr freeink::ui::ActionId ACTION_PAGE_NEXT = ACTION_TAB_USER + 1;

  static void provideRowTrampoline(void* ctx, uint16_t index, freeink::ui::ListItem& item);
  static void pageActionTrampoline(const freeink::ui::ActionEvent& event, void* user);

  void provideRow(uint16_t index, freeink::ui::ListItem& item);
  void reloadNotebook(bool resetNav);
  void applyFilter(bool resetNav);
  void openEntryActions(int filteredRowIndex);
  void drawEmptyState(UiScreen& screen) const;
  void drawPaginationBar(UiScreen& screen, const freeink::ui::Rect& band, const NotebookPageInfo& pageInfo);

  ReadBookYSidecar sidecar_;
  std::string bookTitleAscii_;
  NotebookFilter filter_ = NotebookFilter::Everyone;

  // Single bounded list of Notebook summaries; filter tabs project indices into
  // this list rather than duplicating the data four times.
  std::vector<NotebookEntry> entries_;
  std::vector<size_t> filteredIndices_;

  // Kept as a member to keep buildScreen() stack frame small (ListProps embeds StyleSet).
  freeink::ui::ListProps listProps_{};

  // Scratch strings backing pull-based FreeInkUI ListProps::rowProvider calls.
  std::string scratchLabel_;
  std::string scratchSubtitle_;
  std::string scratchValue_;

  OptionPopup popup_;
};

}  // namespace readbooky
