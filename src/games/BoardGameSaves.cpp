#include "BoardGameSaves.h"

#include <cstring>

#include "GameStorage.h"

namespace games {

std::string connectFourToJson(const connectfour::Game& game, const bool vsCpu) {
  uint8_t flat[connectfour::kCells];
  for (int c = 0; c < connectfour::kColumns; ++c) {
    for (int r = 0; r < connectfour::kRows; ++r) {
      flat[c * connectfour::kRows + r] = game.cell[c][r];
    }
  }
  std::string j = "{\"v\":1,\"turn\":" + std::to_string(game.turn);
  j += ",\"out\":" + std::to_string(static_cast<int>(game.outcome));
  j += ",\"lc\":" + std::to_string(game.lastColumn);
  j += ",\"lr\":" + std::to_string(game.lastRow);
  j += ",\"cpu\":";
  j += vsCpu ? "true" : "false";
  j += ",\"cells\":\"" + bytesToHex(flat, connectfour::kCells) + "\"}";
  return j;
}

bool connectFourFromJson(const std::string& json, connectfour::Game& out, bool& vsCpuOut) {
  int ver = 0, turn = 1, outcome = 0, lc = -1, lr = -1;
  bool vsCpu = false;
  std::string hex;
  if (!jsonGetInt(json, "v", ver) || ver != 1) return false;
  if (!jsonGetInt(json, "turn", turn) || (turn != connectfour::kLight && turn != connectfour::kDark)) return false;
  if (!jsonGetInt(json, "out", outcome) || outcome < 0 || outcome > 3) return false;
  if (!jsonGetString(json, "cells", hex)) return false;

  uint8_t flat[connectfour::kCells]{};
  if (!hexToBytes(hex, flat, connectfour::kCells)) return false;
  for (uint8_t b : flat) {
    if (b > connectfour::kDark) return false;
  }

  jsonGetInt(json, "lc", lc);
  jsonGetInt(json, "lr", lr);
  jsonGetBool(json, "cpu", vsCpu);

  connectfour::Game tmp{};
  for (int c = 0; c < connectfour::kColumns; ++c) {
    for (int r = 0; r < connectfour::kRows; ++r) {
      tmp.cell[c][r] = flat[c * connectfour::kRows + r];
    }
  }
  tmp.turn = static_cast<uint8_t>(turn);
  tmp.outcome = static_cast<connectfour::Outcome>(outcome);
  tmp.lastColumn = (lc >= -1 && lc < connectfour::kColumns) ? static_cast<int8_t>(lc) : connectfour::kNoColumn;
  tmp.lastRow = (lr >= -1 && lr < connectfour::kRows) ? static_cast<int8_t>(lr) : connectfour::kNoColumn;
  out = tmp;
  vsCpuOut = vsCpu;
  return true;
}

std::string checkersToJson(const checkers::Game& game, const bool vsCpu) {
  std::string j = "{\"v\":1,\"turn\":" + std::to_string(game.turn);
  j += ",\"idle\":" + std::to_string(game.idlePlies);
  j += ",\"cpu\":";
  j += vsCpu ? "true" : "false";
  j += ",\"cells\":\"" + bytesToHex(game.cell, checkers::kCells) + "\"}";
  return j;
}

bool checkersFromJson(const std::string& json, checkers::Game& out, bool& vsCpuOut) {
  int ver = 0, turn = 0, idle = 0;
  bool vsCpu = false;
  std::string hex;
  if (!jsonGetInt(json, "v", ver) || ver != 1) return false;
  if (!jsonGetInt(json, "turn", turn) || (turn != checkers::kLight && turn != checkers::kDarkSeat)) return false;
  if (!jsonGetString(json, "cells", hex)) return false;

  checkers::Game tmp{};
  if (!hexToBytes(hex, tmp.cell, checkers::kCells)) return false;
  for (uint8_t b : tmp.cell) {
    if ((b & ~(checkers::kPiece | checkers::kDark | checkers::kKing)) != 0) return false;
  }
  jsonGetInt(json, "idle", idle);
  jsonGetBool(json, "cpu", vsCpu);
  tmp.turn = static_cast<uint8_t>(turn);
  tmp.idlePlies = static_cast<uint8_t>(idle >= 0 && idle <= 255 ? idle : 0);
  tmp.pad0 = 0;
  out = tmp;
  vsCpuOut = vsCpu;
  return true;
}

std::string solitaireToJson(const solitaire::Game& game) {
  solitaire::Game::Save s{};
  game.save(s);
  std::string j = "{\"v\":1,\"seed\":" + std::to_string(s.seed);
  j += ",\"moves\":" + std::to_string(s.moves);
  j += ",\"draw3\":";
  j += s.drawThree ? "true" : "false";
  j += ",\"counts\":\"" + bytesToHex(s.counts, solitaire::kPileCount) + "\"";
  j += ",\"piles\":\"" +
       bytesToHex(&s.piles[0][0], solitaire::kPileCount * solitaire::kPileCapacity) + "\"}";
  return j;
}

bool solitaireFromJson(const std::string& json, solitaire::Game& out) {
  int ver = 0, moves = 0;
  uint32_t seed = 0;
  bool draw3 = false;
  std::string countsHex, pilesHex;
  if (!jsonGetInt(json, "v", ver) || ver != 1) return false;
  if (!jsonGetUint32(json, "seed", seed)) return false;
  if (!jsonGetString(json, "counts", countsHex)) return false;
  if (!jsonGetString(json, "piles", pilesHex)) return false;

  solitaire::Game::Save s{};
  if (!hexToBytes(countsHex, s.counts, solitaire::kPileCount)) return false;
  if (!hexToBytes(pilesHex, &s.piles[0][0], solitaire::kPileCount * solitaire::kPileCapacity)) return false;
  jsonGetInt(json, "moves", moves);
  jsonGetBool(json, "draw3", draw3);
  s.seed = seed;
  s.moves = static_cast<uint16_t>(moves >= 0 && moves <= 65535 ? moves : 0);
  s.drawThree = draw3;
  return out.restore(s);
}

std::string chessToJson(const chess::Position& pos, const bool vsCpu, const int lastFrom, const int lastTo) {
  char fen[128]{};
  chess::positionToFen(pos, fen);
  std::string j = "{\"v\":1,\"fen\":\"" + jsonEscape(fen) + "\"";
  j += ",\"cpu\":";
  j += vsCpu ? "true" : "false";
  j += ",\"lf\":" + std::to_string(lastFrom);
  j += ",\"lt\":" + std::to_string(lastTo) + "}";
  return j;
}

bool chessFromJson(const std::string& json, chess::Position& posOut, bool& vsCpuOut, int& lastFromOut, int& lastToOut) {
  int ver = 0, lf = -1, lt = -1;
  bool vsCpu = false;
  std::string fen;
  if (!jsonGetInt(json, "v", ver) || ver != 1) return false;
  if (!jsonGetString(json, "fen", fen)) return false;

  chess::Position tmp{};
  if (!chess::parseFen(fen.c_str(), tmp)) return false;
  jsonGetBool(json, "cpu", vsCpu);
  jsonGetInt(json, "lf", lf);
  jsonGetInt(json, "lt", lt);
  posOut = tmp;
  vsCpuOut = vsCpu;
  lastFromOut = (lf >= 0 && lf < 64) ? lf : -1;
  lastToOut = (lt >= 0 && lt < 64) ? lt : -1;
  return true;
}

}  // namespace games
