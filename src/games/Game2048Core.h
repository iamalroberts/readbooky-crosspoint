#pragma once

// 2048 core engine (freestanding C++17: no renderer, no Arduino, no storage).
// Adapted from CrossNext (manuelx900/CrossNext, commit 395b54d1, MIT) and
// Gabriele Cirulli's 2048 (MIT License, Copyright (c) 2014 Gabriele Cirulli).
// Extended for ReadBooky Games with high-score tracking, win-at-2048 / continue-playing
// state, and deterministic JSON serialization.

#include <cstdint>
#include <string>

namespace game2048 {

enum class Direction : uint8_t { Up = 0, Right = 1, Down = 2, Left = 3 };

struct State {
  uint8_t cells[16]{};  // Exponent: 0 = empty, 1 = 2, 2 = 4, ..., 11 = 2048, max 31
  uint64_t score = 0;
  uint64_t bestScore = 0;
  uint32_t moves = 0;
  uint32_t random = 1;
  bool won2048 = false;
  bool continuedAfterWin = false;
};

void start(State& state, uint32_t seed);
void restartKeepingBest(State& state, uint32_t seed);
bool slide(State& state, Direction direction);
bool move(State& state, Direction direction);
bool spawn(State& state);
bool canMove(const State& state);
uint8_t highest(const State& state);
uint32_t random(State& state);

// Compact JSON persistence under /.crosspoint/games/2048.json
std::string toJson(const State& state);
bool fromJson(const std::string& json, State& out);

}  // namespace game2048
