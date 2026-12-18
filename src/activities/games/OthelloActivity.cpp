#include "OthelloActivity.h"

#include <GfxRenderer.h>

#include <algorithm>

#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "fontIds.h"

namespace games {

OthelloActivity::OthelloActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : GameActivityBase("Othello", "othello", renderer, mappedInput) {}

std::string OthelloActivity::statusLine() const {
  const int b = othello::disks(game_, othello::kBlack);
  const int w = othello::disks(game_, othello::kWhite);
  return "Solid " + std::to_string(b) + " - " + std::to_string(w) + " Hollow" + (vsCpu_ ? " (CPU)" : " (2P)");
}

void OthelloActivity::onGameEnter() {
  std::string raw;
  if (loadGameJson(gameId_, raw)) {
    if (othello::fromJson(raw, game_, vsCpu_, cpuLevel_)) return;
    quarantineCorruptGameSave(gameId_);
  }
  othello::start(game_);
  vsCpu_ = false;
  cpuLevel_ = 1;
}

void OthelloActivity::saveGameState() { saveGameJson(gameId_, othello::toJson(game_, vsCpu_, cpuLevel_)); }

OthelloActivity::Geom OthelloActivity::geom(const Rect& canvas) const {
  const int infoH = 30;
  const int cell = std::max(28, std::min(canvas.width / 8, (canvas.height - infoH - 8) / 8));
  const int sz = cell * 8;
  return Geom{canvas.x + (canvas.width - sz) / 2, canvas.y + infoH + (canvas.height - infoH - sz) / 2, cell};
}

void OthelloActivity::startNew(const bool vsCpu, const int level) {
  vsCpu_ = vsCpu;
  cpuLevel_ = std::clamp(level, 0, 2);
  othello::start(game_);
  curRow_ = 2;
  curCol_ = 3;
  saveGameState();
  requestCleanRefresh(false);
}

void OthelloActivity::showEndPopup() {
  refreshPolicy_.forceCleanNext(false);
  const int b = othello::disks(game_, othello::kBlack);
  const int w = othello::disks(game_, othello::kWhite);
  const char* title = (b > w) ? "Solid Wins!" : ((w > b) ? (vsCpu_ ? "CPU Wins!" : "Hollow Wins!") : "Draw!");
  const std::string msg = "Final count: Solid " + std::to_string(b) + " - Hollow " + std::to_string(w);
  const char* opts[] = {"Play Again", "View Board"};
  popup_.showMessage(title, msg.c_str(), opts, 2, 0, [this](const int idx) {
    if (idx == 0) startNew(vsCpu_, cpuLevel_);
    else requestUpdate();
  });
}

void OthelloActivity::playSquare(const int sq) {
  if (sq < 0 || sq >= othello::kCells) return;
  curRow_ = sq / 8;
  curCol_ = sq % 8;
  if (game_.over) {
    startNew(vsCpu_, cpuLevel_);
    return;
  }
  if (!othello::play(game_, sq)) return;

  // If vs CPU and CPU (White) has consecutive turns due to pass, let CPU complete its turn(s)
  int guard = 0;
  while (vsCpu_ && !game_.over && game_.turn == othello::kWhite && guard < 16) {
    if (!othello::playBot(game_, cpuLevel_)) break;
    ++guard;
  }

  saveGameState();
  if (game_.over) showEndPopup();
  requestUpdate();
}

void OthelloActivity::handleGameTap(const int tx, const int ty) {
  const int tb = hitTestGameToolbar(renderer, tx, ty, 3);
  if (tb >= 0) {
    haptic_feedback::touchAction();
    if (tb == 0) startNew(!vsCpu_, cpuLevel_);
    else if (tb == 1) startNew(vsCpu_, (cpuLevel_ + 1) % 3);
    else if (tb == 2) startNew(vsCpu_, cpuLevel_);
    return;
  }

  const Geom g = geom(computeGameCanvas(renderer));
  const int sz = g.cell * 8;
  if (tx >= g.x && tx < g.x + sz && ty >= g.y && ty < g.y + sz) {
    const int c = (tx - g.x) / g.cell;
    const int r = (ty - g.y) / g.cell;
    haptic_feedback::touchAction();
    playSquare(r * 8 + c);
  }
}

void OthelloActivity::handleGameButtons() {
  if (mappedInput.wasPressed(MappedInputManager::Button::Left)) {
    curCol_ = (curCol_ + 7) % 8;
    requestUpdate();
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Right)) {
    curCol_ = (curCol_ + 1) % 8;
    requestUpdate();
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Up)) {
    curRow_ = (curRow_ + 7) % 8;
    requestUpdate();
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Down)) {
    curRow_ = (curRow_ + 1) % 8;
    requestUpdate();
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    playSquare(curRow_ * 8 + curCol_);
  }
}

void OthelloActivity::openGameMenu() {
  const char* opts[] = {"New Game (2 Players)", "New Game (vs CPU Easy)", "New Game (vs CPU Normal)",
                        "New Game (vs CPU Hard)", "Full Refresh", "Back to Games"};
  popup_.show("Othello", opts, 6, vsCpu_ ? (1 + cpuLevel_) : 0, [this](const int idx) {
    if (idx == 0) startNew(false, cpuLevel_);
    else if (idx >= 1 && idx <= 3) startNew(true, idx - 1);
    else if (idx == 4) requestCleanRefresh(true);
    else if (idx == 5) finish();
  });
  requestUpdate();
}

void OthelloActivity::renderGameBody(const Rect& canvas) {
  std::string banner;
  if (game_.over) {
    banner = "GAME OVER  |  Tap board or New";
  } else {
    banner = (game_.turn == othello::kBlack) ? "Solid (Black) to move" : "Hollow (White) to move";
    if (game_.passed) banner += "  [Opponent passed!]";
  }
  drawCenteredTextInRect(renderer, Rect{canvas.x, canvas.y, canvas.width, 26}, SMALL_FONT_ID, banner.c_str(), true,
                         EpdFontFamily::BOLD);

  const Geom g = geom(canvas);
  const int sz = g.cell * 8;
  const int radius = std::max(8, g.cell / 2 - 5);

  for (int r = 0; r < 8; ++r) {
    for (int c = 0; c < 8; ++c) {
      const int x = g.x + c * g.cell;
      const int y = g.y + r * g.cell;
      const int sq = r * 8 + c;
      renderer.fillRect(x, y, g.cell, g.cell, false);
      renderer.drawRect(x, y, g.cell, g.cell, true);

      const uint8_t v = game_.board[sq];
      const int cx = x + g.cell / 2;
      const int cy = y + g.cell / 2;
      if (v == othello::kBlack) {
        drawCircleFilled(renderer, cx, cy, radius, true);
      } else if (v == othello::kWhite) {
        drawCircleOutline(renderer, cx, cy, radius, 3, true);
      } else if (!game_.over && othello::flips(game_, sq, game_.turn) > 0) {
        // Subtle dot marking every legal placement
        drawCircleFilled(renderer, cx, cy, 4, true);
      }

      if (sq == game_.lastMove) {
        drawCircleFilled(renderer, cx, cy, 3, v == othello::kWhite);
      }
      if (r == curRow_ && c == curCol_) {
        drawThickFocusRect(renderer, x + 1, y + 1, g.cell - 2, g.cell - 2, 3, true);
      }
    }
  }
  renderer.drawRect(g.x, g.y, sz, sz, 2, true);

  const char* lvlName = (cpuLevel_ == 0) ? "CPU: Easy" : (cpuLevel_ == 1 ? "CPU: Mid" : "CPU: Hard");
  const ToolbarButton bar[3] = {
      {vsCpu_ ? "Mode: CPU" : "Mode: 2P", false, true},
      {vsCpu_ ? lvlName : "2 Players", false, vsCpu_},
      {"New", false, true},
  };
  drawGameToolbar(renderer, bar, 3);
}

}  // namespace games
