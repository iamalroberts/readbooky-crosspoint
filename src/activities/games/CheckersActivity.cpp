#include "CheckersActivity.h"

#include <GfxRenderer.h>

#include <algorithm>

#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "fontIds.h"
#include "games/BoardGameSaves.h"
#include "games/CheckersBrain.h"

namespace games {

CheckersActivity::CheckersActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : GameActivityBase("Checkers", "checkers", renderer, mappedInput) {}

std::string CheckersActivity::statusLine() const {
  const auto out = checkers::outcome(game_);
  if (out == checkers::Outcome::LightWins) return "Hollow (P1) Wins!";
  if (out == checkers::Outcome::DarkWins) return vsCpu_ ? "CPU (Solid) Wins!" : "Solid (P2) Wins!";
  if (out == checkers::Outcome::Draw) return "Draw (40-move rule)";
  return std::string(vsCpu_ ? "vs CPU" : "2P") + " | " +
         (game_.turn == checkers::kLight ? "Hollow's turn" : (vsCpu_ ? "CPU turn" : "Solid's turn"));
}

void CheckersActivity::refreshLegalMoves() {
  legalCount_ = checkers::moves(game_, legal_);
  mustCapture_ = (legalCount_ > 0 && legal_[0].taken != 0);
}

void CheckersActivity::onGameEnter() {
  std::string raw;
  if (loadGameJson(gameId_, raw)) {
    if (checkersFromJson(raw, game_, vsCpu_)) {
      selectedSq_ = -1;
      refreshLegalMoves();
      return;
    }
    quarantineCorruptGameSave(gameId_);
  }
  checkers::start(game_);
  vsCpu_ = false;
  selectedSq_ = -1;
  refreshLegalMoves();
}

void CheckersActivity::saveGameState() { saveGameJson(gameId_, checkersToJson(game_, vsCpu_)); }

CheckersActivity::Geom CheckersActivity::geom(const Rect& canvas) const {
  const int infoH = 28;
  const int cell = std::max(28, std::min(canvas.width / 8, (canvas.height - infoH - 8) / 8));
  const int sz = cell * 8;
  return Geom{canvas.x + (canvas.width - sz) / 2, canvas.y + infoH + (canvas.height - infoH - sz) / 2, cell};
}

void CheckersActivity::startNew(const bool vsCpu) {
  vsCpu_ = vsCpu;
  checkers::start(game_);
  selectedSq_ = -1;
  curRow_ = 5;
  curCol_ = 2;
  refreshLegalMoves();
  saveGameState();
  requestCleanRefresh(false);
}

void CheckersActivity::showEndPopup() {
  refreshPolicy_.forceCleanNext(false);
  const auto out = checkers::outcome(game_);
  const char* title = "Draw";
  const char* msg = "40 moves without capture or man advance.";
  if (out == checkers::Outcome::LightWins) {
    title = "Hollow Wins!";
    msg = vsCpu_ ? "You won the game!" : "Player 1 (Hollow) wins!";
  } else if (out == checkers::Outcome::DarkWins) {
    title = vsCpu_ ? "CPU Wins!" : "Solid Wins!";
    msg = vsCpu_ ? "CPU won the game." : "Player 2 (Solid) wins!";
  }
  const char* opts[] = {"Play Again", "View Board"};
  popup_.showMessage(title, msg, opts, 2, 0, [this](const int idx) {
    if (idx == 0) startNew(vsCpu_);
    else requestUpdate();
  });
}

void CheckersActivity::tapSquare(const int sq) {
  if (sq < 0 || sq >= checkers::kCells) return;
  curRow_ = sq / 8;
  curCol_ = sq % 8;
  if (checkers::outcome(game_) != checkers::Outcome::Running) {
    startNew(vsCpu_);
    return;
  }

  // Check if tapping a destination for the currently selected piece
  if (selectedSq_ >= 0) {
    for (int i = 0; i < legalCount_; ++i) {
      if (legal_[i].from == selectedSq_ && legal_[i].to == sq) {
        checkers::play(game_, legal_[i]);
        selectedSq_ = -1;
        refreshLegalMoves();
        if (vsCpu_ && checkers::outcome(game_) == checkers::Outcome::Running &&
            game_.turn == checkers::kDarkSeat) {
          checkers::Move cpuMove{};
          if (checkers::chooseMove(game_, cpuMove)) {
            checkers::play(game_, cpuMove);
            refreshLegalMoves();
          }
        }
        saveGameState();
        if (checkers::outcome(game_) != checkers::Outcome::Running) showEndPopup();
        requestUpdate();
        return;
      }
    }
  }

  // Otherwise select a piece that has at least one legal move
  for (int i = 0; i < legalCount_; ++i) {
    if (legal_[i].from == sq) {
      selectedSq_ = (selectedSq_ == sq) ? -1 : sq;
      requestUpdate();
      return;
    }
  }

  if (selectedSq_ != -1) {
    selectedSq_ = -1;
    requestUpdate();
  }
}

void CheckersActivity::handleGameTap(const int tx, const int ty) {
  const int tb = hitTestGameToolbar(renderer, tx, ty, 3);
  if (tb >= 0) {
    haptic_feedback::touchAction();
    if (tb == 0) startNew(!vsCpu_);
    else if (tb == 1) {
      selectedSq_ = -1;
      requestUpdate();
    } else if (tb == 2) {
      startNew(vsCpu_);
    }
    return;
  }

  const Geom g = geom(computeGameCanvas(renderer));
  const int sz = g.cell * 8;
  if (tx >= g.x && tx < g.x + sz && ty >= g.y && ty < g.y + sz) {
    const int c = (tx - g.x) / g.cell;
    const int r = (ty - g.y) / g.cell;
    haptic_feedback::touchAction();
    tapSquare(checkers::indexOf(c, r));
  }
}

void CheckersActivity::handleGameButtons() {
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
    tapSquare(checkers::indexOf(curCol_, curRow_));
  }
}

void CheckersActivity::openGameMenu() {
  const char* opts[] = {"New Game (2 Players)", "New Game (vs CPU)", "Full Refresh", "Back to Games"};
  popup_.show("Checkers (English Draughts)", opts, 4, vsCpu_ ? 1 : 0, [this](const int idx) {
    if (idx == 0) startNew(false);
    else if (idx == 1) startNew(true);
    else if (idx == 2) requestCleanRefresh(true);
    else if (idx == 3) finish();
  });
  requestUpdate();
}

void CheckersActivity::renderGameBody(const Rect& canvas) {
  std::string banner = mustCapture_ ? "Mandatory capture! Select jumping piece"
                                    : (selectedSq_ >= 0 ? "Tap highlighted square to move" : "Tap piece to select");
  if (checkers::outcome(game_) != checkers::Outcome::Running) banner = "GAME OVER  |  Tap New";
  drawCenteredTextInRect(renderer, Rect{canvas.x, canvas.y, canvas.width, 24}, SMALL_FONT_ID, banner.c_str(), true,
                         mustCapture_ ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);

  const Geom g = geom(canvas);
  const int sz = g.cell * 8;
  const int radius = std::max(8, g.cell / 2 - 6);

  for (int r = 0; r < 8; ++r) {
    for (int c = 0; c < 8; ++c) {
      const int x = g.x + c * g.cell;
      const int y = g.y + r * g.cell;
      const int sq = checkers::indexOf(c, r);
      const bool darkSq = checkers::playable(c, r);

      if (darkSq) {
        renderer.fillRectDither(x, y, g.cell, g.cell, Color::LightGray);
      } else {
        renderer.fillRect(x, y, g.cell, g.cell, false);
      }
      renderer.drawRect(x, y, g.cell, g.cell, true);

      // Highlight legal destinations for selected piece
      bool isTarget = false;
      if (selectedSq_ >= 0) {
        for (int i = 0; i < legalCount_; ++i) {
          if (legal_[i].from == selectedSq_ && legal_[i].to == sq) {
            isTarget = true;
            break;
          }
        }
      }

      const int cx = x + g.cell / 2;
      const int cy = y + g.cell / 2;

      if (isTarget) {
        drawCircleFilled(renderer, cx, cy, 8, false);
        drawCircleOutline(renderer, cx, cy, 8, 3, true);
      }

      if (checkers::occupied(game_, sq)) {
        const bool isDarkPiece = checkers::isDark(game_, sq);
        const bool king = checkers::isKing(game_, sq);
        if (isDarkPiece) {
          drawCircleFilled(renderer, cx, cy, radius, true);
          drawCircleOutline(renderer, cx, cy, radius - 3, 1, false);
          if (king) {
            drawCenteredTextInRect(renderer, Rect{x, y, g.cell, g.cell}, UI_10_FONT_ID, "K", false,
                                   EpdFontFamily::BOLD);
          }
        } else {
          drawCircleFilled(renderer, cx, cy, radius, false);
          drawCircleOutline(renderer, cx, cy, radius, 3, true);
          if (king) {
            drawCenteredTextInRect(renderer, Rect{x, y, g.cell, g.cell}, UI_10_FONT_ID, "K", true,
                                   EpdFontFamily::BOLD);
          }
        }
      }

      if (sq == selectedSq_) {
        drawThickFocusRect(renderer, x + 1, y + 1, g.cell - 2, g.cell - 2, 4, true);
      } else if (r == curRow_ && c == curCol_) {
        drawThickFocusRect(renderer, x + 2, y + 2, g.cell - 4, g.cell - 4, 2, true);
      }
    }
  }
  renderer.drawRect(g.x, g.y, sz, sz, 2, true);

  const ToolbarButton bar[3] = {
      {vsCpu_ ? "Mode: CPU" : "Mode: 2P", false, true},
      {"Deselect", false, selectedSq_ >= 0},
      {"New", false, true},
  };
  drawGameToolbar(renderer, bar, 3);
}

}  // namespace games
