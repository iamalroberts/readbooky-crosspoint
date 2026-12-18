#pragma once

// Shared e-ink UI primitives & base activity for all offline CrossPoint Games.
// Keeps flash overhead minimal by sharing chrome, refresh scheduling, 1-bit sprite blitting,
// touch toolbar hit-testing, OptionPopup menus, and heap lifecycle hygiene across all 10 games.
// Strictly offline: zero Wi-Fi, BLE, Firebase, or ReadBookY dependencies.

#include <HalDisplay.h>

#include <cstdint>
#include <string>

#include "activities/Activity.h"
#include "components/OptionPopup.h"
#include "components/UITheme.h"
#include "games/GameStorage.h"

namespace games {

// Periodic e-ink ghosting manager: uses FAST_REFRESH for interactive moves and automatically
// promotes every kFullEvery updates (or explicit clean/entry refreshes) to HALF_REFRESH / FULL_REFRESH.
class EinkRefreshPolicy {
 public:
  explicit EinkRefreshPolicy(int halfRefreshInterval = 12) : interval_(halfRefreshInterval) {}

  void forceCleanNext(bool full = false) {
    pendingFull_ = full;
    pendingHalf_ = !full;
  }

  HalDisplay::RefreshMode nextMode() {
    if (pendingFull_) {
      pendingFull_ = false;
      pendingHalf_ = false;
      fastCount_ = 0;
      return HalDisplay::FULL_REFRESH;
    }
    if (pendingHalf_) {
      pendingHalf_ = false;
      fastCount_ = 0;
      return HalDisplay::HALF_REFRESH;
    }
    ++fastCount_;
    if (interval_ > 0 && fastCount_ >= interval_) {
      fastCount_ = 0;
      return HalDisplay::HALF_REFRESH;
    }
    return HalDisplay::FAST_REFRESH;
  }

 private:
  int interval_ = 12;
  int fastCount_ = 0;
  bool pendingHalf_ = true;
  bool pendingFull_ = false;
};

struct ToolbarButton {
  const char* label = "";
  bool active = false;
  bool enabled = true;
};

struct GameHeaderLayout {
  Rect bar;
  Rect backRect;
  Rect menuRect;
};

// Shared monochrome drawing helpers (pure ASCII, high-contrast e-ink).
GameHeaderLayout computeGameHeader(const GfxRenderer& renderer);
void drawGameHeader(const GfxRenderer& renderer, const char* title, const char* statusText = nullptr);
Rect computeGameToolbar(const GfxRenderer& renderer);
void drawGameToolbar(const GfxRenderer& renderer, const ToolbarButton* buttons, int count);
int hitTestGameToolbar(const GfxRenderer& renderer, int tx, int ty, int count);
Rect computeGameCanvas(const GfxRenderer& renderer);

void drawCenteredTextInRect(const GfxRenderer& renderer, const Rect& r, int fontId, const char* text,
                            bool black = true, EpdFontFamily::Style style = EpdFontFamily::REGULAR);
void drawThickFocusRect(const GfxRenderer& renderer, int x, int y, int w, int h, int thickness = 3, bool black = true);
void drawMonoBitmap1Bit(const GfxRenderer& renderer, const uint8_t* bits, int dstX, int dstY, int w, int h,
                        bool bitSetIsInk = true, bool invertInk = false);
void drawCircleFilled(const GfxRenderer& renderer, int cx, int cy, int radius, bool black = true);
void drawCircleOutline(const GfxRenderer& renderer, int cx, int cy, int radius, int thickness = 2, bool black = true);

bool rectContains(const Rect& r, int x, int y);

// Base Activity for every playable game:
// - Releases SD font caches on enter to preserve internal DRAM
// - Logs internal/PSRAM heap on enter & exit for automated leak verification
// - Handles OptionPopup modal menus (New Game, Mode, Refresh, Back to Games)
// - Handles Back button, left-edge swipe back, and header [< Back] / [Menu] taps
class GameActivityBase : public Activity {
 public:
  GameActivityBase(std::string name, const char* gameId, GfxRenderer& renderer, MappedInputManager& mappedInput);
  ~GameActivityBase() override = default;

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 protected:
  virtual const char* gameTitle() const = 0;
  virtual std::string statusLine() const { return ""; }
  virtual void onGameEnter() = 0;
  virtual void onGameExit() {}
  virtual void saveGameState() = 0;
  virtual void handleGameTap(int tx, int ty) = 0;
  virtual bool handleGameLongPress(int tx, int ty) {
    (void)tx;
    (void)ty;
    return false;
  }
  virtual bool handleGameSwipe(MappedInputManager::SwipeDir dir) {
    (void)dir;
    return false;
  }
  virtual void handleGameButtons() = 0;
  virtual void openGameMenu() = 0;
  virtual void renderGameBody(const Rect& canvas) = 0;

  void requestCleanRefresh(bool full = false) {
    refreshPolicy_.forceCleanNext(full);
    requestUpdate();
  }

  void showSimpleMessage(const char* title, const char* msg) {
    const char* opts[] = {"OK"};
    popup_.showMessage(title, msg, opts, 1, 0, [](int) {});
    requestUpdate();
  }

  const char* gameId_;
  OptionPopup popup_;
  EinkRefreshPolicy refreshPolicy_{12};
  GameHeapSnapshot enterHeap_{};
};

}  // namespace games
