#pragma once

#include "GameUiHelpers.h"
#include "games/CheckersCore.h"

namespace games {

class CheckersActivity final : public GameActivityBase {
 public:
  CheckersActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

 protected:
  const char* gameTitle() const override { return "Checkers"; }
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
  void refreshLegalMoves();
  void tapSquare(int sq);
  void startNew(bool vsCpu);
  void showEndPopup();

  checkers::Game game_{};
  checkers::Move legal_[checkers::kMaxMoves]{};
  int legalCount_ = 0;
  bool mustCapture_ = false;
  bool vsCpu_ = false;
  int selectedSq_ = -1;
  int curRow_ = 5;
  int curCol_ = 2;
};

}  // namespace games
