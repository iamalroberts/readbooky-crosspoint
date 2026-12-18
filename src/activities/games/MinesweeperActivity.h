#pragma once

#include "GameUiHelpers.h"
#include "games/MinesweeperCore.h"

namespace games {

class MinesweeperActivity final : public GameActivityBase {
 public:
  MinesweeperActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

 protected:
  const char* gameTitle() const override { return "Minesweeper"; }
  std::string statusLine() const override;
  void onGameEnter() override;
  void saveGameState() override;
  void handleGameTap(int tx, int ty) override;
  bool handleGameLongPress(int tx, int ty) override;
  void handleGameButtons() override;
  void openGameMenu() override;
  void renderGameBody(const Rect& canvas) override;

 private:
  struct GridGeom {
    int x = 0;
    int y = 0;
    int cell = 40;
  };
  GridGeom gridGeom(const Rect& canvas) const;
  bool hitCell(int tx, int ty, int& colOut, int& rowOut) const;
  void applyCellAction(int col, int row, bool forceFlag);
  void startNewGame(minesweeper::Difficulty diff);
  void openDifficultyMenu();

  minesweeper::Game game_{};
  bool flagMode_ = false;
  int curCol_ = 3;
  int curRow_ = 4;
};

}  // namespace games
