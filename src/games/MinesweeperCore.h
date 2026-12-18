#pragma once

// Minesweeper core engine (freestanding C++17: no renderer, no Arduino, no storage).
// Adapted from CrossPlay (ma-r-s/crossplay, commit ca367cb8, MIT License,
// Copyright (c) 2026 Mario Ruiz (CrossPlay)).
// Extended with Easy/Classic/Hard mine counts and deterministic JSON persistence.

#include <cstdint>
#include <string>

namespace minesweeper {

constexpr int kColumns = 8;
constexpr int kRows = 10;
constexpr int kCells = kColumns * kRows;

enum class Difficulty : uint8_t {
  Easy = 0,     // 8 mines (10.0% density)
  Classic = 1,  // 10 mines (12.5% density)
  Hard = 2,     // 15 mines (18.75% density)
};

constexpr int minesForDifficulty(const Difficulty diff) {
  switch (diff) {
    case Difficulty::Easy:
      return 8;
    case Difficulty::Hard:
      return 15;
    case Difficulty::Classic:
    default:
      return 10;
  }
}

constexpr const char* difficultyName(const Difficulty diff) {
  switch (diff) {
    case Difficulty::Easy:
      return "Easy";
    case Difficulty::Hard:
      return "Hard";
    case Difficulty::Classic:
    default:
      return "Classic";
  }
}

constexpr uint8_t kMine = 1 << 0;
constexpr uint8_t kRevealed = 1 << 1;
constexpr uint8_t kFlagged = 1 << 2;

enum class Status : uint8_t {
  Fresh = 0,
  Playing = 1,
  Won = 2,
  Lost = 3,
};

struct Game {
  uint8_t cell[kColumns][kRows]{};
  uint32_t rng = 1;
  Status status = Status::Fresh;
  Difficulty difficulty = Difficulty::Classic;
  uint8_t totalMines = 10;
};

inline uint32_t nextRandom(uint32_t& state) {
  if (state == 0) state = 0x9E3779B9u;
  state ^= state << 13;
  state ^= state >> 17;
  state ^= state << 5;
  return state;
}

inline bool inside(const int column, const int row) {
  return column >= 0 && column < kColumns && row >= 0 && row < kRows;
}

inline bool has(const Game& game, const int column, const int row, const uint8_t flag) {
  return inside(column, row) && (game.cell[column][row] & flag) != 0;
}

inline void start(Game& game, const uint32_t seed, const Difficulty diff = Difficulty::Classic) {
  for (int column = 0; column < kColumns; ++column) {
    for (int row = 0; row < kRows; ++row) game.cell[column][row] = 0;
  }
  game.rng = seed ? seed : 0x9E3779B9u;
  game.status = Status::Fresh;
  game.difficulty = diff;
  game.totalMines = static_cast<uint8_t>(minesForDifficulty(diff));
}

inline int neighbouringMines(const Game& game, const int column, const int row) {
  int count = 0;
  for (int dc = -1; dc <= 1; ++dc) {
    for (int dr = -1; dr <= 1; ++dr) {
      if (dc == 0 && dr == 0) continue;
      if (has(game, column + dc, row + dr, kMine)) ++count;
    }
  }
  return count;
}

inline void layMines(Game& game, const int safeColumn, const int safeRow) {
  const int target = game.totalMines > 0 && game.totalMines <= 30 ? game.totalMines : 10;
  int placed = 0;
  while (placed < target) {
    const uint32_t roll = nextRandom(game.rng) % static_cast<uint32_t>(kCells);
    const int column = static_cast<int>(roll) % kColumns;
    const int row = static_cast<int>(roll) / kColumns;
    if (game.cell[column][row] & kMine) continue;
    const int dc = column - safeColumn;
    const int dr = row - safeRow;
    if (dc >= -1 && dc <= 1 && dr >= -1 && dr <= 1) continue;
    game.cell[column][row] |= kMine;
    ++placed;
  }
}

inline int flagCount(const Game& game) {
  int count = 0;
  for (int column = 0; column < kColumns; ++column) {
    for (int row = 0; row < kRows; ++row) {
      if (game.cell[column][row] & kFlagged) ++count;
    }
  }
  return count;
}

inline bool allSafeCellsRevealed(const Game& game) {
  for (int column = 0; column < kColumns; ++column) {
    for (int row = 0; row < kRows; ++row) {
      const uint8_t c = game.cell[column][row];
      if ((c & kMine) == 0 && (c & kRevealed) == 0) return false;
    }
  }
  return true;
}

// Iterative flood-fill (stack-safe on embedded tasks; marks revealed on push).
inline void floodFrom(Game& game, const int startColumn, const int startRow) {
  uint8_t queue[kCells][2];
  int head = 0;
  int tail = 0;

  if (game.cell[startColumn][startRow] & (kRevealed | kFlagged)) return;
  game.cell[startColumn][startRow] |= kRevealed;
  queue[tail][0] = static_cast<uint8_t>(startColumn);
  queue[tail][1] = static_cast<uint8_t>(startRow);
  ++tail;

  while (head < tail) {
    const int column = queue[head][0];
    const int row = queue[head][1];
    ++head;

    if (neighbouringMines(game, column, row) != 0) continue;
    for (int dc = -1; dc <= 1; ++dc) {
      for (int dr = -1; dr <= 1; ++dr) {
        if (dc == 0 && dr == 0) continue;
        const int nc = column + dc;
        const int nr = row + dr;
        if (!inside(nc, nr)) continue;
        if (game.cell[nc][nr] & (kRevealed | kFlagged)) continue;
        game.cell[nc][nr] |= kRevealed;
        queue[tail][0] = static_cast<uint8_t>(nc);
        queue[tail][1] = static_cast<uint8_t>(nr);
        ++tail;
      }
    }
  }
}

inline bool canReveal(const Game& game, const int column, const int row) {
  if (!inside(column, row)) return false;
  if (game.status == Status::Won || game.status == Status::Lost) return false;
  return (game.cell[column][row] & (kRevealed | kFlagged)) == 0;
}

inline bool reveal(Game& game, const int column, const int row) {
  if (!canReveal(game, column, row)) return false;

  if (game.status == Status::Fresh) {
    layMines(game, column, row);
    game.status = Status::Playing;
  }

  if (game.cell[column][row] & kMine) {
    game.cell[column][row] |= kRevealed;
    game.status = Status::Lost;
    return true;
  }

  floodFrom(game, column, row);
  if (allSafeCellsRevealed(game)) game.status = Status::Won;
  return true;
}

inline int neighbouringFlags(const Game& game, const int column, const int row) {
  int count = 0;
  for (int dc = -1; dc <= 1; ++dc) {
    for (int dr = -1; dr <= 1; ++dr) {
      if (dc == 0 && dr == 0) continue;
      if (has(game, column + dc, row + dr, kFlagged)) ++count;
    }
  }
  return count;
}

inline bool chord(Game& game, const int column, const int row) {
  if (!inside(column, row)) return false;
  if (game.status != Status::Playing) return false;
  if ((game.cell[column][row] & kRevealed) == 0) return false;
  if (neighbouringFlags(game, column, row) != neighbouringMines(game, column, row)) return false;

  bool changed = false;
  for (int dc = -1; dc <= 1; ++dc) {
    for (int dr = -1; dr <= 1; ++dr) {
      if (dc == 0 && dr == 0) continue;
      if (reveal(game, column + dc, row + dr)) changed = true;
    }
  }
  return changed;
}

inline bool toggleFlag(Game& game, const int column, const int row) {
  if (!inside(column, row)) return false;
  if (game.status == Status::Won || game.status == Status::Lost) return false;
  if (game.cell[column][row] & kRevealed) return false;
  game.cell[column][row] ^= kFlagged;
  return true;
}

inline int minesRemaining(const Game& game) { return static_cast<int>(game.totalMines) - flagCount(game); }

inline bool dig(Game& game, const int column, const int row) {
  if (reveal(game, column, row)) return true;
  return chord(game, column, row);
}

inline bool over(const Game& game) { return game.status == Status::Won || game.status == Status::Lost; }

std::string toJson(const Game& game);
bool fromJson(const std::string& json, Game& out);

}  // namespace minesweeper
