#include "Game2048Activity.h"

#include <GfxRenderer.h>

#include <algorithm>
#include <cstdio>

#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "fontIds.h"

namespace games {

Game2048Activity::Game2048Activity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : GameActivityBase("Game2048", "2048", renderer, mappedInput) {}

std::string Game2048Activity::statusLine() const {
  return "Score " + std::to_string(state_.score) + " | Best " + std::to_string(state_.bestScore);
}

void Game2048Activity::onGameEnter() {
  std::string raw;
  if (loadGameJson(gameId_, raw)) {
    if (game2048::fromJson(raw, state_)) return;
    quarantineCorruptGameSave(gameId_);
  }
  game2048::start(state_, nextHardwareSeed());
}

void Game2048Activity::saveGameState() { saveGameJson(gameId_, game2048::toJson(state_)); }

void Game2048Activity::confirmNewGame() {
  if (state_.moves == 0) {
    game2048::restartKeepingBest(state_, nextHardwareSeed());
    saveGameState();
    requestCleanRefresh(false);
    return;
  }
  const char* opts[] = {"New Game", "Cancel"};
  popup_.showMessage("New 2048 Game?", "Current board will be replaced. Your best score is kept.", opts, 2, 1,
                     [this](const int idx) {
                       if (idx == 0) {
                         game2048::restartKeepingBest(state_, nextHardwareSeed());
                         saveGameState();
                         refreshPolicy_.forceCleanNext(false);
                       }
                       requestUpdate();
                     });
  requestUpdate();
}

void Game2048Activity::applyDirection(const game2048::Direction dir) {
  const bool wasWon = state_.won2048;
  if (!game2048::move(state_, dir)) return;
  saveGameState();

  if (!wasWon && state_.won2048 && !state_.continuedAfterWin) {
    const char* opts[] = {"Keep Playing", "New Game"};
    const std::string winMsg = "Score: " + std::to_string(state_.score) + " - Continue or start fresh?";
    popup_.showMessage("You Reached 2048!", winMsg.c_str(), opts, 2, 0, [this](const int idx) {
                         if (idx == 0) {
                           state_.continuedAfterWin = true;
                           saveGameState();
                         } else if (idx == 1) {
                           game2048::restartKeepingBest(state_, nextHardwareSeed());
                           saveGameState();
                           refreshPolicy_.forceCleanNext(false);
                         }
                         requestUpdate();
                       });
  } else if (!game2048::canMove(state_)) {
    const char* opts[] = {"New Game", "View Board"};
    const std::string msg =
        "No moves left. Final score: " + std::to_string(state_.score) + " (Best: " + std::to_string(state_.bestScore) +
        ").";
    popup_.showMessage("Game Over", msg.c_str(), opts, 2, 0, [this](const int idx) {
      if (idx == 0) {
        game2048::restartKeepingBest(state_, nextHardwareSeed());
        saveGameState();
        refreshPolicy_.forceCleanNext(false);
      }
      requestUpdate();
    });
  }
  requestUpdate();
}

bool Game2048Activity::handleGameSwipe(const MappedInputManager::SwipeDir dir) {
  switch (dir) {
    case MappedInputManager::SwipeDir::Left:
      applyDirection(game2048::Direction::Left);
      return true;
    case MappedInputManager::SwipeDir::Right:
      applyDirection(game2048::Direction::Right);
      return true;
    case MappedInputManager::SwipeDir::Up:
      applyDirection(game2048::Direction::Up);
      return true;
    case MappedInputManager::SwipeDir::Down:
      applyDirection(game2048::Direction::Down);
      return true;
    default:
      return false;
  }
}

void Game2048Activity::handleGameTap(const int tx, const int ty) {
  const int btn = hitTestGameToolbar(renderer, tx, ty, 4);
  if (btn >= 0) {
    haptic_feedback::touchAction();
    if (btn == 0) applyDirection(game2048::Direction::Left);
    else if (btn == 1) applyDirection(game2048::Direction::Up);
    else if (btn == 2) applyDirection(game2048::Direction::Down);
    else if (btn == 3) applyDirection(game2048::Direction::Right);
  }
}

void Game2048Activity::handleGameButtons() {
  if (mappedInput.wasPressed(MappedInputManager::Button::Left)) {
    applyDirection(game2048::Direction::Left);
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Right)) {
    applyDirection(game2048::Direction::Right);
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Up)) {
    applyDirection(game2048::Direction::Up);
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Down)) {
    applyDirection(game2048::Direction::Down);
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    openGameMenu();
  }
}

void Game2048Activity::openGameMenu() {
  const char* opts[] = {"New Game", "Full Refresh", "Back to Games"};
  popup_.show("2048", opts, 3, 0, [this](const int idx) {
    if (idx == 0) {
      confirmNewGame();
    } else if (idx == 1) {
      requestCleanRefresh(true);
    } else if (idx == 2) {
      finish();
    }
  });
  requestUpdate();
}

void Game2048Activity::renderGameBody(const Rect& canvas) {
  const int bannerH = 38;
  const int availW = canvas.width;
  const int availH = std::max(160, canvas.height - bannerH - 16);
  const int boardSize = std::min(availW, availH);
  const int gap = 8;
  const int cellSize = (boardSize - gap * 5) / 4;
  const int actualBoard = cellSize * 4 + gap * 5;
  const int boardX = canvas.x + (canvas.width - actualBoard) / 2;
  const int boardY = canvas.y + bannerH + (availH - actualBoard) / 2;

  // Compact instruction & moves line above board
  std::string info = "Swipe or tap arrows  |  Moves: " + std::to_string(state_.moves);
  if (!game2048::canMove(state_)) info = "GAME OVER  |  Tap Menu for New Game";
  else if (state_.won2048) info = "2048 REACHED!  |  Moves: " + std::to_string(state_.moves);
  drawCenteredTextInRect(renderer, Rect{canvas.x, canvas.y + 4, canvas.width, bannerH - 6}, SMALL_FONT_ID, info.c_str(),
                         true, EpdFontFamily::BOLD);

  // Outer board frame
  renderer.fillRectDither(boardX, boardY, actualBoard, actualBoard, Color::LightGray);
  renderer.drawRoundedRect(boardX, boardY, actualBoard, actualBoard, 2, 8, true);

  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) {
      const int cx = boardX + gap + c * (cellSize + gap);
      const int cy = boardY + gap + r * (cellSize + gap);
      const Rect tile{cx, cy, cellSize, cellSize};
      const uint8_t exp = state_.cells[r * 4 + c];

      if (exp == 0) {
        renderer.fillRoundedRect(cx, cy, cellSize, cellSize, 6, Color::White);
        renderer.drawRoundedRect(cx, cy, cellSize, cellSize, 1, 6, true);
        continue;
      }

      char numBuf[16];
      const uint64_t val = uint64_t{1} << exp;
      snprintf(numBuf, sizeof(numBuf), "%llu", static_cast<unsigned long long>(val));
      const int fontId = (val >= 1000) ? UI_12_FONT_ID : NOTOSANS_18_FONT_ID;

      if (exp >= 7) {
        // 128+: solid black tile with white bold text (double inner border for 1024/2048+)
        renderer.fillRoundedRect(cx, cy, cellSize, cellSize, 6, Color::Black);
        if (exp >= 10) {
          renderer.drawRoundedRect(cx + 4, cy + 4, cellSize - 8, cellSize - 8, 2, 4, false);
        }
        drawCenteredTextInRect(renderer, tile, fontId, numBuf, false, EpdFontFamily::BOLD);
      } else if (exp >= 5) {
        // 32, 64: white interior framed by bold triple border
        renderer.fillRoundedRect(cx, cy, cellSize, cellSize, 6, Color::White);
        renderer.drawRoundedRect(cx, cy, cellSize, cellSize, 3, 6, true);
        renderer.drawRect(cx + 5, cy + 5, cellSize - 10, cellSize - 10, true);
        drawCenteredTextInRect(renderer, tile, fontId, numBuf, true, EpdFontFamily::BOLD);
      } else if (exp >= 3) {
        // 8, 16: dithered border band + crisp white center badge for legibility
        renderer.fillRoundedRect(cx, cy, cellSize, cellSize, 6, Color::LightGray);
        renderer.drawRoundedRect(cx, cy, cellSize, cellSize, 2, 6, true);
        renderer.fillRect(cx + 8, cy + 12, cellSize - 16, cellSize - 24, false);
        drawCenteredTextInRect(renderer, tile, fontId, numBuf, true, EpdFontFamily::BOLD);
      } else {
        // 2, 4: clean white tile, 1px or 2px border
        renderer.fillRoundedRect(cx, cy, cellSize, cellSize, 6, Color::White);
        renderer.drawRoundedRect(cx, cy, cellSize, cellSize, exp == 2 ? 2 : 1, 6, true);
        drawCenteredTextInRect(renderer, tile, fontId, numBuf, true, EpdFontFamily::BOLD);
      }
    }
  }

  const ToolbarButton bar[4] = {{"< Left", false, true}, {"^ Up", false, true}, {"v Down", false, true},
                                {"Right >", false, true}};
  drawGameToolbar(renderer, bar, 4);
}

}  // namespace games
