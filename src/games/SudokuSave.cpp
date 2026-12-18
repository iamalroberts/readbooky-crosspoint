#include "SudokuSave.h"

#include <cstring>

#include "GameStorage.h"

namespace sudoku {

bool parseSdPuzzleLine(const std::string& line, Puzzle& out) {
  uint8_t given[kCells]{};
  int count = 0;
  int clues = 0;
  for (const char ch : line) {
    if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') continue;
    if (count >= kCells) return false;
    if (ch == '.' || ch == '0') {
      given[count++] = 0;
    } else if (ch >= '1' && ch <= '9') {
      given[count++] = static_cast<uint8_t>(ch - '0');
      ++clues;
    } else {
      return false;
    }
  }
  if (count != kCells || clues < 17) return false;

  Grid grid{};
  if (!load(grid, given)) return false;
  const SolveReport rep = solve(grid, Technique::Swordfish);
  if (!rep.solved || rep.broken) return false;

  out = Puzzle{};
  std::memcpy(out.given, given, kCells);
  std::memcpy(out.solution, grid.value, kCells);
  out.hardest = rep.hardest;
  out.level = levelOf(rep.hardest);
  out.clues = static_cast<uint8_t>(clues);
  out.seed = 0;
  return true;
}

bool pickSdPuzzle(const std::string& fileText, const uint32_t index, Puzzle& out) {
  if (fileText.empty()) return false;
  uint32_t validLines = 0;
  size_t pos = 0;
  while (pos < fileText.size()) {
    size_t nl = fileText.find('\n', pos);
    if (nl == std::string::npos) nl = fileText.size();
    const std::string line = fileText.substr(pos, nl - pos);
    pos = nl + 1;
    if (line.size() >= 81) ++validLines;
  }
  if (validLines == 0) return false;

  const uint32_t target = index % validLines;
  uint32_t seen = 0;
  pos = 0;
  while (pos < fileText.size()) {
    size_t nl = fileText.find('\n', pos);
    if (nl == std::string::npos) nl = fileText.size();
    const std::string line = fileText.substr(pos, nl - pos);
    pos = nl + 1;
    if (line.size() < 81) continue;
    if (seen == target) {
      return parseSdPuzzleLine(line, out);
    }
    ++seen;
  }
  return false;
}

std::string toJson(const Game& game) {
  uint8_t notesBytes[kCells * 2];
  for (int i = 0; i < kCells; ++i) {
    notesBytes[i * 2] = static_cast<uint8_t>(game.note[i] & 0xFF);
    notesBytes[i * 2 + 1] = static_cast<uint8_t>((game.note[i] >> 8) & 0xFF);
  }
  std::string j = "{\"v\":1,\"lvl\":";
  j += std::to_string(static_cast<int>(game.puzzle.level));
  j += ",\"hard\":" + std::to_string(static_cast<int>(game.puzzle.hardest));
  j += ",\"clues\":" + std::to_string(game.puzzle.clues);
  j += ",\"seed\":" + std::to_string(game.puzzle.seed);
  j += ",\"armed\":" + std::to_string(game.armed);
  j += ",\"hints\":" + std::to_string(game.hintsUsed);
  j += ",\"solved\":" + std::to_string(game.solvedFlag);
  j += ",\"given\":\"" + games::bytesToHex(game.puzzle.given, kCells) + "\"";
  j += ",\"sol\":\"" + games::bytesToHex(game.puzzle.solution, kCells) + "\"";
  j += ",\"entry\":\"" + games::bytesToHex(game.entry, kCells) + "\"";
  j += ",\"notes\":\"" + games::bytesToHex(notesBytes, kCells * 2) + "\"}";
  return j;
}

bool fromJson(const std::string& json, Game& out) {
  int ver = 0, lvl = 0, hard = 0, clues = 0, armed = 1, hints = 0, solved = 0;
  uint32_t seed = 0;
  std::string givenHex, solHex, entryHex, notesHex;
  if (!games::jsonGetInt(json, "v", ver) || ver != 1) return false;
  if (!games::jsonGetInt(json, "lvl", lvl) || lvl < 0 || lvl >= kLevelCount) return false;
  if (!games::jsonGetString(json, "given", givenHex)) return false;
  if (!games::jsonGetString(json, "sol", solHex)) return false;
  if (!games::jsonGetString(json, "entry", entryHex)) return false;
  if (!games::jsonGetString(json, "notes", notesHex)) return false;

  Game tmp{};
  if (!games::hexToBytes(givenHex, tmp.puzzle.given, kCells)) return false;
  if (!games::hexToBytes(solHex, tmp.puzzle.solution, kCells)) return false;
  if (!games::hexToBytes(entryHex, tmp.entry, kCells)) return false;
  uint8_t notesBytes[kCells * 2]{};
  if (!games::hexToBytes(notesHex, notesBytes, kCells * 2)) return false;

  for (int i = 0; i < kCells; ++i) {
    if (tmp.puzzle.given[i] > 9 || tmp.puzzle.solution[i] < 1 || tmp.puzzle.solution[i] > 9 || tmp.entry[i] > 9) {
      return false;
    }
    tmp.note[i] = static_cast<Mask>((static_cast<uint16_t>(notesBytes[i * 2]) |
                                     (static_cast<uint16_t>(notesBytes[i * 2 + 1]) << 8)) &
                                    kAllDigits);
  }
  games::jsonGetInt(json, "hard", hard);
  games::jsonGetInt(json, "clues", clues);
  games::jsonGetUint32(json, "seed", seed);
  games::jsonGetInt(json, "armed", armed);
  games::jsonGetInt(json, "hints", hints);
  games::jsonGetInt(json, "solved", solved);

  tmp.puzzle.level = static_cast<Level>(lvl);
  tmp.puzzle.hardest = static_cast<Technique>(hard >= 0 && hard < kTechniqueCount ? hard : 0);
  tmp.puzzle.clues = static_cast<uint8_t>(clues);
  tmp.puzzle.seed = seed;
  tmp.armed = static_cast<uint8_t>(armed >= 1 && armed <= 9 ? armed : 1);
  tmp.hintsUsed = static_cast<uint8_t>(hints >= 0 ? hints : 0);
  tmp.solvedFlag = (solved != 0 || isSolved(tmp)) ? 1 : 0;
  out = tmp;
  return true;
}

}  // namespace sudoku
