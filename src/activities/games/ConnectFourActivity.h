#pragma once

#include "GameUiHelpers.h"
#include "games/ConnectFourCore.h"

namespace games {

class ConnectFourActivity final : public GameActivityBase {
 public:
  ConnectFourActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

 protected:
  const char* gameTitle() const override { return "Connect Four"; }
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
    int cell = 56;
  };
  Geom geom(const Rect& canvas) const;
  void playColumn(int col);
  void startNew(bool vsCpu);
  void showEndPopup();

  connectfour::Game game_{};
  bool vsCpu_ = false;
  int selectedCol_ = 3;
};

}  // namespace games
