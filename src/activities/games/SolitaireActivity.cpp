#include "SolitaireActivity.h"

#include <GfxRenderer.h>
#include <Memory.h>

#include <algorithm>

#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "fontIds.h"
#include "games/BoardGameSaves.h"
#include "games/CardSuits.h"

namespace games {

namespace {

const cardsuits::SuitGlyph& smallSuitGlyph(const solitaire::Suit s) {
  switch (s) {
    case solitaire::Suit::Spades:
      return cardsuits::icon_spadeSolid_18;
    case solitaire::Suit::Clubs:
      return cardsuits::icon_clubSolid_18;
    case solitaire::Suit::Hearts:
      return cardsuits::icon_heartOutline_18;
    case solitaire::Suit::Diamonds:
    default:
      return cardsuits::icon_diamondOutline_18;
  }
}

const cardsuits::SuitGlyph& largeSuitGlyph(const solitaire::Suit s) {
  switch (s) {
    case solitaire::Suit::Spades:
      return cardsuits::icon_spadeSolid_46;
    case solitaire::Suit::Clubs:
      return cardsuits::icon_clubSolid_46;
    case solitaire::Suit::Hearts:
      return cardsuits::icon_heartOutline_46;
    case solitaire::Suit::Diamonds:
    default:
      return cardsuits::icon_diamondOutline_46;
  }
}

}  // namespace

SolitaireActivity::SolitaireActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : GameActivityBase("Solitaire", "solitaire", renderer, mappedInput) {}

std::string SolitaireActivity::statusLine() const {
  if (!game_) return "";
  if (game_->won()) return "SOLVED in " + std::to_string(game_->moveCount()) + " moves!";
  return std::string(game_->drawThree() ? "Draw 3" : "Draw 1") + " | Moves: " + std::to_string(game_->moveCount());
}

void SolitaireActivity::onGameEnter() {
  game_ = makeUniqueNoThrow<solitaire::Game>();
  if (!game_) return;

  std::string raw;
  if (loadGameJson(gameId_, raw)) {
    if (solitaireFromJson(raw, *game_)) {
      selectedPile_ = -1;
      selectedCount_ = 0;
      return;
    }
    quarantineCorruptGameSave(gameId_);
  }
  game_->deal(nextHardwareSeed(), false);
}

void SolitaireActivity::onGameExit() { game_.reset(); }

void SolitaireActivity::saveGameState() {
  if (game_) saveGameJson(gameId_, solitaireToJson(*game_));
}

void SolitaireActivity::startNewDeal(const bool drawThree) {
  if (!game_) return;
  game_->deal(nextHardwareSeed(), drawThree);
  selectedPile_ = -1;
  selectedCount_ = 0;
  saveGameState();
  requestCleanRefresh(false);
}

SolitaireActivity::Layout SolitaireActivity::layout(const Rect& canvas) const {
  Layout l;
  const int gap = 5;
  l.cardW = std::max(44, (canvas.width - gap * 6) / 7);
  l.cardH = std::min(96, std::max(64, (l.cardW * 7) / 5));
  const int totalW = l.cardW * 7 + gap * 6;
  const int startX = canvas.x + (canvas.width - totalW) / 2;
  for (int i = 0; i < 7; ++i) l.colX[i] = startX + i * (l.cardW + gap);
  l.topY = canvas.y + 4;
  l.tabY = l.topY + l.cardH + 16;
  return l;
}

int SolitaireActivity::tableauCardY(const Layout& l, const int tabIdx, const int cardIdx, const int availH) const {
  const auto& pile = game_->pile(solitaire::kFirstTableau + tabIdx);
  if (cardIdx <= 0 || pile.count <= 1) return l.tabY;
  int downCount = 0;
  int upAbove = 0;
  for (int i = 0; i < pile.count - 1; ++i) {
    if (solitaire::isFaceUp(pile.at(i))) ++upAbove;
    else ++downCount;
  }
  int downStep = 12;
  int upStep = 28;
  const int maxStack = std::max(40, availH - l.cardH - 4);
  if (downCount * downStep + upAbove * upStep > maxStack && (downCount + upAbove) > 0) {
    downStep = 8;
    const int rem = std::max(20, maxStack - downCount * downStep);
    if (upAbove > 0) upStep = std::max(18, rem / upAbove);
  }
  int y = l.tabY;
  for (int i = 0; i < cardIdx; ++i) {
    y += solitaire::isFaceUp(pile.at(i)) ? upStep : downStep;
  }
  return y;
}

void SolitaireActivity::drawCardBack(const Rect& r, const char* centerText) const {
  renderer.fillRoundedRect(r.x, r.y, r.width, r.height, 5, Color::White);
  renderer.fillRectDither(r.x + 4, r.y + 4, r.width - 8, r.height - 8, Color::LightGray);
  renderer.drawRoundedRect(r.x, r.y, r.width, r.height, 2, 5, true);
  if (centerText && centerText[0] != '\0') {
    renderer.fillRect(r.x + 12, r.y + r.height / 2 - 12, r.width - 24, 24, false);
    drawCenteredTextInRect(renderer, r, UI_10_FONT_ID, centerText, true, EpdFontFamily::BOLD);
  }
}

void SolitaireActivity::drawCardFace(const Rect& r, const uint8_t card, const bool selected,
                                     const bool showCenterSuit) const {
  renderer.fillRoundedRect(r.x, r.y, r.width, r.height, 5, Color::White);
  renderer.drawRoundedRect(r.x, r.y, r.width, r.height, selected ? 3 : 1, 5, true);
  if (selected) {
    renderer.drawRect(r.x + 3, r.y + 3, r.width - 6, r.height - 6, true);
  }

  const char* rank = cards::rankLabel(solitaire::rankOf(card));
  const solitaire::Suit suit = solitaire::suitOf(card);
  const auto& sg = smallSuitGlyph(suit);

  // Top-left rank + top-right 18x18 suit glyph (fits cleanly inside the exposed 28px header strip!)
  renderer.drawText(UI_10_FONT_ID, r.x + 5, r.y + 3, rank, true, EpdFontFamily::BOLD);
  drawMonoBitmap1Bit(renderer, sg.bits, r.x + r.width - sg.width - 4, r.y + 4, sg.width, sg.height,
                     /*bitSetIsInk=*/false, /*invertInk=*/false);

  if (showCenterSuit && r.height >= 70) {
    const auto& lg = largeSuitGlyph(suit);
    if (lg.width <= r.width - 8 && lg.height <= r.height - 28) {
      drawMonoBitmap1Bit(renderer, lg.bits, r.x + (r.width - lg.width) / 2,
                         r.y + 24 + (r.height - 26 - lg.height) / 2, lg.width, lg.height, /*bitSetIsInk=*/false,
                         /*invertInk=*/false);
    } else {
      drawCenteredTextInRect(renderer, Rect{r.x, r.y + 22, r.width, r.height - 24}, NOTOSANS_18_FONT_ID, rank, true,
                             EpdFontFamily::BOLD);
    }
  }
}

void SolitaireActivity::checkWinAndNotify() {
  if (!game_ || !game_->won()) return;
  refreshPolicy_.forceCleanNext(false);
  const std::string msg = "Congratulations! Completed in " + std::to_string(game_->moveCount()) + " moves.";
  const char* opts[] = {"New Deal", "View Board"};
  popup_.showMessage("Solitaire Won!", msg.c_str(), opts, 2, 0, [this](const int idx) {
    if (idx == 0) startNewDeal(game_->drawThree());
    else requestUpdate();
  });
}

void SolitaireActivity::activatePile(const int pileIdx, const int cardIdx) {
  if (!game_) return;
  cursorPile_ = pileIdx;

  // Stock tap draws or recycles
  if (pileIdx == solitaire::kStockPile) {
    selectedPile_ = -1;
    selectedCount_ = 0;
    if (game_->drawFromStock()) {
      saveGameState();
      requestUpdate();
    }
    return;
  }

  // If something is already selected:
  if (selectedPile_ >= 0) {
    // Tapping the same pile again auto-sends its top card to foundation if legal!
    if (pileIdx == selectedPile_) {
      const int f = game_->foundationFor(selectedPile_);
      if (f >= 0 && game_->move(selectedPile_, f, 1)) {
        selectedPile_ = -1;
        selectedCount_ = 0;
        saveGameState();
        checkWinAndNotify();
        requestUpdate();
        return;
      }
      selectedPile_ = -1;
      selectedCount_ = 0;
      requestUpdate();
      return;
    }

    // Try moving the selected run/card to the tapped destination pile
    if (game_->canMove(selectedPile_, pileIdx, selectedCount_)) {
      if (game_->move(selectedPile_, pileIdx, selectedCount_)) {
        selectedPile_ = -1;
        selectedCount_ = 0;
        saveGameState();
        checkWinAndNotify();
        requestUpdate();
        return;
      }
    }
    // Also try moving just the top card to a foundation if the user tapped a foundation
    if (pileIdx >= solitaire::kFirstFoundation && pileIdx < solitaire::kFirstTableau && selectedCount_ > 1 &&
        game_->canMove(selectedPile_, pileIdx, 1)) {
      if (game_->move(selectedPile_, pileIdx, 1)) {
        selectedPile_ = -1;
        selectedCount_ = 0;
        saveGameState();
        checkWinAndNotify();
        requestUpdate();
        return;
      }
    }
  }

  // Otherwise select the tapped card/run if movable
  const auto& pile = game_->pile(pileIdx);
  if (pile.empty()) {
    selectedPile_ = -1;
    selectedCount_ = 0;
    requestUpdate();
    return;
  }
  const int targetCard = (cardIdx >= 0 && cardIdx < pile.count) ? cardIdx : (pile.count - 1);
  const int run = game_->runLength(pileIdx, targetCard);
  if (run > 0) {
    selectedPile_ = pileIdx;
    selectedCount_ = run;
  } else {
    selectedPile_ = -1;
    selectedCount_ = 0;
  }
  requestUpdate();
}

void SolitaireActivity::handleGameTap(const int tx, const int ty) {
  if (!game_) return;
  const int tb = hitTestGameToolbar(renderer, tx, ty, 4);
  if (tb >= 0) {
    haptic_feedback::touchAction();
    if (tb == 0) {
      if (game_->undo()) {
        selectedPile_ = -1;
        selectedCount_ = 0;
        saveGameState();
        requestUpdate();
      }
    } else if (tb == 1) {
      if (game_->canAutoFinish()) {
        if (game_->autoPlay() > 0) {
          selectedPile_ = -1;
          selectedCount_ = 0;
          saveGameState();
          checkWinAndNotify();
          requestUpdate();
        }
      } else {
        startNewDeal(!game_->drawThree());
      }
    } else if (tb == 2) {
      // Quick-send selected card (or waste/tableau Ace/eligible card) to foundation
      int sentFrom = -1;
      if (selectedPile_ >= 0 && game_->foundationFor(selectedPile_) >= 0) {
        sentFrom = selectedPile_;
      } else {
        for (int p = solitaire::kWastePile; p < solitaire::kPileCount; ++p) {
          if (p >= solitaire::kFirstFoundation && p < solitaire::kFirstTableau) continue;
          if (game_->foundationFor(p) >= 0) {
            sentFrom = p;
            break;
          }
        }
      }
      if (sentFrom >= 0) {
        const int f = game_->foundationFor(sentFrom);
        if (f >= 0 && game_->move(sentFrom, f, 1)) {
          selectedPile_ = -1;
          selectedCount_ = 0;
          saveGameState();
          checkWinAndNotify();
          requestUpdate();
        }
      }
    } else if (tb == 3) {
      startNewDeal(game_->drawThree());
    }
    return;
  }

  const Rect canvas = computeGameCanvas(renderer);
  const Layout l = layout(canvas);

  // Top row: Stock (col 0), Waste (col 1), Foundations (cols 3..6)
  if (ty >= l.topY && ty < l.topY + l.cardH) {
    for (int col = 0; col < 7; ++col) {
      if (tx >= l.colX[col] && tx < l.colX[col] + l.cardW) {
        haptic_feedback::touchAction();
        if (col == 0) activatePile(solitaire::kStockPile, -1);
        else if (col == 1) activatePile(solitaire::kWastePile, -1);
        else if (col >= 3) activatePile(solitaire::kFirstFoundation + (col - 3), -1);
        return;
      }
    }
  }

  // Tableau columns (cols 0..6)
  if (ty >= l.tabY && ty < canvas.y + canvas.height) {
    const int availH = canvas.y + canvas.height - l.tabY;
    for (int col = 0; col < 7; ++col) {
      if (tx < l.colX[col] || tx >= l.colX[col] + l.cardW) continue;
      const int pileIdx = solitaire::kFirstTableau + col;
      const auto& pile = game_->pile(pileIdx);
      int hitCard = -1;
      // Walk top-to-bottom in reverse so overlapping exposed cards hit cleanly
      for (int i = pile.count - 1; i >= 0; --i) {
        const int cy = tableauCardY(l, col, i, availH);
        const int ch = (i == pile.count - 1) ? l.cardH : (tableauCardY(l, col, i + 1, availH) - cy);
        if (ty >= cy && ty < cy + ch) {
          hitCard = i;
          break;
        }
      }
      haptic_feedback::touchAction();
      activatePile(pileIdx, hitCard);
      return;
    }
  }
}

void SolitaireActivity::handleGameButtons() {
  if (!game_) return;
  if (mappedInput.wasPressed(MappedInputManager::Button::Left)) {
    cursorPile_ = (cursorPile_ + solitaire::kPileCount - 1) % solitaire::kPileCount;
    requestUpdate();
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Right)) {
    cursorPile_ = (cursorPile_ + 1) % solitaire::kPileCount;
    requestUpdate();
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Up)) {
    if (cursorPile_ >= solitaire::kFirstTableau) cursorPile_ = solitaire::kStockPile;
    requestUpdate();
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Down)) {
    if (cursorPile_ < solitaire::kFirstTableau) cursorPile_ = solitaire::kFirstTableau;
    requestUpdate();
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    activatePile(cursorPile_, -1);
  }
}

void SolitaireActivity::openGameMenu() {
  const char* opts[] = {"New Deal (Draw 1)", "New Deal (Draw 3)", "Undo Move", "Full Refresh", "Back to Games"};
  popup_.show("Solitaire (Klondike)", opts, 5, (game_ && game_->drawThree()) ? 1 : 0, [this](const int idx) {
    if (idx == 0) startNewDeal(false);
    else if (idx == 1) startNewDeal(true);
    else if (idx == 2 && game_ && game_->undo()) {
      selectedPile_ = -1;
      selectedCount_ = 0;
      saveGameState();
      requestUpdate();
    } else if (idx == 3) requestCleanRefresh(true);
    else if (idx == 4) finish();
  });
  requestUpdate();
}

void SolitaireActivity::renderGameBody(const Rect& canvas) {
  if (!game_) return;
  const Layout l = layout(canvas);

  // 1. Stock (col 0)
  const Rect stockRect{l.colX[0], l.topY, l.cardW, l.cardH};
  const auto& stock = game_->pile(solitaire::kStockPile);
  if (!stock.empty()) {
    const std::string cnt = std::to_string(stock.count);
    drawCardBack(stockRect, cnt.c_str());
  } else {
    renderer.drawRoundedRect(stockRect.x, stockRect.y, stockRect.width, stockRect.height, 1, 5, true);
    drawCenteredTextInRect(renderer, stockRect, UI_10_FONT_ID, "Deal", true);
  }
  if (cursorPile_ == solitaire::kStockPile) {
    drawThickFocusRect(renderer, stockRect.x - 2, stockRect.y - 2, stockRect.width + 4, stockRect.height + 4, 2, true);
  }

  // 2. Waste (col 1)
  const Rect wasteRect{l.colX[1], l.topY, l.cardW, l.cardH};
  const auto& waste = game_->pile(solitaire::kWastePile);
  if (!waste.empty()) {
    drawCardFace(wasteRect, waste.top(), selectedPile_ == solitaire::kWastePile, true);
  } else {
    renderer.drawRoundedRect(wasteRect.x, wasteRect.y, wasteRect.width, wasteRect.height, 1, 5, true);
  }
  if (cursorPile_ == solitaire::kWastePile) {
    drawThickFocusRect(renderer, wasteRect.x - 2, wasteRect.y - 2, wasteRect.width + 4, wasteRect.height + 4, 2, true);
  }

  // 3. Foundations (cols 3..6)
  for (int f = 0; f < 4; ++f) {
    const int pileIdx = solitaire::kFirstFoundation + f;
    const Rect fr{l.colX[3 + f], l.topY, l.cardW, l.cardH};
    const auto& fp = game_->pile(pileIdx);
    if (!fp.empty()) {
      drawCardFace(fr, fp.top(), selectedPile_ == pileIdx, true);
    } else {
      renderer.drawRoundedRect(fr.x, fr.y, fr.width, fr.height, 1, 5, true);
      drawCenteredTextInRect(renderer, fr, UI_12_FONT_ID, "A", true);
    }
    if (cursorPile_ == pileIdx) {
      drawThickFocusRect(renderer, fr.x - 2, fr.y - 2, fr.width + 4, fr.height + 4, 2, true);
    }
  }

  // 4. Tableau (cols 0..6)
  const int availH = canvas.y + canvas.height - l.tabY;
  for (int col = 0; col < 7; ++col) {
    const int pileIdx = solitaire::kFirstTableau + col;
    const auto& pile = game_->pile(pileIdx);
    if (pile.empty()) {
      const Rect er{l.colX[col], l.tabY, l.cardW, l.cardH};
      renderer.drawRoundedRect(er.x, er.y, er.width, er.height, 1, 5, true);
      drawCenteredTextInRect(renderer, er, UI_10_FONT_ID, "K", true);
      if (cursorPile_ == pileIdx) {
        drawThickFocusRect(renderer, er.x - 2, er.y - 2, er.width + 4, er.height + 4, 2, true);
      }
      continue;
    }

    const int selStart = (selectedPile_ == pileIdx) ? (pile.count - selectedCount_) : pile.count;
    for (int i = 0; i < pile.count; ++i) {
      const int cy = tableauCardY(l, col, i, availH);
      const bool isLast = (i == pile.count - 1);
      const Rect cr{l.colX[col], cy, l.cardW, l.cardH};
      const uint8_t card = pile.at(i);
      if (solitaire::isFaceUp(card)) {
        drawCardFace(cr, card, i >= selStart, isLast);
      } else {
        drawCardBack(cr);
      }
    }
    if (cursorPile_ == pileIdx) {
      const int topY = tableauCardY(l, col, pile.count - 1, availH);
      drawThickFocusRect(renderer, l.colX[col] - 2, topY - 2, l.cardW + 4, l.cardH + 4, 2, true);
    }
  }

  const bool autoReady = game_->canAutoFinish();
  const ToolbarButton bar[4] = {
      {"Undo", false, game_->canUndo()},
      {autoReady ? "Auto Win" : (game_->drawThree() ? "Draw 3" : "Draw 1"), autoReady, true},
      {"To Ace", false, !game_->won()},
      {"New", false, true},
  };
  drawGameToolbar(renderer, bar, 4);
}

}  // namespace games
