#pragma once

#include <memory>
#include <string>

#include "GameUiHelpers.h"
#include "games/ChessCore.h"
#include "games/ChessEngine.h"

namespace games {

class ChessActivity final : public GameActivityBase {
 public:
  ChessActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

 protected:
  const char* gameTitle() const override { return "Chess"; }
  std::string statusLine() const override;
  void onGameEnter() override;
  void onGameExit() override;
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
  void regenerateMoves();
  void tapSquare(int sq);
  void executeMove(const chess::Move& m);
  void maybePlayCpuTurn();
  void startNew(bool vsCpu);
  void drawPieceOnSquare(int sq, const Rect& r, bool darkSquare) const;

  chess::Position pos_{};
  // Heap-owned buffers so ~1 KB MoveList and ~5 KB SearchBuffers NEVER sit on the task stack!
  std::unique_ptr<chess::MoveList> legalMoves_;
  std::unique_ptr<chess::SearchBuffers> searchBuffers_;

  bool vsCpu_ = false;
  int selectedSq_ = -1;
  int lastFrom_ = -1;
  int lastTo_ = -1;
  int curRank_ = 1;  // 0..7 (rank 1..8)
  int curFile_ = 4;  // 0..7 (a..h)
  std::string lastSan_;
};

}  // namespace games
