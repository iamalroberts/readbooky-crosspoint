#include "SudokuActivity.h"

#include <GfxRenderer.h>
#include <Memory.h>

#include <algorithm>

#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "fontIds.h"
#include "games/SudokuSave.h"

namespace games {

SudokuActivity::SudokuActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : GameActivityBase("Sudoku", "sudoku", renderer, mappedInput) {}

std::string SudokuActivity::statusLine() const {
  if (!game_) return "";
  if (game_->solvedFlag) return "SOLVED!";
  std::string s = sudoku::levelName(game_->puzzle.level);
  s += " | Left: " + std::to_string(sudoku::emptyCount(*game_));
  return s;
}

void SudokuActivity::onGameEnter() {
  game_ = makeUniqueNoThrow<sudoku::Game>();
  if (!game_) return;

  std::string raw;
  if (loadGameJson(gameId_, raw)) {
    if (sudoku::fromJson(raw, *game_)) {
      selectedCell_ = 0;
      for (int i = 0; i < sudoku::kCells; ++i) {
        if (!sudoku::isGiven(*game_, i)) {
          selectedCell_ = i;
          break;
        }
      }
      return;
    }
    quarantineCorruptGameSave(gameId_);
  }
  startNewPuzzle(sudoku::Level::Easy, true);
}

void SudokuActivity::onGameExit() { game_.reset(); }

void SudokuActivity::saveGameState() {
  if (game_) saveGameJson(gameId_, sudoku::toJson(*game_));
}

void SudokuActivity::startNewPuzzle(const sudoku::Level level, const bool trySdPack) {
  if (!game_) return;
  sudoku::Puzzle puz{};
  bool ok = false;

  // Optional SD puzzle pack (/.crosspoint/games/assets/sudoku/puzzles.txt)
  if (trySdPack) {
    std::string sdText;
    if (loadGameAssetText("sudoku/puzzles.txt", sdText, 64 * 1024)) {
      ok = sudoku::pickSdPuzzle(sdText, nextHardwareSeed(), puz);
    }
  }

  if (!ok) {
    // Heap-allocate Workspace (~1.1 KB) temporarily and free immediately after carving!
    auto work = makeUniqueNoThrow<sudoku::Workspace>();
    if (work) {
      uint32_t rng = nextHardwareSeed();
      ok = sudoku::generate(puz, level, *work, rng, level == sudoku::Level::Easy ? 16 : 48);
      if (!ok) {
        // Fallback: accept any valid carved grid so generation is always fast & deterministic
        uint8_t sol[sudoku::kCells]{};
        if (sudoku::fillComplete(sol, *work, rng)) {
          ok = sudoku::carve(puz, sol, *work, rng);
        }
      }
    }
  }

  if (ok) {
    sudoku::startGame(*game_, puz);
    selectedCell_ = 0;
    for (int i = 0; i < sudoku::kCells; ++i) {
      if (!sudoku::isGiven(*game_, i)) {
        selectedCell_ = i;
        break;
      }
    }
    notesMode_ = false;
    notice_.clear();
    saveGameState();
    requestCleanRefresh(false);
  }
}

SudokuActivity::Layout SudokuActivity::layout(const Rect& canvas) const {
  Layout l;
  const int infoH = 22;
  const int padH = 98;
  const int availH = std::max(180, canvas.height - infoH - padH - 12);
  l.cell = std::max(24, std::min(canvas.width / 9, availH / 9));
  const int gridSz = l.cell * 9;
  l.gridX = canvas.x + (canvas.width - gridSz) / 2;
  l.gridY = canvas.y + infoH + 4;
  l.padY = l.gridY + gridSz + 10;
  l.padH = std::min(padH, std::max(64, canvas.y + canvas.height - l.padY - 4));
  return l;
}

void SudokuActivity::applyDigit(const int digit) {
  if (!game_ || digit < 1 || digit > 9) return;
  game_->armed = static_cast<uint8_t>(digit);
  if (selectedCell_ < 0 || selectedCell_ >= sudoku::kCells) return;
  if (sudoku::isGiven(*game_, selectedCell_)) {
    notice_ = "Clue cell cannot be changed";
    requestUpdate();
    return;
  }

  notice_.clear();
  if (notesMode_) {
    sudoku::holdCell(*game_, selectedCell_);
  } else {
    sudoku::tapCell(*game_, selectedCell_);
  }
  saveGameState();
  if (game_->solvedFlag) {
    refreshPolicy_.forceCleanNext(false);
    const char* opts[] = {"New Puzzle", "View Board"};
    popup_.showMessage("Sudoku Solved!", "Great job! Every row, column, and box is complete.", opts, 2, 0,
                       [this](const int idx) {
                         if (idx == 0) openDifficultyMenu();
                         else requestUpdate();
                       });
  }
  requestUpdate();
}

void SudokuActivity::clearSelectedCell() {
  if (!game_ || selectedCell_ < 0 || selectedCell_ >= sudoku::kCells) return;
  if (sudoku::isGiven(*game_, selectedCell_)) return;
  if (game_->entry[selectedCell_] == 0 && game_->note[selectedCell_] == 0) return;
  sudoku::pushUndo(*game_, selectedCell_);
  game_->entry[selectedCell_] = 0;
  game_->note[selectedCell_] = 0;
  game_->solvedFlag = 0;
  notice_.clear();
  saveGameState();
  requestUpdate();
}

void SudokuActivity::applyHint() {
  if (!game_ || game_->solvedFlag) return;
  // First check if any entered digit contradicts the solution
  const int wrong = sudoku::firstWrong(*game_);
  if (wrong != sudoku::kNoCell) {
    selectedCell_ = wrong;
    notice_ = "Highlighted cell does not match solution";
    requestUpdate();
    return;
  }
  uint8_t cur[sudoku::kCells]{};
  for (int i = 0; i < sudoku::kCells; ++i) cur[i] = sudoku::valueAt(*game_, i);
  const sudoku::Hint h = sudoku::nextHint(cur, sudoku::Technique::Swordfish);
  if (h.found && h.cell >= 0 && h.cell < sudoku::kCells) {
    selectedCell_ = h.cell;
    game_->armed = static_cast<uint8_t>(h.digit);
    sudoku::tapCell(*game_, h.cell);
    ++game_->hintsUsed;
    notice_ = std::string("Hint: ") + sudoku::techniqueName(h.technique);
    saveGameState();
    requestUpdate();
  }
}

void SudokuActivity::openDifficultyMenu() {
  const char* opts[] = {"Easy", "Medium", "Hard", "Expert", "SD Pack (if present)"};
  popup_.show("New Sudoku Puzzle", opts, 5, static_cast<int>(game_ ? game_->puzzle.level : sudoku::Level::Easy),
              [this](const int idx) {
                if (idx >= 0 && idx <= 3) {
                  startNewPuzzle(static_cast<sudoku::Level>(idx), false);
                } else if (idx == 4) {
                  startNewPuzzle(sudoku::Level::Medium, true);
                }
              });
  requestUpdate();
}

bool SudokuActivity::handleGameLongPress(const int tx, const int ty) {
  if (!game_) return false;
  const Layout l = layout(computeGameCanvas(renderer));
  const int gridSz = l.cell * 9;
  if (tx >= l.gridX && tx < l.gridX + gridSz && ty >= l.gridY && ty < l.gridY + gridSz) {
    const int c = (tx - l.gridX) / l.cell;
    const int r = (ty - l.gridY) / l.cell;
    selectedCell_ = sudoku::cellAt(r, c);
    sudoku::holdCell(*game_, selectedCell_);
    saveGameState();
    requestUpdate();
    return true;
  }
  return false;
}

void SudokuActivity::handleGameTap(const int tx, const int ty) {
  if (!game_) return;
  const int tb = hitTestGameToolbar(renderer, tx, ty, 4);
  if (tb >= 0) {
    haptic_feedback::touchAction();
    if (tb == 0) {
      notesMode_ = !notesMode_;
      requestUpdate();
    } else if (tb == 1) {
      if (sudoku::undoOnce(*game_)) {
        saveGameState();
        requestUpdate();
      }
    } else if (tb == 2) {
      applyHint();
    } else if (tb == 3) {
      openDifficultyMenu();
    }
    return;
  }

  const Rect canvas = computeGameCanvas(renderer);
  const Layout l = layout(canvas);
  const int gridSz = l.cell * 9;
  // Grid tap selects cell
  if (tx >= l.gridX && tx < l.gridX + gridSz && ty >= l.gridY && ty < l.gridY + gridSz) {
    const int c = (tx - l.gridX) / l.cell;
    const int r = (ty - l.gridY) / l.cell;
    selectedCell_ = sudoku::cellAt(r, c);
    if (sudoku::isGiven(*game_, selectedCell_)) {
      game_->armed = game_->puzzle.given[selectedCell_];
    }
    notice_.clear();
    haptic_feedback::touchAction();
    requestUpdate();
    return;
  }

  // 2x5 digit keypad tap (1..5 on row 0, 6..9 + Clr on row 1)
  if (ty >= l.padY && ty < l.padY + l.padH && tx >= canvas.x && tx < canvas.x + canvas.width) {
    const int col = std::clamp((tx - canvas.x) * 5 / std::max(1, canvas.width), 0, 4);
    const int row = (ty - l.padY) < (l.padH / 2) ? 0 : 1;
    const int idx = row * 5 + col;
    haptic_feedback::touchAction();
    if (idx < 9) applyDigit(idx + 1);
    else clearSelectedCell();
  }
}

void SudokuActivity::handleGameButtons() {
  if (!game_) return;
  int r = sudoku::rowOf(selectedCell_);
  int c = sudoku::columnOf(selectedCell_);
  if (mappedInput.wasPressed(MappedInputManager::Button::Left)) {
    c = (c + 8) % 9;
    selectedCell_ = sudoku::cellAt(r, c);
    requestUpdate();
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Right)) {
    c = (c + 1) % 9;
    selectedCell_ = sudoku::cellAt(r, c);
    requestUpdate();
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Up)) {
    r = (r + 8) % 9;
    selectedCell_ = sudoku::cellAt(r, c);
    requestUpdate();
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Down)) {
    r = (r + 1) % 9;
    selectedCell_ = sudoku::cellAt(r, c);
    requestUpdate();
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    // Physical Confirm cycles armed digit into selected cell
    const int nextDigit = (sudoku::valueAt(*game_, selectedCell_) % 9) + 1;
    applyDigit(nextDigit);
  }
}

void SudokuActivity::openGameMenu() {
  const char* opts[] = {"New Puzzle...", notesMode_ ? "Switch to Pen" : "Switch to Notes", "Hint", "Clear Cell",
                        "Full Refresh", "Back to Games"};
  popup_.show("Sudoku", opts, 6, 0, [this](const int idx) {
    if (idx == 0) openDifficultyMenu();
    else if (idx == 1) {
      notesMode_ = !notesMode_;
      requestUpdate();
    } else if (idx == 2) applyHint();
    else if (idx == 3) clearSelectedCell();
    else if (idx == 4) requestCleanRefresh(true);
    else if (idx == 5) finish();
  });
  requestUpdate();
}

void SudokuActivity::renderGameBody(const Rect& canvas) {
  if (!game_) return;
  const Layout l = layout(canvas);
  const int gridSz = l.cell * 9;

  const std::string tip =
      notice_.empty() ? (notesMode_ ? "NOTES mode: tap cell, then digit" : "PEN mode: tap cell, then digit") : notice_;
  drawCenteredTextInRect(renderer, Rect{canvas.x, canvas.y, canvas.width, 22}, SMALL_FONT_ID, tip.c_str(), true);

  const uint8_t matchDigit = sudoku::valueAt(*game_, selectedCell_);

  for (int r = 0; r < 9; ++r) {
    for (int c = 0; c < 9; ++c) {
      const int idx = sudoku::cellAt(r, c);
      const int x = l.gridX + c * l.cell;
      const int y = l.gridY + r * l.cell;
      const Rect cellRect{x, y, l.cell, l.cell};
      const uint8_t val = sudoku::valueAt(*game_, idx);
      const bool given = sudoku::isGiven(*game_, idx);
      const bool clash = sudoku::isClashing(*game_, idx);

      if (clash) {
        renderer.fillRect(x, y, l.cell, l.cell, true);
      } else if (matchDigit != 0 && val == matchDigit && idx != selectedCell_) {
        renderer.fillRectDither(x + 1, y + 1, l.cell - 2, l.cell - 2, Color::LightGray);
      } else {
        renderer.fillRect(x, y, l.cell, l.cell, false);
      }
      renderer.drawRect(x, y, l.cell, l.cell, true);

      if (val != 0) {
        char buf[2] = {static_cast<char>('0' + val), '\0'};
        drawCenteredTextInRect(renderer, cellRect, UI_12_FONT_ID, buf, !clash,
                               given ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
        if (clash) {
          renderer.fillRect(x + l.cell - 7, y + 3, 4, 4, false);
        }
      } else {
        const sudoku::Mask notes = sudoku::visibleNotes(*game_, idx);
        if (notes != 0) {
          const int subW = l.cell / 3;
          const int subH = l.cell / 3;
          for (int d = 1; d <= 9; ++d) {
            if ((notes & sudoku::bitFor(d)) == 0) continue;
            const int sr = (d - 1) / 3;
            const int sc = (d - 1) % 3;
            char nb[2] = {static_cast<char>('0' + d), '\0'};
            drawCenteredTextInRect(renderer, Rect{x + sc * subW, y + sr * subH, subW, subH}, SMALL_FONT_ID, nb, true);
          }
        }
      }
    }
  }

  // Bold 3x3 box dividers
  for (int i = 0; i <= 9; i += 3) {
    const int lx = l.gridX + i * l.cell;
    const int ly = l.gridY + i * l.cell;
    renderer.fillRect(lx - 1, l.gridY, 3, gridSz + 1, true);
    renderer.fillRect(l.gridX, ly - 1, gridSz + 1, 3, true);
  }

  // Thick selection cursor
  const int selX = l.gridX + sudoku::columnOf(selectedCell_) * l.cell;
  const int selY = l.gridY + sudoku::rowOf(selectedCell_) * l.cell;
  drawThickFocusRect(renderer, selX + 1, selY + 1, l.cell - 2, l.cell - 2, 3, true);

  // 2x5 touch keypad below grid
  const int gap = 6;
  const int keyW = (canvas.width - gap * 4) / 5;
  const int keyH = (l.padH - gap) / 2;
  for (int row = 0; row < 2; ++row) {
    for (int col = 0; col < 5; ++col) {
      const int idx = row * 5 + col;
      const int kx = canvas.x + col * (keyW + gap);
      const int ky = l.padY + row * (keyH + gap);
      const Rect kr{kx, ky, keyW, keyH};
      if (idx < 9) {
        const int digit = idx + 1;
        const bool complete = sudoku::placedCount(*game_, digit) >= 9;
        const bool armed = (game_->armed == digit);
        if (armed) {
          renderer.fillRoundedRect(kx, ky, keyW, keyH, 6, Color::Black);
        } else if (complete) {
          renderer.fillRectDither(kx + 2, ky + 2, keyW - 4, keyH - 4, Color::LightGray);
          renderer.drawRoundedRect(kx, ky, keyW, keyH, 1, 6, true);
        } else {
          renderer.drawRoundedRect(kx, ky, keyW, keyH, 2, 6, true);
        }
        char db[2] = {static_cast<char>('0' + digit), '\0'};
        drawCenteredTextInRect(renderer, kr, UI_12_FONT_ID, db, !armed, EpdFontFamily::BOLD);
      } else {
        renderer.drawRoundedRect(kx, ky, keyW, keyH, 2, 6, true);
        drawCenteredTextInRect(renderer, kr, UI_10_FONT_ID, "Clr", true, EpdFontFamily::BOLD);
      }
    }
  }

  const ToolbarButton bar[4] = {
      {notesMode_ ? "Notes*" : "Notes", notesMode_, true},
      {"Undo", false, sudoku::canUndo(*game_)},
      {"Hint", false, !game_->solvedFlag},
      {"New", false, true},
  };
  drawGameToolbar(renderer, bar, 4);
}

}  // namespace games
