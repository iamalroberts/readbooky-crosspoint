#include "PicrossActivity.h"

#include <GfxRenderer.h>

#include <algorithm>
#include <string>

#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "fontIds.h"

namespace games {

PicrossActivity::PicrossActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : GameActivityBase("Picross", "picross", renderer, mappedInput) {}

std::string PicrossActivity::statusLine() const {
  if (board_.solved()) {
    return std::string("SOLVED: ") + board_.puzzleName();
  }
  const int sz = board_.size();
  return std::to_string(sz) + "x" + std::to_string(sz) + " #" + std::to_string(board_.index() + 1) +
         " | Mistakes: " + std::to_string(board_.mistakes());
}

void PicrossActivity::onGameEnter() {
  std::string sdText;
  if (loadGameAssetText("picross/puzzles.txt", sdText, 48 * 1024)) {
    picross::parseSdPuzzlePack(sdText, sdPuzzles_);
  }

  std::string raw;
  if (loadGameJson(gameId_, raw)) {
    if (picross::fromJson(raw, board_, progress_)) {
      curRow_ = 0;
      curCol_ = 0;
      return;
    }
    quarantineCorruptGameSave(gameId_);
  }
  board_.load(progress_.nextUnsolved());
}

void PicrossActivity::onGameExit() {
  sdPuzzles_.clear();
  sdPuzzles_.shrink_to_fit();
}

void PicrossActivity::saveGameState() {
  if (!board_.isCustom()) {
    saveGameJson(gameId_, picross::toJson(board_, progress_));
  }
}

PicrossActivity::Geom PicrossActivity::geom(const Rect& canvas) const {
  Geom g;
  const int n = board_.size();
  g.clueLeftW = (n <= 5) ? 74 : (n <= 7 ? 88 : 104);
  g.clueTopH = (n <= 5) ? 74 : (n <= 7 ? 94 : 114);
  const int availW = std::max(100, canvas.width - g.clueLeftW - 8);
  const int availH = std::max(100, canvas.height - g.clueTopH - 26);
  g.cell = std::max(22, std::min(availW / n, availH / n));
  const int totalW = g.clueLeftW + g.cell * n;
  const int totalH = g.clueTopH + g.cell * n;
  const int originX = canvas.x + std::max(0, (canvas.width - totalW) / 2);
  const int originY = canvas.y + 24 + std::max(0, (canvas.height - 24 - totalH) / 2);
  g.gridX = originX + g.clueLeftW;
  g.gridY = originY + g.clueTopH;
  return g;
}

bool PicrossActivity::hitCell(const int tx, const int ty, int& rowOut, int& colOut) const {
  const Geom g = geom(computeGameCanvas(renderer));
  const int n = board_.size();
  if (tx < g.gridX || ty < g.gridY) return false;
  const int c = (tx - g.gridX) / g.cell;
  const int r = (ty - g.gridY) / g.cell;
  if (r < 0 || r >= n || c < 0 || c >= n) return false;
  rowOut = r;
  colOut = c;
  return true;
}

void PicrossActivity::applyCell(const int row, const int col, const bool forceMark) {
  curRow_ = row;
  curCol_ = col;
  if (board_.solved()) {
    openPuzzlePicker();
    return;
  }
  const bool changed = (forceMark || markMode_) ? board_.mark(row, col) : board_.fill(row, col);
  if (!changed) return;

  if (board_.solved()) {
    if (!board_.isCustom()) progress_.markSolved(board_.index());
    saveGameState();
    refreshPolicy_.forceCleanNext(false);
    const std::string title = std::string("Solved: ") + board_.puzzleName();
    const std::string msg = "Completed with " + std::to_string(board_.mistakes()) + " mistakes (" +
                            std::to_string(progress_.solvedCount()) + "/" + std::to_string(picross::kPuzzleCount) +
                            " bank solved).";
    const char* opts[] = {"Next Puzzle", "Pick Puzzle", "View Picture"};
    popup_.showMessage(title.c_str(), msg.c_str(), opts, 3, 0, [this](const int idx) {
      if (idx == 0) {
        board_.load(progress_.nextUnsolved());
        curRow_ = 0;
        curCol_ = 0;
        saveGameState();
        refreshPolicy_.forceCleanNext(false);
      } else if (idx == 1) {
        openPuzzlePicker();
        return;
      }
      requestUpdate();
    });
  } else {
    saveGameState();
  }
  requestUpdate();
}

void PicrossActivity::openPuzzleListForSize(const int targetSize) {
  std::vector<int> indices;
  std::vector<std::string> labels;
  if (targetSize == 0) {
    // SD custom puzzles
    for (size_t i = 0; i < sdPuzzles_.size() && labels.size() < 14; ++i) {
      indices.push_back(static_cast<int>(i));
      labels.push_back(std::to_string(sdPuzzles_[i].size) + "x" + std::to_string(sdPuzzles_[i].size) + " " +
                       sdPuzzles_[i].name);
    }
  } else {
    for (int i = 0; i < picross::kPuzzleCount; ++i) {
      if (picross::kPuzzles[i].size == targetSize) {
        indices.push_back(i);
        std::string lbl = "#" + std::to_string(i + 1);
        if (progress_.isSolved(i)) {
          lbl += " [OK] ";
          lbl += picross::kPuzzles[i].name;
        } else {
          lbl += " (Unsolved)";
        }
        labels.push_back(lbl);
      }
    }
  }
  if (labels.empty()) return;
  std::vector<const char*> ptrs;
  ptrs.reserve(labels.size());
  for (const auto& s : labels) ptrs.push_back(s.c_str());

  const std::string heading = targetSize == 0 ? "SD Picross Pack"
                                              : (std::to_string(targetSize) + "x" + std::to_string(targetSize) +
                                                 " Puzzles");
  popup_.show(heading.c_str(), ptrs.data(), static_cast<int>(ptrs.size()), 0,
              [this, targetSize, indices](const int choice) {
                if (choice < 0 || static_cast<size_t>(choice) >= indices.size()) return;
                if (targetSize == 0) {
                  board_.loadCustom(sdPuzzles_[indices[choice]], indices[choice]);
                } else {
                  board_.load(indices[choice]);
                  saveGameState();
                }
                curRow_ = 0;
                curCol_ = 0;
                refreshPolicy_.forceCleanNext(false);
                requestUpdate();
              });
  requestUpdate();
}

void PicrossActivity::openPuzzlePicker() {
  std::vector<const char*> opts = {"5x5 Puzzles (12)", "7x7 Puzzles (10)", "10x10 Puzzles (8)"};
  if (!sdPuzzles_.empty()) opts.push_back("SD Custom Pack");
  popup_.show("Choose Size", opts.data(), static_cast<int>(opts.size()), 0, [this](const int idx) {
    if (idx == 0) openPuzzleListForSize(5);
    else if (idx == 1) openPuzzleListForSize(7);
    else if (idx == 2) openPuzzleListForSize(10);
    else if (idx == 3 && !sdPuzzles_.empty()) openPuzzleListForSize(0);
  });
  requestUpdate();
}

bool PicrossActivity::handleGameLongPress(const int tx, const int ty) {
  int r = 0, c = 0;
  if (!hitCell(tx, ty, r, c)) return false;
  applyCell(r, c, /*forceMark=*/true);
  return true;
}

void PicrossActivity::handleGameTap(const int tx, const int ty) {
  const int tb = hitTestGameToolbar(renderer, tx, ty, 4);
  if (tb >= 0) {
    haptic_feedback::touchAction();
    if (tb == 0) {
      markMode_ = false;
      requestUpdate();
    } else if (tb == 1) {
      markMode_ = true;
      requestUpdate();
    } else if (tb == 2) {
      openPuzzlePicker();
    } else if (tb == 3) {
      board_.reset();
      saveGameState();
      requestCleanRefresh(false);
    }
    return;
  }

  int r = 0, c = 0;
  if (hitCell(tx, ty, r, c)) {
    haptic_feedback::touchAction();
    applyCell(r, c, /*forceMark=*/false);
  }
}

void PicrossActivity::handleGameButtons() {
  const int n = board_.size();
  if (mappedInput.wasPressed(MappedInputManager::Button::Left)) {
    curCol_ = (curCol_ + n - 1) % n;
    requestUpdate();
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Right)) {
    curCol_ = (curCol_ + 1) % n;
    requestUpdate();
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Up)) {
    curRow_ = (curRow_ + n - 1) % n;
    requestUpdate();
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Down)) {
    curRow_ = (curRow_ + 1) % n;
    requestUpdate();
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    applyCell(curRow_, curCol_, /*forceMark=*/false);
  }
}

void PicrossActivity::openGameMenu() {
  const char* opts[] = {"Choose Puzzle...", "Reset Board", markMode_ ? "Switch to Fill" : "Switch to Mark X",
                        "Full Refresh", "Back to Games"};
  popup_.show("Picross", opts, 5, 0, [this](const int idx) {
    if (idx == 0) openPuzzlePicker();
    else if (idx == 1) {
      board_.reset();
      saveGameState();
      requestCleanRefresh(false);
    } else if (idx == 2) {
      markMode_ = !markMode_;
      requestUpdate();
    } else if (idx == 3) requestCleanRefresh(true);
    else if (idx == 4) finish();
  });
  requestUpdate();
}

void PicrossActivity::renderGameBody(const Rect& canvas) {
  const std::string tip = markMode_ ? "MARK mode: tap to toggle X" : "FILL mode: tap to fill, hold to mark X";
  drawCenteredTextInRect(renderer, Rect{canvas.x, canvas.y, canvas.width, 22}, SMALL_FONT_ID, tip.c_str(), true);

  const Geom g = geom(canvas);
  const int n = board_.size();
  const int gridSz = g.cell * n;
  uint8_t runs[picross::kMaxSize]{};

  // Column clues above grid (bottom-aligned inside clueTopH)
  const int lh = std::max(14, renderer.getLineHeight(SMALL_FONT_ID));
  for (int c = 0; c < n; ++c) {
    const int cnt = board_.colClues(c, runs);
    const bool done = board_.colSatisfied(c);
    const int cx = g.gridX + c * g.cell;
    if (done) {
      renderer.fillRectDither(cx + 1, g.gridY - g.clueTopH, g.cell - 2, g.clueTopH - 2, Color::LightGray);
    }
    if (cnt == 0) {
      drawCenteredTextInRect(renderer, Rect{cx, g.gridY - lh - 4, g.cell, lh}, SMALL_FONT_ID, "0", true);
    } else {
      const int step = std::min(lh, std::max(12, (g.clueTopH - 6) / cnt));
      for (int i = 0; i < cnt; ++i) {
        const int y = g.gridY - 4 - (cnt - i) * step;
        const std::string s = std::to_string(runs[i]);
        drawCenteredTextInRect(renderer, Rect{cx, y, g.cell, step}, SMALL_FONT_ID, s.c_str(), true,
                               done ? EpdFontFamily::REGULAR : EpdFontFamily::BOLD);
      }
    }
  }

  // Row clues left of grid (right-aligned)
  for (int r = 0; r < n; ++r) {
    const int cnt = board_.rowClues(r, runs);
    const bool done = board_.rowSatisfied(r);
    const int ry = g.gridY + r * g.cell;
    if (done) {
      renderer.fillRectDither(g.gridX - g.clueLeftW, ry + 1, g.clueLeftW - 2, g.cell - 2, Color::LightGray);
    }
    std::string line;
    if (cnt == 0) {
      line = "0";
    } else {
      for (int i = 0; i < cnt; ++i) {
        if (i > 0) line += " ";
        line += std::to_string(runs[i]);
      }
    }
    const int tw = renderer.getTextWidth(SMALL_FONT_ID, line.c_str(),
                                         done ? EpdFontFamily::REGULAR : EpdFontFamily::BOLD);
    const int tx = g.gridX - 6 - tw;
    const int ty = ry + std::max(0, (g.cell - lh) / 2);
    renderer.drawText(SMALL_FONT_ID, std::max(canvas.x, tx), ty, line.c_str(), true,
                      done ? EpdFontFamily::REGULAR : EpdFontFamily::BOLD);
  }

  // Grid cells
  for (int r = 0; r < n; ++r) {
    for (int c = 0; c < n; ++c) {
      const int x = g.gridX + c * g.cell;
      const int y = g.gridY + r * g.cell;
      const picross::Cell v = board_.cell(r, c);
      renderer.fillRect(x, y, g.cell, g.cell, false);
      renderer.drawRect(x, y, g.cell, g.cell, true);
      if (v == picross::Cell::Filled) {
        renderer.fillRect(x + 2, y + 2, g.cell - 4, g.cell - 4, true);
      } else if (v == picross::Cell::Crossed) {
        const int pad = std::max(4, g.cell / 4);
        renderer.drawLine(x + pad, y + pad, x + g.cell - pad, y + g.cell - pad, true);
        renderer.drawLine(x + g.cell - pad, y + pad, x + pad, y + g.cell - pad, true);
      } else if (v == picross::Cell::Mistake) {
        renderer.fillRectDither(x + 2, y + 2, g.cell - 4, g.cell - 4, Color::LightGray);
        renderer.drawLine(x + 4, y + 4, x + g.cell - 4, y + g.cell - 4, 2, true);
        renderer.drawLine(x + g.cell - 4, y + 4, x + 4, y + g.cell - 4, 2, true);
      }
    }
  }

  // Bold outer border + 5-cell subdivision lines on 10x10
  renderer.drawRect(g.gridX, g.gridY, gridSz, gridSz, 2, true);
  if (n >= 10) {
    renderer.fillRect(g.gridX + 5 * g.cell - 1, g.gridY, 3, gridSz, true);
    renderer.fillRect(g.gridX, g.gridY + 5 * g.cell - 1, gridSz, 3, true);
  }

  // Thick selection cursor
  drawThickFocusRect(renderer, g.gridX + curCol_ * g.cell + 1, g.gridY + curRow_ * g.cell + 1, g.cell - 2, g.cell - 2,
                     3, board_.cell(curRow_, curCol_) != picross::Cell::Filled);

  const ToolbarButton bar[4] = {
      {"Fill", !markMode_, true},
      {"Mark X", markMode_, true},
      {"Puzzles", false, true},
      {"Reset", false, true},
  };
  drawGameToolbar(renderer, bar, 4);
}

}  // namespace games
