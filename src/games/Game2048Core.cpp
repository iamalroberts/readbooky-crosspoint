// 2048 core engine.
// Adapted from CrossNext (manuelx900/CrossNext, commit 395b54d1, MIT) and
// Gabriele Cirulli's 2048 (MIT License, Copyright (c) 2014 Gabriele Cirulli).

#include "Game2048Core.h"

#include <algorithm>
#include <cstring>

#include "GameStorage.h"

namespace game2048 {

uint32_t random(State& state) {
  uint32_t v = state.random ? state.random : 1;
  v ^= v << 13;
  v ^= v >> 17;
  v ^= v << 5;
  state.random = v;
  return v;
}

uint8_t highest(const State& state) {
  uint8_t result = 0;
  for (auto cell : state.cells) result = std::max(result, cell);
  return result;
}

bool spawn(State& state) {
  uint8_t freeCells[16];
  int count = 0;
  for (int n = 0; n < 16; ++n) {
    if (!state.cells[n]) freeCells[count++] = static_cast<uint8_t>(n);
  }
  if (!count) return false;
  const int idx = freeCells[random(state) % static_cast<uint32_t>(count)];
  state.cells[idx] = (random(state) % 10 == 0) ? 2 : 1;
  return true;
}

void start(State& state, const uint32_t seed) {
  state = {};
  state.random = seed ? seed : 1;
  spawn(state);
  spawn(state);
}

void restartKeepingBest(State& state, const uint32_t seed) {
  const uint64_t best = std::max(state.bestScore, state.score);
  start(state, seed);
  state.bestScore = best;
}

bool canMove(const State& state) {
  for (int n = 0; n < 16; ++n) {
    if (!state.cells[n]) return true;
    if (state.cells[n] < 31 &&
        ((n % 4 < 3 && state.cells[n] == state.cells[n + 1]) || (n < 12 && state.cells[n] == state.cells[n + 4]))) {
      return true;
    }
  }
  return false;
}

namespace {
int cellIndex(const Direction direction, const int line, const int at) {
  switch (direction) {
    case Direction::Left:
      return line * 4 + at;
    case Direction::Right:
      return line * 4 + 3 - at;
    case Direction::Up:
      return at * 4 + line;
    case Direction::Down:
      return (3 - at) * 4 + line;
  }
  return 0;
}
}  // namespace

bool slide(State& state, const Direction direction) {
  bool changed = false;
  for (int line = 0; line < 4; ++line) {
    uint8_t cells[4]{};
    int count = 0;
    for (int at = 0; at < 4; ++at) {
      const auto value = state.cells[cellIndex(direction, line, at)];
      if (value) cells[count++] = value;
    }
    uint8_t merged[4]{};
    int out = 0;
    for (int at = 0; at < count; ++at) {
      if (at + 1 < count && cells[at] == cells[at + 1] && cells[at] < 31) {
        const auto value = static_cast<uint8_t>(cells[at] + 1);
        merged[out++] = value;
        ++at;
        const auto gain = uint64_t{1} << value;
        state.score = (gain > UINT64_MAX - state.score) ? UINT64_MAX : state.score + gain;
        if (state.score > state.bestScore) state.bestScore = state.score;
        if (value >= 11) state.won2048 = true;
      } else {
        merged[out++] = cells[at];
      }
    }
    for (int at = 0; at < 4; ++at) {
      auto& cell = state.cells[cellIndex(direction, line, at)];
      changed |= (cell != merged[at]);
      cell = merged[at];
    }
  }
  return changed;
}

bool move(State& state, const Direction direction) {
  if (!slide(state, direction)) return false;
  if (state.moves < UINT32_MAX) ++state.moves;
  spawn(state);
  if (state.score > state.bestScore) state.bestScore = state.score;
  return true;
}

std::string toJson(const State& state) {
  std::string j = "{\"v\":1,\"cells\":\"";
  j += games::bytesToHex(state.cells, 16);
  j += "\",\"score\":" + std::to_string(state.score);
  j += ",\"best\":" + std::to_string(state.bestScore);
  j += ",\"moves\":" + std::to_string(state.moves);
  j += ",\"rng\":" + std::to_string(state.random);
  j += ",\"won\":";
  j += state.won2048 ? "true" : "false";
  j += ",\"cont\":";
  j += state.continuedAfterWin ? "true" : "false";
  j += "}";
  return j;
}

bool fromJson(const std::string& json, State& out) {
  int ver = 0;
  std::string cellsHex;
  int64_t score = 0;
  int64_t best = 0;
  uint32_t moves = 0;
  uint32_t rng = 1;
  bool won = false;
  bool cont = false;

  if (!games::jsonGetInt(json, "v", ver) || ver != 1) return false;
  if (!games::jsonGetString(json, "cells", cellsHex)) return false;

  State tmp{};
  if (!games::hexToBytes(cellsHex, tmp.cells, 16)) return false;
  for (uint8_t c : tmp.cells) {
    if (c > 31) return false;
  }
  if (!games::jsonGetInt64(json, "score", score) || score < 0) return false;
  if (!games::jsonGetInt64(json, "best", best) || best < 0) return false;
  if (!games::jsonGetUint32(json, "moves", moves)) return false;
  if (!games::jsonGetUint32(json, "rng", rng)) return false;
  games::jsonGetBool(json, "won", won);
  games::jsonGetBool(json, "cont", cont);

  tmp.score = static_cast<uint64_t>(score);
  tmp.bestScore = std::max(static_cast<uint64_t>(best), tmp.score);
  tmp.moves = moves;
  tmp.random = rng ? rng : 1;
  tmp.won2048 = won || (highest(tmp) >= 11);
  tmp.continuedAfterWin = cont;
  out = tmp;
  return true;
}

}  // namespace game2048
