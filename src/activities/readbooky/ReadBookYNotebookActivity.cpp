#include "ReadBookYNotebookActivity.h"

#ifdef ENABLE_READBOOKY

#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>
#include <utility>

#include "MappedInputManager.h"
#include "ReadBookYDiscussionActivity.h"
#include "ReadBookYPageActivity.h"
#include "components/UITheme.h"
#include "readbooky/ReadBookYAuth.h"
#include "readbooky/ReadBookYPage.h"
#include "readbooky/ReadBookYStorage.h"

namespace fui = freeink::ui;

namespace readbooky {

ReadBookYNotebookActivity::ReadBookYNotebookActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                     ReadBookYSidecar sidecar)
    : UiTabListActivity("ReadBookYNotebook", renderer, mappedInput), sidecar_(std::move(sidecar)) {
  bookTitleAscii_ = ReadBookYNotebook::sanitizeAscii(sidecar_.title, 44);
}

void ReadBookYNotebookActivity::onEnter() {
  UiTabListActivity::onEnter();
  app.on(ACTION_PAGE_PREV, &ReadBookYNotebookActivity::pageActionTrampoline, this);
  app.on(ACTION_PAGE_NEXT, &ReadBookYNotebookActivity::pageActionTrampoline, this);
  reloadNotebook(/*resetNav=*/true);
}

int ReadBookYNotebookActivity::listCount() const { return static_cast<int>(filteredIndices_.size()); }

const char* ReadBookYNotebookActivity::headerTitle() const { return "Notebook"; }

int ReadBookYNotebookActivity::tabCount() const { return static_cast<int>(NotebookFilter::Count); }

int ReadBookYNotebookActivity::activeTab() const { return static_cast<int>(filter_); }

const char* ReadBookYNotebookActivity::tabLabel(const int index) const {
  return ReadBookYNotebook::filterLabel(static_cast<NotebookFilter>(index));
}

void ReadBookYNotebookActivity::reloadNotebook(const bool resetNav) {
  {
    // Load the local book cache transiently so full comment bodies are freed
    // immediately after building the bounded Notebook summary vector.
    ReadBookYBookCache cache;
    ReadBookYStorage::loadBookCache(sidecar_.journeyId, cache);
    const ReadBookYSession sess = READBOOKY_AUTH.session();
    ReadBookYNotebook::buildEntries(cache, sess.uid, sess.displayName, entries_);
  }
  applyFilter(resetNav);
}

void ReadBookYNotebookActivity::applyFilter(const bool resetNav) {
  ReadBookYNotebook::filterEntryIndices(entries_, filter_, filteredIndices_);
  const int count = static_cast<int>(filteredIndices_.size());

  if (resetNav) {
    for (auto& n : tabNavs) {
      n.reset(0);
    }
    if (!tabNavs.empty()) {
      activeNav().selected = count > 0 ? 1 : 0;
      activeNav().followOnBuild = true;
    }
    return;
  }

  auto& n = activeNav();
  n.drawnRows = 0;
  n.drawnCount = 0;
  if (count == 0) {
    n.selected = 0;
    n.top = 0;
  } else {
    const int cur = n.selected.load();
    if (cur > count) {
      n.selected = count;
    } else if (cur < 0) {
      n.selected = 0;
    }
    if (n.top >= count) {
      n.top = std::max(0, count - 1);
    }
  }
  n.followOnBuild = true;
}

void ReadBookYNotebookActivity::onTabAction(const int index) {
  if (popup_.isActive()) return;
  if (index < 0 || index >= static_cast<int>(NotebookFilter::Count)) return;
  const auto nextFilter = static_cast<NotebookFilter>(index);
  if (filter_ != nextFilter) {
    filter_ = nextFilter;
    applyFilter(/*resetNav=*/false);
    auto& n = activeNav();
    n.selected = 0;
    n.followOnBuild = true;
    requestUpdate();
  }
  app.clearTapFlash();
}

void ReadBookYNotebookActivity::stepTab(const int direction) {
  if (popup_.isActive()) return;
  const bool onTabBar = ringPos() == 0;
  constexpr int count = static_cast<int>(NotebookFilter::Count);
  filter_ = static_cast<NotebookFilter>((static_cast<int>(filter_) + direction + count) % count);
  applyFilter(/*resetNav=*/false);
  auto& n = activeNav();
  if (onTabBar || filteredIndices_.empty()) {
    n.selected = 0;
  } else if (n.selected.load() <= 0) {
    n.selected = 1;
  }
  n.followOnBuild = true;
  requestUpdate();
}

void ReadBookYNotebookActivity::pageActionTrampoline(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<ReadBookYNotebookActivity*>(user);
  if (!self || self->popup_.isActive() || self->listCount() <= 0) return;
  self->app.clearTapFlash();
  auto& n = self->activeNav();
  const int step = std::max(1, n.inputPageRows());
  const int delta = (event.action == ACTION_PAGE_NEXT) ? step : -step;
  n.requestScroll(delta);
  self->requestUpdate();
}

void ReadBookYNotebookActivity::provideRowTrampoline(void* ctx, const uint16_t index, fui::ListItem& item) {
  static_cast<ReadBookYNotebookActivity*>(ctx)->provideRow(index, item);
}

void ReadBookYNotebookActivity::provideRow(const uint16_t index, fui::ListItem& item) {
  if (index >= filteredIndices_.size()) return;
  const NotebookEntry& entry = entries_[filteredIndices_[index]];

  scratchLabel_ = ReadBookYNotebook::formatRowLabel(entry);
  scratchSubtitle_ = ReadBookYNotebook::formatRowSubtitle(entry, filter_);
  scratchValue_ = ReadBookYNotebook::formatRowValue(entry);

  item = {};
  item.label = scratchLabel_.c_str();
  item.subtitle = scratchSubtitle_.empty() ? nullptr : scratchSubtitle_.c_str();
  item.value = scratchValue_.empty() ? nullptr : scratchValue_.c_str();
  item.actionValue = static_cast<int16_t>(index);

  // Place unresolved annotations in a clearly labeled end grouping without
  // inventing a fake reading position.
  if (entry.isUnresolved && (index == 0 || !entries_[filteredIndices_[index - 1]].isUnresolved)) {
    item.sectionHeading = "Unpositioned";
  }
}

void ReadBookYNotebookActivity::activateIndex(const int index) {
  if (popup_.isActive() || index < 0 || index >= listCount()) return;
  app.clearTapFlash();
  openEntryActions(index);
}

void ReadBookYNotebookActivity::openEntryActions(const int filteredRowIndex) {
  if (filteredRowIndex < 0 || filteredRowIndex >= static_cast<int>(filteredIndices_.size())) return;
  const NotebookEntry entry = entries_[filteredIndices_[static_cast<size_t>(filteredRowIndex)]];

  NotebookJumpTarget jumpTarget;
  const bool canJump = ReadBookYNotebook::buildJumpTarget(entry, jumpTarget);
  const bool canDiscuss = !entry.anchorId.empty() || !entry.primaryHighlightId.empty();

  const char* optionLabels[3] = {};
  int actionCodes[3] = {};
  int optionCount = 0;

  if (canJump) {
    optionLabels[optionCount] = "Go to Passage";
    actionCodes[optionCount] = 0;
    ++optionCount;
  }
  if (canDiscuss) {
    optionLabels[optionCount] = "View Discussion";
    actionCodes[optionCount] = 1;
    ++optionCount;
  }
  optionLabels[optionCount] = "Ask Page";
  actionCodes[optionCount] = 2;
  ++optionCount;

  const std::string headline = ReadBookYNotebook::formatRowLabel(entry);
  std::vector<int> codes(actionCodes, actionCodes + optionCount);

  popup_.show(
      "Notebook", headline.c_str(), optionLabels, optionCount, 0,
      [this, codes, entry, jumpTarget, canJump](const int choice) {
        if (choice < 0 || choice >= static_cast<int>(codes.size())) {
          requestUpdate();
          return;
        }
        const int action = codes[static_cast<size_t>(choice)];
        if (action == 0 && canJump) {
          ProgressChangeResult result;
          result.spineIndex = jumpTarget.spineIndex;
          result.page = 0;
          result.hasVisibleTextOffset = jumpTarget.hasVisibleTextOffset;
          result.visibleTextOffset = jumpTarget.visibleTextOffset;
          setResult(std::move(result));
          finish();
          return;
        }
        if (action == 1) {
          startActivityForResult(std::make_unique<ReadBookYDiscussionActivity>(
                                     renderer, mappedInput, sidecar_, entry.primaryHighlightId, entry.anchorId),
                                 [this](const ActivityResult&) {
                                   reloadNotebook(/*resetNav=*/false);
                                   requestUpdate();
                                 });
          return;
        }
        if (action == 2) {
          const ReadBookYAnchorRef selRef = ReadBookYNotebook::buildAnchorRef(entry);
          startActivityForResult(std::make_unique<ReadBookYPageActivity>(
                                     renderer, mappedInput, sidecar_, entry.passageTextForPage, selRef),
                                 [this](const ActivityResult&) {
                                   READBOOKY_PAGE.refreshUnreadFlagForJourney(sidecar_.journeyId);
                                   requestUpdate();
                                 });
          return;
        }
      });
  requestUpdate();
}

bool ReadBookYNotebookActivity::handleCustomInput() {
  return popup_.handleInput(mappedInput, [this] { requestUpdate(); });
}

bool ReadBookYNotebookActivity::handleButtons() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return true;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (ringPos() == 0) {
      stepTab(1);
    } else {
      const int row = ringPos() - 1;
      if (row >= 0 && row < listCount()) {
        activateIndex(row);
      }
    }
    return true;
  }
  return false;
}

void ReadBookYNotebookActivity::drawEmptyState(UiScreen& screen) const {
  const bool hasAny = !entries_.empty();
  const char* title = ReadBookYNotebook::emptyStateTitle(filter_, hasAny);
  const char* hint = ReadBookYNotebook::emptyStateHint(filter_, hasAny);

  const fui::Rect area = screen.contentRect();
  const int16_t sidePad = static_cast<int16_t>(screen.theme().headerSidePadding + 8);
  const int16_t textWidth = static_cast<int16_t>(std::max<int>(40, area.width - sidePad * 2));

  fui::TextStyle titleStyle = screen.theme().bodyText;
  titleStyle.align = fui::TextAlign::Center;
  titleStyle.maxLines = 2;

  fui::TextStyle hintStyle = screen.theme().smallText;
  hintStyle.align = fui::TextAlign::Center;
  hintStyle.maxLines = 3;

  const int16_t titleH = static_cast<int16_t>(screen.target().lineHeight(titleStyle.font) * 2);
  const int16_t hintH = static_cast<int16_t>(screen.target().lineHeight(hintStyle.font) * 3);
  const int16_t gap = 8;
  const int16_t totalH = static_cast<int16_t>(titleH + gap + hintH);
  const int16_t startY = static_cast<int16_t>(area.y + std::max<int>(0, (area.height - totalH) / 2));

  screen.target().text(fui::Rect{static_cast<int16_t>(area.x + sidePad), startY, textWidth, titleH}, title, titleStyle);
  screen.target().text(fui::Rect{static_cast<int16_t>(area.x + sidePad), static_cast<int16_t>(startY + titleH + gap),
                                 textWidth, hintH},
                       hint, hintStyle);
}

void ReadBookYNotebookActivity::drawPaginationBar(UiScreen& screen, const fui::Rect& band,
                                                  const NotebookPageInfo& pageInfo) {
  if (pageInfo.totalPages <= 0 || band.empty()) return;

  const int16_t pad = screen.theme().headerSidePadding;
  screen.target().fill(fui::Rect{static_cast<int16_t>(band.x + pad), band.y,
                                 static_cast<int16_t>(std::max<int>(0, band.width - pad * 2)), 1},
                       fui::Paint::dither(fui::Color::LightGray));

  const fui::Rect inner = band.inset(fui::Insets{2, pad, 0, pad});
  const std::string pageText = std::to_string(pageInfo.currentPage) + " / " + std::to_string(pageInfo.totalPages);

  fui::TextStyle centerStyle = screen.theme().smallText;
  centerStyle.align = fui::TextAlign::Center;
  screen.target().text(inner, pageText.c_str(), centerStyle);

  if (pageInfo.totalPages > 1) {
    const int16_t btnW = static_cast<int16_t>(std::min<int>(120, inner.width / 3));
    if (pageInfo.currentPage > 1) {
      fui::TextStyle leftStyle = screen.theme().smallText;
      leftStyle.align = fui::TextAlign::Left;
      const fui::Rect prevRect{inner.x, inner.y, btnW, inner.height};
      screen.target().text(prevRect, "< Prev", leftStyle);
      screen.frame().hit(prevRect, ACTION_PAGE_PREV, 0, fui::InputTouch);
    }
    if (pageInfo.currentPage < pageInfo.totalPages) {
      fui::TextStyle rightStyle = screen.theme().smallText;
      rightStyle.align = fui::TextAlign::Right;
      const fui::Rect nextRect{static_cast<int16_t>(inner.right() - btnW), inner.y, btnW, inner.height};
      screen.target().text(nextRect, "Next >", rightStyle);
      screen.frame().hit(nextRect, ACTION_PAGE_NEXT, 0, fui::InputTouch);
    }
  }
}

void ReadBookYNotebookActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  screen.setContentMarginFromScreen(fui::Insets{
      static_cast<int16_t>(safe.y + metrics.topPadding + metrics.headerHeight),
      static_cast<int16_t>(renderer.getScreenWidth() - (safe.x + safe.width)),
      static_cast<int16_t>(renderer.getScreenHeight() - (safe.y + safe.height)), static_cast<int16_t>(safe.x)});

  // Compact sub-header band with book title on left and filtered count on right.
  const int16_t subLineH = screen.target().lineHeight(screen.theme().smallText.font);
  const fui::Rect subBand = screen.takeTop(static_cast<int16_t>(subLineH + 8));
  const int16_t pad = screen.theme().headerSidePadding;
  const fui::Rect subInner = subBand.inset(fui::Insets{2, pad, 2, pad});
  const int count = listCount();

  if (count > 0) {
    const std::string countStr = std::to_string(count) + (count == 1 ? " note" : " notes");
    fui::TextStyle rightStyle = screen.theme().smallText;
    rightStyle.align = fui::TextAlign::Right;
    const int16_t countW = screen.target().measureText(rightStyle.font, countStr.c_str(), rightStyle).width + 8;
    const int16_t titleW = static_cast<int16_t>(std::max<int>(0, subInner.width - countW));
    if (!bookTitleAscii_.empty() && titleW > 0) {
      screen.target().text(fui::Rect{subInner.x, subInner.y, titleW, subInner.height}, bookTitleAscii_.c_str(),
                           screen.theme().smallText);
    }
    screen.target().text(fui::Rect{static_cast<int16_t>(subInner.right() - countW), subInner.y, countW, subInner.height},
                         countStr.c_str(), rightStyle);
  } else if (!bookTitleAscii_.empty()) {
    screen.target().text(subInner, bookTitleAscii_.c_str(), screen.theme().smallText);
  }

  buildTabBar(screen);

  if (count == 0) {
    drawEmptyState(screen);
    return;
  }

  // Reserve bottom pagination band before laying out the list, then draw it
  // immediately after screen.list() so activeNav().top / drawnRows reflect
  // the exact current frame.
  const int16_t pageBarH =
      static_cast<int16_t>(std::max<int>(mappedInput.hasTouch() ? 40 : 28, subLineH + 12));
  const fui::Rect pageBand = screen.takeBottom(pageBarH);

  listProps_ = {};
  listProps_.rowProvider = &ReadBookYNotebookActivity::provideRowTrampoline;
  listProps_.rowProviderCtx = this;
  listProps_.count = static_cast<uint16_t>(count);
  listProps_.action = ACTION_ROW;
  listProps_.inputMask = fui::InputTouch;
  listProps_.valueInset = 8;
  listProps_.balanceWrappedLabelWithValue = false;
  listProps_.labelText = screen.theme().smallText;
  listProps_.labelText.maxLines = 2;
  listProps_.subtitleText = screen.theme().smallText;
  listProps_.subtitleText.maxLines = 2;
  listProps_.rowPaddingY = 6;
  listProps_.separatorPaint = fui::Paint::dither(fui::Color::LightGray);

  syncTabListViewport(screen, listProps_);
  screen.list(listProps_);

  const auto& n = activeNav();
  const NotebookPageInfo pageInfo = ReadBookYNotebook::computePageInfo(n.top, n.pageRowsFor(count), count);
  drawPaginationBar(screen, pageBand, pageInfo);
}

void ReadBookYNotebookActivity::drawChrome() {
  GUI.drawHeader(renderer, UITheme::getInstance().getHeaderRect(renderer, true, false), headerTitle());
}

void ReadBookYNotebookActivity::drawFooter() {
  const char* confirmLabel = (ringPos() == 0) ? "Filter" : (listCount() > 0 ? "Open" : "");
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), confirmLabel, tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void ReadBookYNotebookActivity::render(RenderLock&& lock) {
  if (popup_.processRender(renderer, mappedInput)) return;
  UiTabListActivity::render(std::move(lock));
}

}  // namespace readbooky

#endif  // ENABLE_READBOOKY
