#include "MinesweeperActivity.h"

#include <GfxRenderer.h>

#include <algorithm>

#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "fontIds.h"

namespace games {

MinesweeperActivity::MinesweeperActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : GameActivityBase("Minesweeper", "minesweeper", renderer, mappedInput) {}

std::string MinesweeperActivity::statusLine() const {
  if (game_.status == minesweeper::Status::Won) return "CLEARED! You win";
  if (game_.status == minesweeper::Status::Lost) return "BOOM! Hit a mine";
  return std::string(minesweeper::difficultyName(game_.difficulty)) + " | Mines: " +
         std::to_string(minesweeper::minesRemaining(game_));
}

void MinesweeperActivity::onGameEnter() {
  std::string raw;
  if (loadGameJson(gameId_, raw)) {
    if (minesweeper::fromJson(raw, game_)) return;
    quarantineCorruptGameSave(gameId_);
  }
  minesweeper::start(game_, nextHardwareSeed(), minesweeper::Difficulty::Classic);
}

void MinesweeperActivity::saveGameState() { saveGameJson(gameId_, minesweeper::toJson(game_)); }

MinesweeperActivity::GridGeom MinesweeperActivity::gridGeom(const Rect& canvas) const {
  const int infoH = 26;
  const int cellW = canvas.width / minesweeper::kColumns;
  const int cellH = (canvas.height - infoH) / minesweeper::kRows;
  const int cell = std::max(24, std::min(cellW, cellH));
  const int totalW = cell * minesweeper::kColumns;
  const int totalH = cell * minesweeper::kRows;
  return GridGeom{canvas.x + (canvas.width - totalW) / 2, canvas.y + infoH + (canvas.height - infoH - totalH) / 2,
                  cell};
}

bool MinesweeperActivity::hitCell(const int tx, const int ty, int& colOut, int& rowOut) const {
  const GridGeom g = gridGeom(computeGameCanvas(renderer));
  if (tx < g.x || ty < g.y) return false;
  const int c = (tx - g.x) / g.cell;
  const int r = (ty - g.y) / g.cell;
  if (!minesweeper::inside(c, r)) return false;
  colOut = c;
  rowOut = r;
  return true;
}

void MinesweeperActivity::startNewGame(const minesweeper::Difficulty diff) {
  minesweeper::start(game_, nextHardwareSeed(), diff);
  flagMode_ = false;
  saveGameState();
  requestCleanRefresh(false);
}

void MinesweeperActivity::openDifficultyMenu() {
  const char* opts[] = {"Easy (8 mines)", "Classic (10 mines)", "Hard (15 mines)"};
  popup_.show("Difficulty", opts, 3, static_cast<int>(game_.difficulty), [this](const int idx) {
    if (idx >= 0 && idx <= 2) {
      startNewGame(static_cast<minesweeper::Difficulty>(idx));
    }
  });
  requestUpdate();
}

void MinesweeperActivity::applyCellAction(const int col, const int row, const bool forceFlag) {
  curCol_ = col;
  curRow_ = row;
  if (minesweeper::over(game_)) {
    startNewGame(game_.difficulty);
    return;
  }

  const bool changed = (forceFlag || flagMode_) ? minesweeper::toggleFlag(game_, col, row)
                                                : minesweeper::dig(game_, col, row);
  if (!changed) return;

  saveGameState();
  if (game_.status == minesweeper::Status::Won) {
    refreshPolicy_.forceCleanNext(false);
    const char* opts[] = {"New Game", "View Board"};
    popup_.showMessage("Field Cleared!", "All safe cells revealed.", opts, 2, 0, [this](const int idx) {
      if (idx == 0) startNewGame(game_.difficulty);
      else requestUpdate();
    });
  } else if (game_.status == minesweeper::Status::Lost) {
    refreshPolicy_.forceCleanNext(false);
    const char* opts[] = {"Try Again", "View Board"};
    popup_.showMessage("Mine Hit!", "Game over. Tap Try Again for a fresh board.", opts, 2, 0, [this](const int idx) {
      if (idx == 0) startNewGame(game_.difficulty);
      else requestUpdate();
    });
  }
  requestUpdate();
}

bool MinesweeperActivity::handleGameLongPress(const int tx, const int ty) {
  int c = 0, r = 0;
  if (!hitCell(tx, ty, c, r)) return false;
  applyCellAction(c, r, /*forceFlag=*/true);
  return true;
}

void MinesweeperActivity::handleGameTap(const int tx, const int ty) {
  const int btn = hitTestGameToolbar(renderer, tx, ty, 4);
  if (btn >= 0) {
    haptic_feedback::touchAction();
    if (btn == 0) {
      flagMode_ = false;
      requestUpdate();
    } else if (btn == 1) {
      flagMode_ = true;
      requestUpdate();
    } else if (btn == 2) {
      startNewGame(game_.difficulty);
    } else if (btn == 3) {
      openDifficultyMenu();
    }
    return;
  }
  int c = 0, r = 0;
  if (hitCell(tx, ty, c, r)) {
    haptic_feedback::touchAction();
    applyCellAction(c, r, /*forceFlag=*/false);
  }
}

void MinesweeperActivity::handleGameButtons() {
  if (mappedInput.wasPressed(MappedInputManager::Button::Left)) {
    curCol_ = (curCol_ + minesweeper::kColumns - 1) % minesweeper::kColumns;
    requestUpdate();
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Right)) {
    curCol_ = (curCol_ + 1) % minesweeper::kColumns;
    requestUpdate();
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Up)) {
    curRow_ = (curRow_ + minesweeper::kRows - 1) % minesweeper::kRows;
    requestUpdate();
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Down)) {
    curRow_ = (curRow_ + 1) % minesweeper::kRows;
    requestUpdate();
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    applyCellAction(curCol_, curRow_, /*forceFlag=*/false);
  }
}

void MinesweeperActivity::openGameMenu() {
  const char* opts[] = {"New Game", "Change Difficulty", flagMode_ ? "Switch to Dig" : "Switch to Flag",
                        "Full Refresh", "Back to Games"};
  popup_.show("Minesweeper", opts, 5, 0, [this](const int idx) {
    if (idx == 0) startNewGame(game_.difficulty);
    else if (idx == 1) openDifficultyMenu();
    else if (idx == 2) {
      flagMode_ = !flagMode_;
      requestUpdate();
    } else if (idx == 3) requestCleanRefresh(true);
    else if (idx == 4) finish();
  });
  requestUpdate();
}

void MinesweeperActivity::renderGameBody(const Rect& canvas) {
  const std::string tip = flagMode_ ? "FLAG mode: tap to plant/remove flag" : "DIG mode: tap to open, hold to flag";
  drawCenteredTextInRect(renderer, Rect{canvas.x, canvas.y, canvas.width, 24}, SMALL_FONT_ID, tip.c_str(), true);

  const GridGeom g = gridGeom(canvas);
  const bool showMines = (game_.status == minesweeper::Status::Lost);

  for (int r = 0; r < minesweeper::kRows; ++r) {
    for (int c = 0; c < minesweeper::kColumns; ++c) {
      const int x = g.x + c * g.cell;
      const int y = g.y + r * g.cell;
      const Rect cellRect{x, y, g.cell, g.cell};
      const uint8_t v = game_.cell[c][r];
      const bool revealed = (v & minesweeper::kRevealed) != 0;
      const bool flagged = (v & minesweeper::kFlagged) != 0;
      const bool isMine = (v & minesweeper::kMine) != 0;

      if (revealed) {
        if (isMine) {
          // Detonated mine: solid black + crisp white '*'
          renderer.fillRect(x, y, g.cell, g.cell, true);
          drawCenteredTextInRect(renderer, cellRect, UI_12_FONT_ID, "*", false, EpdFontFamily::BOLD);
        } else {
          renderer.fillRect(x, y, g.cell, g.cell, false);
          renderer.drawRect(x, y, g.cell, g.cell, true);
          const int adj = minesweeper::neighbouringMines(game_, c, r);
          if (adj > 0) {
            char num[4] = {static_cast<char>('0' + adj), '\0'};
            drawCenteredTextInRect(renderer, cellRect, UI_12_FONT_ID, num, true, EpdFontFamily::BOLD);
          }
        }
      } else if (showMines && isMine && !flagged) {
        // Unflagged mine exposed on loss
        renderer.fillRect(x, y, g.cell, g.cell, false);
        renderer.drawRect(x, y, g.cell, g.cell, true);
        drawCircleFilled(renderer, x + g.cell / 2, y + g.cell / 2, std::max(5, g.cell / 4), true);
      } else if (showMines && flagged && !isMine) {
        // Wrong flag on loss
        renderer.fillRect(x, y, g.cell, g.cell, false);
        renderer.drawRect(x, y, g.cell, g.cell, true);
        drawCenteredTextInRect(renderer, cellRect, UI_12_FONT_ID, "X", true, EpdFontFamily::BOLD);
      } else {
        // Covered cell: light dither + crisp raised bevel border
        renderer.fillRectDither(x + 2, y + 2, g.cell - 4, g.cell - 4, Color::LightGray);
        renderer.drawRect(x, y, g.cell, g.cell, true);
        if (flagged) {
          // Crisp monochrome flag pole + solid pennant
          const int px = x + g.cell / 2 - 4;
          const int topY = y + g.cell / 4;
          const int botY = y + g.cell - g.cell / 4;
          renderer.fillRect(px, topY, 2, botY - topY, true);
          renderer.fillRect(px - 4, botY - 2, 12, 3, true);
          const int xs[3] = {px + 2, px + 2, px + g.cell / 3 + 4};
          const int ys[3] = {topY, topY + (botY - topY) / 2, topY + (botY - topY) / 4};
          renderer.fillPolygon(xs, ys, 3, true);
        }
      }

      if (c == curCol_ && r == curRow_) {
        drawThickFocusRect(renderer, x + 1, y + 1, g.cell - 2, g.cell - 2, 3, true);
      }
    }
  }

  renderer.drawRect(g.x, g.y, g.cell * minesweeper::kColumns, g.cell * minesweeper::kRows, 2, true);

  const ToolbarButton bar[4] = {
      {"Dig", !flagMode_, true},
      {"Flag", flagMode_, true},
      {"New", false, true},
      {"Level", false, true},
  };
  drawGameToolbar(renderer, bar, 4);
}

}  // namespace games
