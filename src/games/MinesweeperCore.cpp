// Minesweeper JSON persistence (freestanding C++17).
// Adapted from CrossPlay (ma-r-s/crossplay, commit ca367cb8, MIT License).

#include "MinesweeperCore.h"

#include "GameStorage.h"

namespace minesweeper {

std::string toJson(const Game& game) {
  uint8_t flat[kCells];
  for (int c = 0; c < kColumns; ++c) {
    for (int r = 0; r < kRows; ++r) {
      flat[c * kRows + r] = game.cell[c][r];
    }
  }
  std::string j = "{\"v\":1,\"diff\":";
  j += std::to_string(static_cast<int>(game.difficulty));
  j += ",\"mines\":" + std::to_string(game.totalMines);
  j += ",\"status\":" + std::to_string(static_cast<int>(game.status));
  j += ",\"rng\":" + std::to_string(game.rng);
  j += ",\"cells\":\"" + games::bytesToHex(flat, kCells) + "\"}";
  return j;
}

bool fromJson(const std::string& json, Game& out) {
  int ver = 0;
  int diff = 1;
  int mines = 10;
  int status = 0;
  uint32_t rng = 1;
  std::string cellsHex;

  if (!games::jsonGetInt(json, "v", ver) || ver != 1) return false;
  if (!games::jsonGetInt(json, "diff", diff) || diff < 0 || diff > 2) return false;
  if (!games::jsonGetInt(json, "mines", mines) || mines < 1 || mines > 30) return false;
  if (!games::jsonGetInt(json, "status", status) || status < 0 || status > 3) return false;
  if (!games::jsonGetUint32(json, "rng", rng)) return false;
  if (!games::jsonGetString(json, "cells", cellsHex)) return false;

  uint8_t flat[kCells]{};
  if (!games::hexToBytes(cellsHex, flat, kCells)) return false;
  for (uint8_t b : flat) {
    if ((b & ~(kMine | kRevealed | kFlagged)) != 0) return false;
  }

  Game tmp{};
  tmp.difficulty = static_cast<Difficulty>(diff);
  tmp.totalMines = static_cast<uint8_t>(mines);
  tmp.status = static_cast<Status>(status);
  tmp.rng = rng ? rng : 1;
  for (int c = 0; c < kColumns; ++c) {
    for (int r = 0; r < kRows; ++r) {
      tmp.cell[c][r] = flat[c * kRows + r];
    }
  }
  out = tmp;
  return true;
}

}  // namespace minesweeper
