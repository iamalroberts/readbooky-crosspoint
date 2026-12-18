// Picross (Nonogram) core engine (freestanding C++17).
// Adapted from CrossPlay (https://github.com/ma-r-s/crossplay, commit ca367cb8, MIT License).

#include "PicrossCore.h"

#include <cstring>

#include "GameStorage.h"

namespace picross {

namespace {

int popcount32(uint32_t value) {
  int count = 0;
  while (value != 0) {
    value &= value - 1;
    ++count;
  }
  return count;
}

}  // namespace

int lineRuns(const uint16_t bits, const int size, uint8_t* out) {
  int count = 0;
  int run = 0;
  for (int i = 0; i < size; ++i) {
    if ((bits & (uint16_t{1} << i)) != 0) {
      ++run;
    } else if (run != 0) {
      out[count++] = static_cast<uint8_t>(run);
      run = 0;
    }
  }
  if (run != 0) out[count++] = static_cast<uint8_t>(run);
  return count;
}

size_t parseSdPuzzlePack(const std::string& text, std::vector<CustomPuzzle>& out) {
  out.clear();
  size_t pos = 0;
  CustomPuzzle cur;
  int rowIdx = 0;
  auto flush = [&]() {
    if (rowIdx >= 5 && rowIdx <= kMaxSize && rowIdx == cur.size) {
      out.push_back(cur);
    }
    cur = CustomPuzzle{};
    rowIdx = 0;
  };
  while (pos < text.size()) {
    size_t nl = text.find('\n', pos);
    if (nl == std::string::npos) nl = text.size();
    std::string line = text.substr(pos, nl - pos);
    pos = nl + 1;
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    if (line.empty()) {
      flush();
      continue;
    }
    bool isPattern = (line.size() >= 5 && line.size() <= static_cast<size_t>(kMaxSize));
    if (isPattern) {
      for (char ch : line) {
        if (ch != '#' && ch != '.') {
          isPattern = false;
          break;
        }
      }
    }
    if (!isPattern) {
      if (rowIdx > 0) flush();
      cur.name = line.substr(0, 24);
      continue;
    }
    if (rowIdx == 0) {
      cur.size = static_cast<uint8_t>(line.size());
    }
    if (static_cast<int>(line.size()) == cur.size && rowIdx < kMaxSize) {
      uint16_t mask = 0;
      for (size_t c = 0; c < line.size(); ++c) {
        if (line[c] == '#') mask |= static_cast<uint16_t>(1U << c);
      }
      cur.rows[rowIdx++] = mask;
    }
  }
  flush();
  return out.size();
}

bool Board::inside(const int row, const int col) const {
  return row >= 0 && row < size_ && col >= 0 && col < size_;
}

const char* Board::puzzleName() const {
  if (customActive_) return customName_.c_str();
  return kPuzzles[index_].name;
}

void Board::load(const int index) {
  index_ = isPlayable(index) ? index : 0;
  customActive_ = false;
  customName_.clear();
  size_ = kPuzzles[index_].size;
  std::memcpy(rows_, kPuzzles[index_].rows, sizeof(rows_));
  reset();
}

void Board::loadCustom(const CustomPuzzle& custom, const int customIndex) {
  index_ = customIndex;
  customActive_ = true;
  customName_ = custom.name;
  size_ = (custom.size >= 5 && custom.size <= kMaxSize) ? custom.size : 5;
  std::memcpy(rows_, custom.rows, sizeof(rows_));
  reset();
}

void Board::restore(const int index, const uint8_t* cells, const int mistakes) {
  load(index);
  int locked = 0;
  for (int r = 0; r < size_; ++r) {
    for (int c = 0; c < size_; ++c) {
      Cell value = static_cast<Cell>(cells[r * kMaxSize + c]);
      if (value == Cell::Filled && !solid(r, c)) value = Cell::Blank;
      if (value == Cell::Mistake && solid(r, c)) value = Cell::Blank;
      if (value > Cell::Mistake) value = Cell::Blank;
      if (value == Cell::Mistake) ++locked;
      cell_[r][c] = static_cast<uint8_t>(value);
    }
  }
  mistakes_ = mistakes < locked ? locked : mistakes;
}

Cell Board::cell(const int row, const int col) const {
  if (!inside(row, col)) return Cell::Blank;
  return static_cast<Cell>(cell_[row][col]);
}

bool Board::solid(const int row, const int col) const {
  if (!inside(row, col)) return false;
  return (rows_[row] & (uint16_t{1} << col)) != 0;
}

int Board::rowClues(const int row, uint8_t* out) const {
  if (row < 0 || row >= size_) return 0;
  return lineRuns(rows_[row], size_, out);
}

int Board::colClues(const int col, uint8_t* out) const {
  if (col < 0 || col >= size_) return 0;
  uint16_t bits = 0;
  for (int r = 0; r < size_; ++r) {
    if (solid(r, col)) bits |= static_cast<uint16_t>(1U << r);
  }
  return lineRuns(bits, size_, out);
}

int Board::filledInRow(const int row) const {
  int count = 0;
  for (int c = 0; c < size_; ++c) {
    if (static_cast<Cell>(cell_[row][c]) == Cell::Filled) ++count;
  }
  return count;
}

int Board::filledInCol(const int col) const {
  int count = 0;
  for (int r = 0; r < size_; ++r) {
    if (static_cast<Cell>(cell_[r][col]) == Cell::Filled) ++count;
  }
  return count;
}

int Board::solidInRow(const int row) const {
  int count = 0;
  for (int c = 0; c < size_; ++c) {
    if (solid(row, c)) ++count;
  }
  return count;
}

int Board::solidInCol(const int col) const {
  int count = 0;
  for (int r = 0; r < size_; ++r) {
    if (solid(r, col)) ++count;
  }
  return count;
}

bool Board::rowSatisfied(const int row) const {
  if (row < 0 || row >= size_) return false;
  return filledInRow(row) == solidInRow(row);
}

bool Board::colSatisfied(const int col) const {
  if (col < 0 || col >= size_) return false;
  return filledInCol(col) == solidInCol(col);
}

bool Board::fill(const int row, const int col) {
  if (!inside(row, col)) return false;
  const Cell cur = static_cast<Cell>(cell_[row][col]);
  if (cur == Cell::Mistake) return false;
  if (cur == Cell::Filled) {
    cell_[row][col] = static_cast<uint8_t>(Cell::Blank);
    return true;
  }
  if (solid(row, col)) {
    cell_[row][col] = static_cast<uint8_t>(Cell::Filled);
    autoMark();
    return true;
  }
  if (rules_ == Rules::Punish) {
    cell_[row][col] = static_cast<uint8_t>(Cell::Mistake);
    ++mistakes_;
    return true;
  }
  cell_[row][col] = static_cast<uint8_t>(Cell::Crossed);
  return true;
}

void Board::autoMark() {
  for (int r = 0; r < size_; ++r) {
    if (!rowSatisfied(r)) continue;
    for (int c = 0; c < size_; ++c) {
      if (static_cast<Cell>(cell_[r][c]) == Cell::Blank) {
        cell_[r][c] = static_cast<uint8_t>(Cell::Crossed);
      }
    }
  }
  for (int c = 0; c < size_; ++c) {
    if (!colSatisfied(c)) continue;
    for (int r = 0; r < size_; ++r) {
      if (static_cast<Cell>(cell_[r][c]) == Cell::Blank) {
        cell_[r][c] = static_cast<uint8_t>(Cell::Crossed);
      }
    }
  }
}

bool Board::mark(const int row, const int col) {
  if (!inside(row, col)) return false;
  const Cell cur = static_cast<Cell>(cell_[row][col]);
  if (cur == Cell::Filled || cur == Cell::Mistake) return false;
  cell_[row][col] = static_cast<uint8_t>(cur == Cell::Crossed ? Cell::Blank : Cell::Crossed);
  return true;
}

bool Board::solved() const {
  for (int r = 0; r < size_; ++r) {
    for (int c = 0; c < size_; ++c) {
      if (solid(r, c) && static_cast<Cell>(cell_[r][c]) != Cell::Filled) return false;
    }
  }
  return true;
}

bool Board::touched() const {
  for (int r = 0; r < size_; ++r) {
    for (int c = 0; c < size_; ++c) {
      if (static_cast<Cell>(cell_[r][c]) != Cell::Blank) return true;
    }
  }
  return false;
}

void Board::reset() {
  mistakes_ = 0;
  std::memset(cell_, 0, sizeof(cell_));
}

bool Progress::isSolved(const int index) const {
  if (!isPlayable(index)) return false;
  return (solved[index / 32] & (uint32_t{1} << (index % 32))) != 0;
}

void Progress::markSolved(const int index) {
  if (!isPlayable(index)) return;
  solved[index / 32] |= uint32_t{1} << (index % 32);
}

int Progress::solvedCount() const {
  int total = 0;
  for (int w = 0; w < kProgressWords; ++w) total += popcount32(solved[w]);
  return total;
}

int Progress::nextUnsolved() const {
  for (int i = 0; i < kPuzzleCount; ++i) {
    if (!isSolved(i)) return i;
  }
  return kPuzzleCount - 1;
}

int Progress::nextUnsolvedAtSize(const int size) const {
  for (int i = 0; i < kPuzzleCount; ++i) {
    if (kPuzzles[i].size == size && !isSolved(i)) return i;
  }
  return -1;
}

std::string toJson(const Board& board, const Progress& progress) {
  std::string j = "{\"v\":1,\"idx\":" + std::to_string(board.index());
  j += ",\"rules\":" + std::to_string(static_cast<int>(board.rules()));
  j += ",\"mistakes\":" + std::to_string(board.mistakes());
  j += ",\"prog\":" + std::to_string(progress.solved[0]);
  j += ",\"cells\":\"" + games::bytesToHex(board.cells(), kMaxSize * kMaxSize) + "\"}";
  return j;
}

bool fromJson(const std::string& json, Board& board, Progress& progress) {
  int ver = 0, idx = 0, rules = 0, mistakes = 0;
  uint32_t prog = 0;
  std::string cellsHex;
  if (!games::jsonGetInt(json, "v", ver) || ver != 1) return false;
  if (!games::jsonGetInt(json, "idx", idx) || !isPlayable(idx)) return false;
  if (!games::jsonGetString(json, "cells", cellsHex)) return false;
  uint8_t cells[kMaxSize * kMaxSize]{};
  if (!games::hexToBytes(cellsHex, cells, sizeof(cells))) return false;
  games::jsonGetInt(json, "rules", rules);
  games::jsonGetInt(json, "mistakes", mistakes);
  games::jsonGetUint32(json, "prog", prog);

  board.setRules(rules == 1 ? Rules::FreeErase : Rules::Punish);
  board.restore(idx, cells, mistakes);
  progress = Progress{};
  progress.solved[0] = prog;
  return true;
}

}  // namespace picross
