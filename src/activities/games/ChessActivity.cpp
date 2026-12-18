#include "ChessActivity.h"

#include <GfxRenderer.h>
#include <Memory.h>

#include <algorithm>
#include <vector>

#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "fontIds.h"
#include "games/BoardGameSaves.h"
#include "games/ChessPieces.h"

namespace games {

namespace {

// Returns the solid silhouette and light outline bitmaps for a piece type (48x48, bit=1 is ink).
void pieceBitmaps48(const uint8_t type, const uint8_t*& solid, const uint8_t*& light) {
  switch (type) {
    case chess::Pawn:
      solid = chessart::kPawnSolid;
      light = chessart::kPawnLight;
      break;
    case chess::Knight:
      solid = chessart::kKnightSolid;
      light = chessart::kKnightLight;
      break;
    case chess::Bishop:
      solid = chessart::kBishopSolid;
      light = chessart::kBishopLight;
      break;
    case chess::Rook:
      solid = chessart::kRookSolid;
      light = chessart::kRookLight;
      break;
    case chess::Queen:
      solid = chessart::kQueenSolid;
      light = chessart::kQueenLight;
      break;
    case chess::King:
      solid = chessart::kKingSolid;
      light = chessart::kKingLight;
      break;
    default:
      solid = nullptr;
      light = nullptr;
      break;
  }
}

}  // namespace

ChessActivity::ChessActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : GameActivityBase("Chess", "chess", renderer, mappedInput) {}

std::string ChessActivity::statusLine() const {
  const bool inCheck = chess::isInCheck(pos_);
  const int count = legalMoves_ ? legalMoves_->count : 0;
  if (count == 0) {
    if (inCheck) return pos_.whiteToMove ? "Checkmate! Black wins" : "Checkmate! White wins";
    return "Stalemate (Draw)";
  }
  if (pos_.halfmoveClock >= 100) return "Draw (50-move rule)";
  std::string s = pos_.whiteToMove ? "White to move" : (vsCpu_ ? "CPU (Black)" : "Black to move");
  if (inCheck) s += " [CHECK]";
  else if (!lastSan_.empty()) s += " | " + lastSan_;
  return s;
}

void ChessActivity::regenerateMoves() {
  if (!legalMoves_) legalMoves_ = makeUniqueNoThrow<chess::MoveList>();
  if (legalMoves_) {
    chess::generateLegalMoves(pos_, *legalMoves_);
  }
}

void ChessActivity::onGameEnter() {
  legalMoves_ = makeUniqueNoThrow<chess::MoveList>();
  searchBuffers_ = makeUniqueNoThrow<chess::SearchBuffers>();

  std::string raw;
  if (loadGameJson(gameId_, raw)) {
    if (chessFromJson(raw, pos_, vsCpu_, lastFrom_, lastTo_)) {
      selectedSq_ = -1;
      lastSan_.clear();
      regenerateMoves();
      return;
    }
    quarantineCorruptGameSave(gameId_);
  }
  chess::setStartPosition(pos_);
  vsCpu_ = false;
  selectedSq_ = -1;
  lastFrom_ = -1;
  lastTo_ = -1;
  lastSan_.clear();
  regenerateMoves();
}

void ChessActivity::onGameExit() {
  legalMoves_.reset();
  searchBuffers_.reset();
}

void ChessActivity::saveGameState() {
  saveGameJson(gameId_, chessToJson(pos_, vsCpu_, lastFrom_, lastTo_));
}

ChessActivity::Geom ChessActivity::geom(const Rect& canvas) const {
  const int infoH = 26;
  const int coordMargin = 18;
  const int availW = std::max(160, canvas.width - coordMargin - 4);
  const int availH = std::max(160, canvas.height - infoH - coordMargin - 8);
  const int cell = std::max(28, std::min(56, std::min(availW / 8, availH / 8)));
  const int sz = cell * 8;
  return Geom{canvas.x + coordMargin + (canvas.width - coordMargin - sz) / 2,
              canvas.y + infoH + (canvas.height - infoH - coordMargin - sz) / 2, cell};
}

void ChessActivity::startNew(const bool vsCpu) {
  vsCpu_ = vsCpu;
  chess::setStartPosition(pos_);
  selectedSq_ = -1;
  lastFrom_ = -1;
  lastTo_ = -1;
  lastSan_.clear();
  curRank_ = 1;
  curFile_ = 4;
  regenerateMoves();
  saveGameState();
  requestCleanRefresh(false);
}

void ChessActivity::maybePlayCpuTurn() {
  if (!vsCpu_ || pos_.whiteToMove || !legalMoves_ || legalMoves_->count == 0 || !searchBuffers_) return;
  if (pos_.halfmoveClock >= 100) return;

  // Deterministic depth-3 search capped at 10,000 nodes (~250-500 ms on 240 MHz ESP32-S3)
  const chess::SearchResult sr = chess::search(pos_, 3, *searchBuffers_, 10000);
  if (!sr.hasMove) return;

  char san[16]{};
  chess::moveToSan(pos_, sr.best, san);
  lastSan_ = san;
  chess::Undo u{};
  chess::makeMove(pos_, sr.best, u);
  lastFrom_ = sr.best.from;
  lastTo_ = sr.best.to;
  regenerateMoves();
}

void ChessActivity::executeMove(const chess::Move& m) {
  char san[16]{};
  chess::moveToSan(pos_, m, san);
  lastSan_ = san;

  chess::Undo u{};
  chess::makeMove(pos_, m, u);
  lastFrom_ = m.from;
  lastTo_ = m.to;
  selectedSq_ = -1;
  regenerateMoves();

  if (vsCpu_ && !pos_.whiteToMove && legalMoves_ && legalMoves_->count > 0 && pos_.halfmoveClock < 100) {
    maybePlayCpuTurn();
  }

  saveGameState();
  if (legalMoves_ && legalMoves_->count == 0) {
    refreshPolicy_.forceCleanNext(false);
    const bool inCheck = chess::isInCheck(pos_);
    const char* title = inCheck ? "Checkmate!" : "Stalemate";
    const char* msg = inCheck ? (pos_.whiteToMove ? "Black wins by checkmate." : "White wins by checkmate.")
                              : "No legal moves remaining. Game drawn.";
    const char* opts[] = {"New Game", "View Board"};
    popup_.showMessage(title, msg, opts, 2, 0, [this](const int idx) {
      if (idx == 0) startNew(vsCpu_);
      else requestUpdate();
    });
  }
  requestUpdate();
}

void ChessActivity::tapSquare(const int sq) {
  if (sq < 0 || sq >= 64 || !legalMoves_) return;
  curFile_ = sq & 7;
  curRank_ = sq >> 3;

  if (legalMoves_->count == 0 || pos_.halfmoveClock >= 100) {
    startNew(vsCpu_);
    return;
  }

  // If a piece is selected, collect matching legal moves to `sq` (1 normal move or 4 promotions)
  if (selectedSq_ >= 0) {
    std::vector<chess::Move> matches;
    for (int i = 0; i < legalMoves_->count; ++i) {
      const auto& m = legalMoves_->moves[i];
      if (m.from == selectedSq_ && m.to == sq) {
        matches.push_back(m);
      }
    }
    if (matches.size() == 1) {
      executeMove(matches[0]);
      return;
    }
    if (matches.size() > 1) {
      // Pawn promotion chooser
      const char* opts[] = {"Queen", "Rook", "Bishop", "Knight"};
      const uint8_t promTypes[4] = {chess::Queen, chess::Rook, chess::Bishop, chess::Knight};
      const int fromSq = selectedSq_;
      popup_.show("Promote Pawn", opts, 4, 0, [this, fromSq, sq, promTypes](const int idx) {
        if (idx < 0 || idx > 3 || !legalMoves_) return;
        for (int i = 0; i < legalMoves_->count; ++i) {
          const auto& m = legalMoves_->moves[i];
          if (m.from == fromSq && m.to == sq && m.promotion == promTypes[idx]) {
            executeMove(m);
            return;
          }
        }
      });
      requestUpdate();
      return;
    }
  }

  // Otherwise select a square belonging to side-to-move that has at least one legal move
  for (int i = 0; i < legalMoves_->count; ++i) {
    if (legalMoves_->moves[i].from == sq) {
      selectedSq_ = (selectedSq_ == sq) ? -1 : sq;
      requestUpdate();
      return;
    }
  }
  if (selectedSq_ != -1) {
    selectedSq_ = -1;
    requestUpdate();
  }
}

void ChessActivity::handleGameTap(const int tx, const int ty) {
  const int tb = hitTestGameToolbar(renderer, tx, ty, 3);
  if (tb >= 0) {
    haptic_feedback::touchAction();
    if (tb == 0) startNew(!vsCpu_);
    else if (tb == 1) {
      selectedSq_ = -1;
      requestUpdate();
    } else if (tb == 2) {
      startNew(vsCpu_);
    }
    return;
  }

  const Geom g = geom(computeGameCanvas(renderer));
  const int sz = g.cell * 8;
  if (tx >= g.x && tx < g.x + sz && ty >= g.y && ty < g.y + sz) {
    const int file = (tx - g.x) / g.cell;
    const int screenRow = (ty - g.y) / g.cell;
    const int rank = 7 - screenRow;
    haptic_feedback::touchAction();
    tapSquare(rank * 8 + file);
  }
}

void ChessActivity::handleGameButtons() {
  if (mappedInput.wasPressed(MappedInputManager::Button::Left)) {
    curFile_ = (curFile_ + 7) % 8;
    requestUpdate();
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Right)) {
    curFile_ = (curFile_ + 1) % 8;
    requestUpdate();
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Up)) {
    curRank_ = (curRank_ + 1) % 8;
    requestUpdate();
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Down)) {
    curRank_ = (curRank_ + 7) % 8;
    requestUpdate();
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    tapSquare(curRank_ * 8 + curFile_);
  }
}

void ChessActivity::openGameMenu() {
  const char* opts[] = {"New Game (2 Players)", "New Game (vs CPU)", "Full Refresh", "Back to Games"};
  popup_.show("Chess", opts, 4, vsCpu_ ? 1 : 0, [this](const int idx) {
    if (idx == 0) startNew(false);
    else if (idx == 1) startNew(true);
    else if (idx == 2) requestCleanRefresh(true);
    else if (idx == 3) finish();
  });
  requestUpdate();
}

void ChessActivity::drawPieceOnSquare(const int sq, const Rect& r, const bool darkSquare) const {
  const uint8_t p = pos_.squares[sq];
  if (p == chess::Empty) return;

  const uint8_t type = chess::pieceType(p);
  const bool black = chess::isBlack(p);
  const uint8_t* solid = nullptr;
  const uint8_t* light = nullptr;
  pieceBitmaps48(type, solid, light);
  if (!solid || !light) return;

  if (r.width >= chessart::kPieceSize && r.height >= chessart::kPieceSize) {
    const int px = r.x + (r.width - chessart::kPieceSize) / 2;
    const int py = r.y + (r.height - chessart::kPieceSize) / 2;
    if (black) {
      // Crisp 1px white halo around black piece on dark dithered square for instant contrast
      if (darkSquare) {
        drawMonoBitmap1Bit(renderer, solid, px - 1, py, chessart::kPieceSize, chessart::kPieceSize, true, true);
        drawMonoBitmap1Bit(renderer, solid, px + 1, py, chessart::kPieceSize, chessart::kPieceSize, true, true);
        drawMonoBitmap1Bit(renderer, solid, px, py - 1, chessart::kPieceSize, chessart::kPieceSize, true, true);
        drawMonoBitmap1Bit(renderer, solid, px, py + 1, chessart::kPieceSize, chessart::kPieceSize, true, true);
      }
      drawMonoBitmap1Bit(renderer, solid, px, py, chessart::kPieceSize, chessart::kPieceSize, true, false);
    } else {
      // Paint opaque white silhouette first so dark-square dithering never bleeds through White pieces!
      drawMonoBitmap1Bit(renderer, solid, px, py, chessart::kPieceSize, chessart::kPieceSize, true, true);
      drawMonoBitmap1Bit(renderer, light, px, py, chessart::kPieceSize, chessart::kPieceSize, true, false);
    }
  } else {
    static constexpr char kLetters[7] = {' ', 'P', 'N', 'B', 'R', 'Q', 'K'};
    char buf[3] = {black ? 'b' : 'W', kLetters[type], '\0'};
    drawCenteredTextInRect(renderer, r, UI_10_FONT_ID, buf, true, EpdFontFamily::BOLD);
  }
}

void ChessActivity::renderGameBody(const Rect& canvas) {
  std::string banner =
      std::string(vsCpu_ ? "vs CPU (White)" : "Local 2-Player") +
      " | Move " + std::to_string(pos_.fullmoveNumber);
  if (selectedSq_ >= 0) {
    char sqStr[3] = {static_cast<char>('a' + (selectedSq_ & 7)), static_cast<char>('1' + (selectedSq_ >> 3)), '\0'};
    banner += std::string(" | Sel ") + sqStr;
  }
  drawCenteredTextInRect(renderer, Rect{canvas.x, canvas.y, canvas.width, 22}, SMALL_FONT_ID, banner.c_str(), true);

  const Geom g = geom(canvas);
  const int sz = g.cell * 8;

  // Board squares (rank 7 at top .. rank 0 at bottom)
  for (int screenRow = 0; screenRow < 8; ++screenRow) {
    const int rank = 7 - screenRow;
    // Rank label '8'..'1' on the left
    char rLbl[2] = {static_cast<char>('1' + rank), '\0'};
    drawCenteredTextInRect(renderer, Rect{g.x - 16, g.y + screenRow * g.cell, 14, g.cell}, SMALL_FONT_ID, rLbl, true);

    for (int file = 0; file < 8; ++file) {
      const int sq = rank * 8 + file;
      const int x = g.x + file * g.cell;
      const int y = g.y + screenRow * g.cell;
      const Rect sr{x, y, g.cell, g.cell};
      const bool darkSq = ((file + rank) & 1) == 0;

      if (darkSq) {
        renderer.fillRectDither(x, y, g.cell, g.cell, Color::LightGray);
      } else {
        renderer.fillRect(x, y, g.cell, g.cell, false);
      }
      renderer.drawRect(x, y, g.cell, g.cell, true);

      // Last-move subtle corner markers
      if (sq == lastFrom_ || sq == lastTo_) {
        renderer.fillRect(x + 2, y + 2, 7, 2, true);
        renderer.fillRect(x + 2, y + 2, 2, 7, true);
        renderer.fillRect(x + g.cell - 9, y + g.cell - 4, 7, 2, true);
        renderer.fillRect(x + g.cell - 4, y + g.cell - 9, 2, 7, true);
      }

      drawPieceOnSquare(sq, sr, darkSq);

      // Highlight legal destinations for selected square
      if (selectedSq_ >= 0 && legalMoves_) {
        bool isTarget = false;
        for (int i = 0; i < legalMoves_->count; ++i) {
          if (legalMoves_->moves[i].from == selectedSq_ && legalMoves_->moves[i].to == sq) {
            isTarget = true;
            break;
          }
        }
        if (isTarget) {
          if (pos_.squares[sq] != chess::Empty) {
            // Capture target: bold corner frame
            drawThickFocusRect(renderer, x + 2, y + 2, g.cell - 4, g.cell - 4, 3, true);
          } else {
            // Quiet target: crisp centered ring dot
            drawCircleFilled(renderer, x + g.cell / 2, y + g.cell / 2, 7, false);
            drawCircleOutline(renderer, x + g.cell / 2, y + g.cell / 2, 7, 3, true);
          }
        }
      }

      if (sq == selectedSq_) {
        drawThickFocusRect(renderer, x + 1, y + 1, g.cell - 2, g.cell - 2, 4, true);
      } else if (file == curFile_ && rank == curRank_) {
        drawThickFocusRect(renderer, x + 2, y + 2, g.cell - 4, g.cell - 4, 2, true);
      }
    }
  }

  // File labels 'a'..'h' along bottom
  for (int file = 0; file < 8; ++file) {
    char fLbl[2] = {static_cast<char>('a' + file), '\0'};
    drawCenteredTextInRect(renderer, Rect{g.x + file * g.cell, g.y + sz + 2, g.cell, 16}, SMALL_FONT_ID, fLbl, true);
  }

  renderer.drawRect(g.x, g.y, sz, sz, 2, true);

  const ToolbarButton bar[3] = {
      {vsCpu_ ? "Mode: CPU" : "Mode: 2P", false, true},
      {"Deselect", false, selectedSq_ >= 0},
      {"New", false, true},
  };
  drawGameToolbar(renderer, bar, 3);
}

}  // namespace games
