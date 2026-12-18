#include "GameUiHelpers.h"

#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>

#include <algorithm>
#include <cstring>

#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "fontIds.h"

namespace games {

namespace {
constexpr int kHeaderHeight = 46;
constexpr int kToolbarHeight = 52;
constexpr int kBackBtnWidth = 84;
constexpr int kMenuBtnWidth = 84;
}  // namespace

bool rectContains(const Rect& r, const int x, const int y) {
  return x >= r.x && x < (r.x + r.width) && y >= r.y && y < (r.y + r.height);
}

GameHeaderLayout computeGameHeader(const GfxRenderer& renderer) {
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, false, false);
  GameHeaderLayout out;
  out.bar = Rect{safe.x, safe.y, safe.width, kHeaderHeight};
  out.backRect = Rect{safe.x + 6, safe.y + 4, kBackBtnWidth, kHeaderHeight - 8};
  out.menuRect = Rect{safe.x + safe.width - kMenuBtnWidth - 6, safe.y + 4, kMenuBtnWidth, kHeaderHeight - 8};
  return out;
}

void drawGameHeader(const GfxRenderer& renderer, const char* title, const char* statusText) {
  const GameHeaderLayout h = computeGameHeader(renderer);
  renderer.fillRect(h.bar.x, h.bar.y, h.bar.width, h.bar.height, false);
  renderer.drawLine(h.bar.x, h.bar.y + h.bar.height - 1, h.bar.x + h.bar.width - 1, h.bar.y + h.bar.height - 1, 2,
                    true);

  // [< Back] button
  renderer.drawRoundedRect(h.backRect.x, h.backRect.y, h.backRect.width, h.backRect.height, 1, 6, true);
  drawCenteredTextInRect(renderer, h.backRect, SMALL_FONT_ID, "< Back", true, EpdFontFamily::BOLD);

  // [Menu] button
  renderer.drawRoundedRect(h.menuRect.x, h.menuRect.y, h.menuRect.width, h.menuRect.height, 1, 6, true);
  drawCenteredTextInRect(renderer, h.menuRect, SMALL_FONT_ID, "Menu", true, EpdFontFamily::BOLD);

  // Center title + optional compact status line
  const Rect mid{h.backRect.x + h.backRect.width + 6, h.bar.y + 2,
                 std::max(10, h.menuRect.x - (h.backRect.x + h.backRect.width) - 12), h.bar.height - 5};
  if (statusText && statusText[0] != '\0') {
    const Rect topHalf{mid.x, mid.y, mid.width, mid.height / 2 + 2};
    const Rect botHalf{mid.x, mid.y + mid.height / 2, mid.width, mid.height - mid.height / 2};
    drawCenteredTextInRect(renderer, topHalf, UI_10_FONT_ID, title ? title : "", true, EpdFontFamily::BOLD);
    drawCenteredTextInRect(renderer, botHalf, SMALL_FONT_ID, statusText, true, EpdFontFamily::REGULAR);
  } else {
    drawCenteredTextInRect(renderer, mid, UI_12_FONT_ID, title ? title : "", true, EpdFontFamily::BOLD);
  }
}

Rect computeGameToolbar(const GfxRenderer& renderer) {
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, false, false);
  return Rect{safe.x, safe.y + safe.height - kToolbarHeight, safe.width, kToolbarHeight};
}

Rect computeGameCanvas(const GfxRenderer& renderer) {
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, false, false);
  const int top = safe.y + kHeaderHeight + 4;
  const int bottom = safe.y + safe.height - kToolbarHeight - 4;
  return Rect{safe.x + 8, top, std::max(40, safe.width - 16), std::max(40, bottom - top)};
}

void drawGameToolbar(const GfxRenderer& renderer, const ToolbarButton* buttons, const int count) {
  if (!buttons || count <= 0) return;
  const Rect bar = computeGameToolbar(renderer);
  renderer.fillRect(bar.x, bar.y, bar.width, bar.height, false);
  renderer.drawLine(bar.x, bar.y, bar.x + bar.width - 1, bar.y, 1, true);

  const int gap = 8;
  const int sidePad = 8;
  const int usableW = std::max(40, bar.width - sidePad * 2 - gap * (count - 1));
  const int btnW = usableW / count;
  const int btnH = bar.height - 12;
  const int btnY = bar.y + 6;

  for (int i = 0; i < count; ++i) {
    const int btnX = bar.x + sidePad + i * (btnW + gap);
    const Rect r{btnX, btnY, btnW, btnH};
    if (buttons[i].active) {
      renderer.fillRoundedRect(r.x, r.y, r.width, r.height, 6, Color::Black);
      drawCenteredTextInRect(renderer, r, SMALL_FONT_ID, buttons[i].label, false, EpdFontFamily::BOLD);
    } else if (!buttons[i].enabled) {
      renderer.fillRectDither(r.x + 2, r.y + 2, r.width - 4, r.height - 4, Color::LightGray);
      renderer.drawRoundedRect(r.x, r.y, r.width, r.height, 1, 6, true);
      drawCenteredTextInRect(renderer, r, SMALL_FONT_ID, buttons[i].label, true, EpdFontFamily::REGULAR);
    } else {
      renderer.drawRoundedRect(r.x, r.y, r.width, r.height, 2, 6, true);
      drawCenteredTextInRect(renderer, r, SMALL_FONT_ID, buttons[i].label, true, EpdFontFamily::BOLD);
    }
  }
}

int hitTestGameToolbar(const GfxRenderer& renderer, const int tx, const int ty, const int count) {
  if (count <= 0) return -1;
  const Rect bar = computeGameToolbar(renderer);
  if (!rectContains(bar, tx, ty)) return -1;
  const int gap = 8;
  const int sidePad = 8;
  const int usableW = std::max(40, bar.width - sidePad * 2 - gap * (count - 1));
  const int btnW = usableW / count;
  for (int i = 0; i < count; ++i) {
    const int btnX = bar.x + sidePad + i * (btnW + gap);
    if (tx >= btnX && tx < btnX + btnW) return i;
  }
  return -1;
}

void drawCenteredTextInRect(const GfxRenderer& renderer, const Rect& r, const int fontId, const char* text,
                            const bool black, const EpdFontFamily::Style style) {
  if (!text || text[0] == '\0') return;
  const std::string fit = renderer.truncatedText(fontId, text, std::max(8, r.width - 4), style);
  const int tw = renderer.getTextWidth(fontId, fit.c_str(), style);
  const int th = renderer.getLineHeight(fontId);
  const int x = r.x + std::max(0, (r.width - tw) / 2);
  const int y = r.y + std::max(0, (r.height - th) / 2);
  renderer.drawText(fontId, x, y, fit.c_str(), black, style);
}

void drawThickFocusRect(const GfxRenderer& renderer, const int x, const int y, const int w, const int h,
                        const int thickness, const bool black) {
  for (int t = 0; t < thickness; ++t) {
    if (w - 2 * t <= 0 || h - 2 * t <= 0) break;
    renderer.drawRect(x + t, y + t, w - 2 * t, h - 2 * t, black);
  }
}

void drawMonoBitmap1Bit(const GfxRenderer& renderer, const uint8_t* bits, const int dstX, const int dstY, const int w,
                        const int h, const bool bitSetIsInk, const bool invertInk) {
  if (!bits || w <= 0 || h <= 0) return;
  const int rowBytes = (w + 7) / 8;
  for (int row = 0; row < h; ++row) {
    const uint8_t* rowPtr = bits + row * rowBytes;
    for (int col = 0; col < w; ++col) {
      const bool bit = ((rowPtr[col >> 3] >> (7 - (col & 7))) & 1U) != 0;
      const bool isInk = bitSetIsInk ? bit : !bit;
      if (isInk) {
        renderer.drawPixel(dstX + col, dstY + row, !invertInk);
      }
    }
  }
}

void drawCircleFilled(const GfxRenderer& renderer, const int cx, const int cy, const int radius, const bool black) {
  if (radius <= 0) return;
  const int r2 = radius * radius;
  for (int dy = -radius; dy <= radius; ++dy) {
    const int rem = r2 - dy * dy;
    int dx = 0;
    while ((dx + 1) * (dx + 1) <= rem) ++dx;
    renderer.fillRect(cx - dx, cy + dy, dx * 2 + 1, 1, black);
  }
}

void drawCircleOutline(const GfxRenderer& renderer, const int cx, const int cy, const int radius, const int thickness,
                       const bool black) {
  if (radius <= 0) return;
  const int outer2 = radius * radius;
  const int innerR = std::max(0, radius - thickness);
  const int inner2 = innerR * innerR;
  for (int dy = -radius; dy <= radius; ++dy) {
    for (int dx = -radius; dx <= radius; ++dx) {
      const int d2 = dx * dx + dy * dy;
      if (d2 <= outer2 && d2 >= inner2) {
        renderer.drawPixel(cx + dx, cy + dy, black);
      }
    }
  }
}

GameActivityBase::GameActivityBase(std::string name, const char* gameId, GfxRenderer& renderer,
                                   MappedInputManager& mappedInput)
    : Activity(std::move(name), renderer, mappedInput), gameId_(gameId) {}

void GameActivityBase::onEnter() {
  Activity::onEnter();
  if (auto* fcm = renderer.getFontCacheManager()) {
    fcm->releaseSdFontCaches();
  }
  enterHeap_ = captureGameHeap();
  logGameHeap(gameId_, "enter", enterHeap_);
  refreshPolicy_.forceCleanNext(false);
  onGameEnter();
  requestUpdate();
}

void GameActivityBase::onExit() {
  saveGameState();
  onGameExit();
  const GameHeapSnapshot exitHeap = captureGameHeap();
  logGameHeap(gameId_, "exit", exitHeap);
  Activity::onExit();
}

void GameActivityBase::loop() {
  if (popup_.handleInput(mappedInput, [this] { requestUpdate(); })) {
    return;
  }

  // Left-edge swipe back or hardware Back exits cleanly (saving in onExit()).
  if (mappedInput.wasBackGesture() || mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }

  // Long press support (e.g. flagging in Minesweeper, marking in Picross, notes in Sudoku).
  int lx = 0, ly = 0;
  if (mappedInput.wasScreenLongPress(lx, ly)) {
    if (handleGameLongPress(lx, ly)) {
      haptic_feedback::touchAction();
      return;
    }
  }

  // Swipe gestures (e.g. 2048 directional slides).
  const auto swipe = mappedInput.wasSwipe();
  if (swipe != MappedInputManager::SwipeDir::None) {
    if (handleGameSwipe(swipe)) {
      haptic_feedback::touchAction();
      return;
    }
  }

  // Tap routing: header Back / Menu first, then game body + toolbar.
  int tx = 0, ty = 0;
  if (mappedInput.wasScreenTapped(tx, ty)) {
    const GameHeaderLayout h = computeGameHeader(renderer);
    if (rectContains(h.backRect, tx, ty)) {
      haptic_feedback::touchAction();
      finish();
      return;
    }
    if (rectContains(h.menuRect, tx, ty)) {
      haptic_feedback::touchAction();
      openGameMenu();
      return;
    }
    handleGameTap(tx, ty);
    return;
  }

  handleGameButtons();
}

void GameActivityBase::render(RenderLock&&) {
  if (popup_.processRender(renderer, mappedInput)) {
    return;
  }

  renderer.clearScreen();
  const std::string st = statusLine();
  drawGameHeader(renderer, gameTitle(), st.empty() ? nullptr : st.c_str());
  renderGameBody(computeGameCanvas(renderer));
  renderer.displayBuffer(refreshPolicy_.nextMode());
}

}  // namespace games
