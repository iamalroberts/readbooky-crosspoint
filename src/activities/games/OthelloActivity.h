#pragma once

#include "GameUiHelpers.h"
#include "games/OthelloCore.h"

namespace games {

class OthelloActivity final : public GameActivityBase {
 public:
  OthelloActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

 protected:
  const char* gameTitle() const override { return "Othello"; }
  std::string statusLine() const override;
  void onGameEnter() override;
  void saveGameState() override;
  void handleGameTap(int tx, int ty) override;
  void handleGameButtons() override;
  void openGameMenu() override;
  void renderGameBody(const Rect& canvas) override;

 private:
  struct Geom {
    int x = 0;
    int y = 0;
    int cell = 50;
  };
  Geom geom(const Rect& canvas) const;
  void playSquare(int sq);
  void startNew(bool vsCpu, int level);
  void showEndPopup();

  othello::Game game_{};
  bool vsCpu_ = false;
  int cpuLevel_ = 1;
  int curRow_ = 2;
  int curCol_ = 3;
};

}  // namespace games
