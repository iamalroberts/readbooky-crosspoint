// Othello (Reversi) core engine (freestanding C++17).
// Adapted from CrossNext (https://github.com/manuelx900/CrossNext, commit 395b54d1, MIT License).

#include "OthelloCore.h"

#include <algorithm>
#include <cstring>

#include "GameStorage.h"

namespace othello {

namespace {

void afterMove(Game& game) {
  game.turn = static_cast<uint8_t>(3 - game.turn);
  game.passed = false;
  if (hasMove(game, game.turn)) return;
  game.turn = static_cast<uint8_t>(3 - game.turn);
  game.passed = true;
  game.over = !hasMove(game, game.turn);
}

}  // namespace

void start(Game& game) {
  game = Game{};
  game.board[27] = kWhite;
  game.board[36] = kWhite;
  game.board[28] = kBlack;
  game.board[35] = kBlack;
  game.turn = kBlack;
  game.over = false;
  game.passed = false;
  game.lastMove = -1;
}

int flips(const Game& game, const int square, const int colour) {
  if (square < 0 || square >= kCells || game.board[square] != kEmpty || (colour != kBlack && colour != kWhite)) {
    return 0;
  }
  int total = 0;
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      if (dx == 0 && dy == 0) continue;
      int x = (square % 8) + dx;
      int y = (square / 8) + dy;
      int count = 0;
      while (x >= 0 && x < 8 && y >= 0 && y < 8 && game.board[y * 8 + x] == 3 - colour) {
        ++count;
        x += dx;
        y += dy;
      }
      if (x >= 0 && x < 8 && y >= 0 && y < 8 && game.board[y * 8 + x] == colour) {
        total += count;
      }
    }
  }
  return total;
}

bool hasMove(const Game& game, const int colour) {
  for (int n = 0; n < kCells; ++n) {
    if (flips(game, n, colour) > 0) return true;
  }
  return false;
}

int disks(const Game& game, const int colour) {
  int count = 0;
  for (uint8_t cell : game.board) {
    if (cell == colour) ++count;
  }
  return count;
}

bool play(Game& game, const int square) {
  if (game.over || flips(game, square, game.turn) == 0) return false;
  const uint8_t colour = game.turn;
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      if (dx == 0 && dy == 0) continue;
      int x = (square % 8) + dx;
      int y = (square / 8) + dy;
      int count = 0;
      while (x >= 0 && x < 8 && y >= 0 && y < 8 && game.board[y * 8 + x] == 3 - colour) {
        ++count;
        x += dx;
        y += dy;
      }
      if (x < 0 || x >= 8 || y < 0 || y >= 8 || game.board[y * 8 + x] != colour) continue;
      for (int n = 1; n <= count; ++n) {
        game.board[((square / 8) + dy * n) * 8 + (square % 8) + dx * n] = colour;
      }
    }
  }
  game.board[square] = colour;
  game.lastMove = static_cast<int8_t>(square);
  afterMove(game);
  return true;
}

int chooseBotMove(const Game& game, const int level) {
  if (game.over) return -1;
  const int colour = game.turn;
  int best = -1;
  int bestScore = -100000;
  for (int n = 0; n < kCells; ++n) {
    const int count = flips(game, n, colour);
    if (count == 0) continue;
    const int x = n % 8;
    const int y = n / 8;
    int value = count + (((x == 0 || x == 7) && (y == 0 || y == 7)) ? 1000 : 0);
    if ((x == 1 || x == 6) && (y == 1 || y == 6)) value -= 80;
    if (x == 0 || x == 7 || y == 0 || y == 7) value += 20;
    if (level <= 0) value = count;
    if (level >= 2) {
      Game after = game;
      play(after, n);
      int reply = 0;
      if (!after.over && after.turn != colour) {
        for (int at = 0; at < kCells; ++at) {
          const int take = flips(after, at, after.turn);
          if (take > 0) {
            const bool corner = (at % 8 == 0 || at % 8 == 7) && (at / 8 == 0 || at / 8 == 7);
            reply = std::max(reply, take + (corner ? 1000 : 0));
          }
        }
      }
      value -= reply;
    }
    if (value > bestScore) {
      bestScore = value;
      best = n;
    }
  }
  return best;
}

bool playBot(Game& game, const int level) {
  const int sq = chooseBotMove(game, level);
  return sq >= 0 ? play(game, sq) : false;
}

std::string toJson(const Game& game, const bool vsCpu, const int cpuLevel) {
  std::string j = "{\"v\":1,\"turn\":" + std::to_string(game.turn);
  j += ",\"over\":";
  j += game.over ? "true" : "false";
  j += ",\"passed\":";
  j += game.passed ? "true" : "false";
  j += ",\"last\":" + std::to_string(game.lastMove);
  j += ",\"cpu\":";
  j += vsCpu ? "true" : "false";
  j += ",\"lvl\":" + std::to_string(cpuLevel);
  j += ",\"board\":\"" + games::bytesToHex(game.board, kCells) + "\"}";
  return j;
}

bool fromJson(const std::string& json, Game& out, bool& vsCpuOut, int& cpuLevelOut) {
  int ver = 0, turn = 1, last = -1, lvl = 1;
  bool over = false, passed = false, vsCpu = false;
  std::string boardHex;
  if (!games::jsonGetInt(json, "v", ver) || ver != 1) return false;
  if (!games::jsonGetInt(json, "turn", turn) || (turn != kBlack && turn != kWhite)) return false;
  if (!games::jsonGetString(json, "board", boardHex)) return false;

  Game tmp{};
  if (!games::hexToBytes(boardHex, tmp.board, kCells)) return false;
  for (uint8_t c : tmp.board) {
    if (c > kWhite) return false;
  }
  if (disks(tmp, kBlack) + disks(tmp, kWhite) < 4) return false;

  games::jsonGetBool(json, "over", over);
  games::jsonGetBool(json, "passed", passed);
  games::jsonGetInt(json, "last", last);
  games::jsonGetBool(json, "cpu", vsCpu);
  games::jsonGetInt(json, "lvl", lvl);

  tmp.turn = static_cast<uint8_t>(turn);
  tmp.over = over || (!hasMove(tmp, kBlack) && !hasMove(tmp, kWhite));
  tmp.passed = passed;
  tmp.lastMove = (last >= -1 && last < kCells) ? static_cast<int8_t>(last) : -1;
  out = tmp;
  vsCpuOut = vsCpu;
  cpuLevelOut = std::max(0, std::min(2, lvl));
  return true;
}

}  // namespace othello
