#pragma once

#include <memory>

#include "GameUiHelpers.h"
#include "games/SolitaireCore.h"

namespace games {

class SolitaireActivity final : public GameActivityBase {
 public:
  SolitaireActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

 protected:
  const char* gameTitle() const override { return "Solitaire"; }
  std::string statusLine() const override;
  void onGameEnter() override;
  void onGameExit() override;
  void saveGameState() override;
  void handleGameTap(int tx, int ty) override;
  void handleGameButtons() override;
  void openGameMenu() override;
  void renderGameBody(const Rect& canvas) override;

 private:
  struct Layout {
    int colX[7]{};
    int cardW = 58;
    int cardH = 82;
    int topY = 0;
    int tabY = 0;
  };
  Layout layout(const Rect& canvas) const;
  int tableauCardY(const Layout& l, int tabIdx, int cardIdx, int availH) const;
  void drawCardFace(const Rect& r, uint8_t card, bool selected, bool showCenterSuit) const;
  void drawCardBack(const Rect& r, const char* centerText = nullptr) const;
  void activatePile(int pileIdx, int cardIdx);
  void startNewDeal(bool drawThree);
  void checkWinAndNotify();

  std::unique_ptr<solitaire::Game> game_;
  int selectedPile_ = -1;
  int selectedCount_ = 0;
  int cursorPile_ = 0;  // 0=stock, 1=waste, 2..5=foundations, 6..12=tableau
};

}  // namespace games
