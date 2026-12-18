#pragma once

// Shared compact JSON save/load serializers for Connect Four, Checkers, Solitaire, and Chess.
// Keeps persistence uniform, validated, and strictly isolated under /.crosspoint/games/*.json.

#include <string>

#include "CheckersCore.h"
#include "ChessCore.h"
#include "ConnectFourCore.h"
#include "SolitaireCore.h"

namespace games {

// Connect Four
std::string connectFourToJson(const connectfour::Game& game, bool vsCpu);
bool connectFourFromJson(const std::string& json, connectfour::Game& out, bool& vsCpuOut);

// Checkers (English Draughts)
std::string checkersToJson(const checkers::Game& game, bool vsCpu);
bool checkersFromJson(const std::string& json, checkers::Game& out, bool& vsCpuOut);

// Solitaire (Klondike)
std::string solitaireToJson(const solitaire::Game& game);
bool solitaireFromJson(const std::string& json, solitaire::Game& out);

// Chess (FEN + mode + last move)
std::string chessToJson(const chess::Position& pos, bool vsCpu, int lastFrom, int lastTo);
bool chessFromJson(const std::string& json, chess::Position& posOut, bool& vsCpuOut, int& lastFromOut, int& lastToOut);

}  // namespace games
