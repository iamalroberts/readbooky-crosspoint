#pragma once

#include <vector>

#include "GameUiHelpers.h"
#include "games/PicrossCore.h"

namespace games {

class PicrossActivity final : public GameActivityBase {
 public:
  PicrossActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

 protected:
  const char* gameTitle() const override { return "Picross"; }
  std::string statusLine() const override;
  void onGameEnter() override;
  void onGameExit() override;
  void saveGameState() override;
  void handleGameTap(int tx, int ty) override;
  bool handleGameLongPress(int tx, int ty) override;
  void handleGameButtons() override;
  void openGameMenu() override;
  void renderGameBody(const Rect& canvas) override;

 private:
  struct Geom {
    int clueLeftW = 84;
    int clueTopH = 84;
    int gridX = 0;
    int gridY = 0;
    int cell = 32;
  };
  Geom geom(const Rect& canvas) const;
  bool hitCell(int tx, int ty, int& rowOut, int& colOut) const;
  void applyCell(int row, int col, bool forceMark);
  void openPuzzlePicker();
  void openPuzzleListForSize(int targetSize);

  picross::Board board_;
  picross::Progress progress_{};
  std::vector<picross::CustomPuzzle> sdPuzzles_;
  bool markMode_ = false;
  int curRow_ = 0;
  int curCol_ = 0;
};

}  // namespace games
