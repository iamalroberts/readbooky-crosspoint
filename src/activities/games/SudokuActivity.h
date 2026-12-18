#pragma once

#include <memory>

#include "GameUiHelpers.h"
#include "games/SudokuGame.h"

namespace games {

class SudokuActivity final : public GameActivityBase {
 public:
  SudokuActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

 protected:
  const char* gameTitle() const override { return "Sudoku"; }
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
  struct Layout {
    int gridX = 0;
    int gridY = 0;
    int cell = 44;
    int padY = 0;
    int padH = 92;
  };
  Layout layout(const Rect& canvas) const;
  void startNewPuzzle(sudoku::Level level, bool trySdPack);
  void applyDigit(int digit);
  void clearSelectedCell();
  void applyHint();
  void openDifficultyMenu();

  std::unique_ptr<sudoku::Game> game_;
  int selectedCell_ = 0;
  bool notesMode_ = false;
  std::string notice_;
};

}  // namespace games
