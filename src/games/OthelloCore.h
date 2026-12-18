#pragma once

// Othello (Reversi) core engine (freestanding C++17: no renderer, no Arduino, no storage).
// Adapted from CrossNext (https://github.com/manuelx900/CrossNext, commit 395b54d1,
// MIT License, Copyright (c) 2026 CrossNext / CrossPlay contributors).

#include <cstdint>
#include <string>

namespace othello {

constexpr int kSize = 8;
constexpr int kCells = 64;
constexpr uint8_t kEmpty = 0;
constexpr uint8_t kBlack = 1;  // Dark (solid disc), moves first
constexpr uint8_t kWhite = 2;  // Light (outlined disc)

struct Game {
  uint8_t board[kCells]{};
  uint8_t turn = kBlack;
  bool over = false;
  bool passed = false;  // True when previous player's turn was skipped (no legal moves)
  int8_t lastMove = -1;
};

void start(Game& game);
int flips(const Game& game, int square, int colour);
bool hasMove(const Game& game, int colour);
bool play(Game& game, int square);
int chooseBotMove(const Game& game, int level = 1);  // 0=greedy, 1=positional, 2=2-ply lookahead
bool playBot(Game& game, int level = 1);
int disks(const Game& game, int colour);

std::string toJson(const Game& game, bool vsCpu, int cpuLevel);
bool fromJson(const std::string& json, Game& out, bool& vsCpuOut, int& cpuLevelOut);

}  // namespace othello
