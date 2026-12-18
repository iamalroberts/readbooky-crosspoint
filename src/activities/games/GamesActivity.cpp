#include "GamesActivity.h"

#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <Memory.h>

#include "CheckersActivity.h"
#include "ChessActivity.h"
#include "ConnectFourActivity.h"
#include "Game2048Activity.h"
#include "MinesweeperActivity.h"
#include "OthelloActivity.h"
#include "PicrossActivity.h"
#include "SolitaireActivity.h"
#include "SudokuActivity.h"
#include "WordleActivity.h"
#include "components/UITheme.h"
#include "games/GameStorage.h"

namespace fui = freeink::ui;

namespace games {

namespace {

constexpr struct {
  const char* id;
  const char* title;
  const char* subtitle;
} kGamesCatalog[] = {
    {"2048", "2048", "Slide and merge numbered tiles"},
    {"minesweeper", "Minesweeper", "Clear the minefield with logic"},
    {"sudoku", "Sudoku", "9x9 number puzzles (4 levels)"},
    {"wordle", "Wordle", "Guess the 5-letter word in 6 tries"},
    {"picross", "Picross", "Nonogram picture logic puzzles"},
    {"connectfour", "Connect Four", "Four in a row (2P or vs CPU)"},
    {"othello", "Othello", "Reversi strategy (2P or vs CPU)"},
    {"checkers", "Checkers", "English draughts (2P or vs CPU)"},
    {"solitaire", "Solitaire", "Klondike card patience"},
    {"chess", "Chess", "Classic chess (2P or vs CPU)"},
};

constexpr size_t kGamesCount = sizeof(kGamesCatalog) / sizeof(kGamesCatalog[0]);

}  // namespace

GamesActivity::GamesActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("Games", renderer, mappedInput) {}

void GamesActivity::onEnter() {
  UiListActivity::onEnter();
  if (auto* fcm = renderer.getFontCacheManager()) {
    fcm->releaseSdFontCaches();
  }
  rebuildRows();
}

int GamesActivity::listCount() const { return static_cast<int>(kGamesCount); }

const char* GamesActivity::headerTitle() const { return "Games"; }

void GamesActivity::rebuildRows() {
  rowItems_.resize(kGamesCount);
  rowBadges_.resize(kGamesCount);
  for (size_t i = 0; i < kGamesCount; ++i) {
    rowBadges_[i] = hasGameSave(kGamesCatalog[i].id) ? "Resume" : "";
    rowItems_[i] = {};
    rowItems_[i].label = kGamesCatalog[i].title;
    rowItems_[i].subtitle = kGamesCatalog[i].subtitle;
    rowItems_[i].value = rowBadges_[i].empty() ? nullptr : rowBadges_[i].c_str();
    rowItems_[i].actionValue = static_cast<int16_t>(i);
  }
}

void GamesActivity::buildScreen(UiScreen& screen) {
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

void GamesActivity::activateIndex(const int index) {
  if (index < 0 || static_cast<size_t>(index) >= kGamesCount) return;
  app.clearTapFlash();

  std::unique_ptr<Activity> child;
  switch (index) {
    case 0:
      child = makeUniqueNoThrow<Game2048Activity>(renderer, mappedInput);
      break;
    case 1:
      child = makeUniqueNoThrow<MinesweeperActivity>(renderer, mappedInput);
      break;
    case 2:
      child = makeUniqueNoThrow<SudokuActivity>(renderer, mappedInput);
      break;
    case 3:
      child = makeUniqueNoThrow<WordleActivity>(renderer, mappedInput);
      break;
    case 4:
      child = makeUniqueNoThrow<PicrossActivity>(renderer, mappedInput);
      break;
    case 5:
      child = makeUniqueNoThrow<ConnectFourActivity>(renderer, mappedInput);
      break;
    case 6:
      child = makeUniqueNoThrow<OthelloActivity>(renderer, mappedInput);
      break;
    case 7:
      child = makeUniqueNoThrow<CheckersActivity>(renderer, mappedInput);
      break;
    case 8:
      child = makeUniqueNoThrow<SolitaireActivity>(renderer, mappedInput);
      break;
    case 9:
      child = makeUniqueNoThrow<ChessActivity>(renderer, mappedInput);
      break;
    default:
      break;
  }

  if (child) {
    startActivityForResult(std::move(child), [this](const ActivityResult&) { requestUpdate(true); });
  } else {
    requestUpdate();
  }
}

}  // namespace games
