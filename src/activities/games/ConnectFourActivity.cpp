#include "ConnectFourActivity.h"

#include <GfxRenderer.h>

#include <algorithm>

#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "fontIds.h"
#include "games/BoardGameSaves.h"
#include "games/ConnectFourBrain.h"

namespace games {

ConnectFourActivity::ConnectFourActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : GameActivityBase("ConnectFour", "connectfour", renderer, mappedInput) {}

std::string ConnectFourActivity::statusLine() const {
  if (game_.outcome == connectfour::Outcome::LightWins) return "Hollow (P1) Wins!";
  if (game_.outcome == connectfour::Outcome::DarkWins) return vsCpu_ ? "CPU (Solid) Wins!" : "Solid (P2) Wins!";
  if (game_.outcome == connectfour::Outcome::Draw) return "Draw Game";
  const std::string mode = vsCpu_ ? "vs CPU" : "2P";
  const std::string turn = (game_.turn == connectfour::kLight) ? "Hollow's turn" : (vsCpu_ ? "CPU turn" : "Solid's turn");
  return mode + " | " + turn;
}

void ConnectFourActivity::onGameEnter() {
  std::string raw;
  if (loadGameJson(gameId_, raw)) {
    if (connectFourFromJson(raw, game_, vsCpu_)) return;
    quarantineCorruptGameSave(gameId_);
  }
  connectfour::start(game_);
  vsCpu_ = false;
}

void ConnectFourActivity::saveGameState() { saveGameJson(gameId_, connectFourToJson(game_, vsCpu_)); }

ConnectFourActivity::Geom ConnectFourActivity::geom(const Rect& canvas) const {
  const int topPad = 44;
  const int cellW = canvas.width / connectfour::kColumns;
  const int cellH = (canvas.height - topPad - 12) / connectfour::kRows;
  const int cell = std::max(30, std::min(62, std::min(cellW, cellH)));
  const int bw = cell * connectfour::kColumns;
  const int bh = cell * connectfour::kRows;
  return Geom{canvas.x + (canvas.width - bw) / 2, canvas.y + topPad + (canvas.height - topPad - bh) / 2, cell};
}

void ConnectFourActivity::startNew(const bool vsCpu) {
  vsCpu_ = vsCpu;
  connectfour::start(game_);
  selectedCol_ = 3;
  saveGameState();
  requestCleanRefresh(false);
}

void ConnectFourActivity::showEndPopup() {
  refreshPolicy_.forceCleanNext(false);
  const char* title = "Game Over";
  std::string msg = "It's a draw!";
  if (game_.outcome == connectfour::Outcome::LightWins) {
    title = "Hollow Wins!";
    msg = vsCpu_ ? "You connected four!" : "Player 1 (Hollow) connected four!";
  } else if (game_.outcome == connectfour::Outcome::DarkWins) {
    title = vsCpu_ ? "CPU Wins!" : "Solid Wins!";
    msg = vsCpu_ ? "CPU connected four." : "Player 2 (Solid) connected four!";
  }
  const char* opts[] = {"Play Again", "View Board"};
  popup_.showMessage(title, msg.c_str(), opts, 2, 0, [this](const int idx) {
    if (idx == 0) startNew(vsCpu_);
    else requestUpdate();
  });
}

void ConnectFourActivity::playColumn(const int col) {
  selectedCol_ = std::clamp(col, 0, connectfour::kColumns - 1);
  if (connectfour::over(game_)) {
    startNew(vsCpu_);
    return;
  }
  if (!connectfour::drop(game_, selectedCol_)) return;

  if (!connectfour::over(game_) && vsCpu_ && game_.turn == connectfour::kDark) {
    const int cpuCol = connectfour::chooseColumn(game_);
    if (cpuCol >= 0) {
      connectfour::drop(game_, cpuCol);
      selectedCol_ = cpuCol;
    }
  }
  saveGameState();
  if (connectfour::over(game_)) showEndPopup();
  requestUpdate();
}

void ConnectFourActivity::handleGameTap(const int tx, const int ty) {
  const int tb = hitTestGameToolbar(renderer, tx, ty, 3);
  if (tb >= 0) {
    haptic_feedback::touchAction();
    if (tb == 0) playColumn(selectedCol_);
    else if (tb == 1) startNew(!vsCpu_);
    else if (tb == 2) startNew(vsCpu_);
    return;
  }

  const Geom g = geom(computeGameCanvas(renderer));
  const int bw = g.cell * connectfour::kColumns;
  const int bh = g.cell * connectfour::kRows;
  if (tx >= g.x && tx < g.x + bw && ty >= g.y - 36 && ty < g.y + bh) {
    const int col = (tx - g.x) / g.cell;
    haptic_feedback::touchAction();
    playColumn(col);
  }
}

void ConnectFourActivity::handleGameButtons() {
  if (mappedInput.wasPressed(MappedInputManager::Button::Left)) {
    selectedCol_ = (selectedCol_ + connectfour::kColumns - 1) % connectfour::kColumns;
    requestUpdate();
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Right)) {
    selectedCol_ = (selectedCol_ + 1) % connectfour::kColumns;
    requestUpdate();
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm) ||
             mappedInput.wasPressed(MappedInputManager::Button::Down)) {
    playColumn(selectedCol_);
  }
}

void ConnectFourActivity::openGameMenu() {
  const char* opts[] = {"New Game (2 Players)", "New Game (vs CPU)", "Full Refresh", "Back to Games"};
  popup_.show("Connect Four", opts, 4, vsCpu_ ? 1 : 0, [this](const int idx) {
    if (idx == 0) startNew(false);
    else if (idx == 1) startNew(true);
    else if (idx == 2) requestCleanRefresh(true);
    else if (idx == 3) finish();
  });
  requestUpdate();
}

void ConnectFourActivity::renderGameBody(const Rect& canvas) {
  const Geom g = geom(canvas);
  const int bw = g.cell * connectfour::kColumns;
  const int bh = g.cell * connectfour::kRows;

  // Column selector triangle above selected column
  if (!connectfour::over(game_)) {
    const int cx = g.x + selectedCol_ * g.cell + g.cell / 2;
    const int py = g.y - 10;
    const int xs[3] = {cx - 10, cx + 10, cx};
    const int ys[3] = {py - 12, py - 12, py};
    renderer.fillPolygon(xs, ys, 3, true);
  }

  // Detect winning line cells for clear highlight
  int winLine[4] = {-1, -1, -1, -1};
  bool hasWin = false;
  if (game_.outcome == connectfour::Outcome::LightWins) {
    hasWin = connectfour::winningLine(game_, connectfour::kLight, winLine);
  } else if (game_.outcome == connectfour::Outcome::DarkWins) {
    hasWin = connectfour::winningLine(game_, connectfour::kDark, winLine);
  }

  // Board housing
  renderer.fillRectDither(g.x, g.y, bw, bh, Color::LightGray);
  renderer.drawRoundedRect(g.x, g.y, bw, bh, 3, 8, true);

  const int radius = std::max(10, g.cell / 2 - 6);
  for (int c = 0; c < connectfour::kColumns; ++c) {
    for (int r = 0; r < connectfour::kRows; ++r) {
      // Row 0 is bottom in ConnectFourCore
      const int screenRow = connectfour::kRows - 1 - r;
      const int cx = g.x + c * g.cell + g.cell / 2;
      const int cy = g.y + screenRow * g.cell + g.cell / 2;
      const uint8_t v = game_.cell[c][r];
      const int flat = c * connectfour::kRows + r;
      bool isWinCell = false;
      if (hasWin) {
        for (int k = 0; k < 4; ++k) {
          if (winLine[k] == flat) isWinCell = true;
        }
      }

      // White slot background
      drawCircleFilled(renderer, cx, cy, radius, false);
      drawCircleOutline(renderer, cx, cy, radius, 1, true);

      if (v == connectfour::kLight) {
        drawCircleOutline(renderer, cx, cy, radius - 1, 3, true);
        drawCircleOutline(renderer, cx, cy, radius - 6, 1, true);
      } else if (v == connectfour::kDark) {
        drawCircleFilled(renderer, cx, cy, radius - 1, true);
      }

      if (c == game_.lastColumn && r == game_.lastRow) {
        drawCircleFilled(renderer, cx, cy, 4, v == connectfour::kLight);
      }
      if (isWinCell) {
        drawThickFocusRect(renderer, g.x + c * g.cell + 2, g.y + screenRow * g.cell + 2, g.cell - 4, g.cell - 4, 3,
                           true);
      }
    }
  }

  const ToolbarButton bar[3] = {
      {"Drop", false, !connectfour::over(game_)},
      {vsCpu_ ? "Mode: CPU" : "Mode: 2P", false, true},
      {"New", false, true},
  };
  drawGameToolbar(renderer, bar, 3);
}

}  // namespace games
