#pragma once

#include "GameUiHelpers.h"
#include "games/Game2048Core.h"

namespace games {

class Game2048Activity final : public GameActivityBase {
 public:
  Game2048Activity(GfxRenderer& renderer, MappedInputManager& mappedInput);

 protected:
  const char* gameTitle() const override { return "2048"; }
  std::string statusLine() const override;
  void onGameEnter() override;
  void saveGameState() override;
  void handleGameTap(int tx, int ty) override;
  bool handleGameSwipe(MappedInputManager::SwipeDir dir) override;
  void handleGameButtons() override;
  void openGameMenu() override;
  void renderGameBody(const Rect& canvas) override;

 private:
  void applyDirection(game2048::Direction dir);
  void confirmNewGame();

  game2048::State state_{};
};

}  // namespace games
