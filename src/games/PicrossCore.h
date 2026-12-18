#pragma once

// Picross (Nonogram) core engine (freestanding C++17: no renderer, no Arduino, no storage).
// Adapted from CrossPlay (https://github.com/ma-r-s/crossplay, commit ca367cb8,
// MIT License, Copyright (c) 2026 Mario Ruiz (CrossPlay)).
// Uses ReadBooky's original MIT-licensed PicrossBank.h (30 verified unique & line-solvable
// puzzles) plus optional SD custom puzzles loaded from /.crosspoint/games/assets/picross/.

#include <cstdint>
#include <string>
#include <vector>

#include "PicrossBank.h"

namespace picross {

enum class Cell : uint8_t { Blank = 0, Filled = 1, Crossed = 2, Mistake = 3 };
enum class Rules : uint8_t { Punish = 0, FreeErase = 1 };

int lineRuns(uint16_t bits, int size, uint8_t* out);

struct CustomPuzzle {
  std::string name;
  uint8_t size = 5;
  uint16_t rows[kMaxSize]{};
};

// Parses an optional SD puzzle pack (blocks of "NAME" + N rows of '#' and '.' lines, separated by blank lines).
size_t parseSdPuzzlePack(const std::string& text, std::vector<CustomPuzzle>& out);

class Board {
 public:
  void load(int index);
  void loadCustom(const CustomPuzzle& custom, int customIndex);

  int index() const { return index_; }
  bool isCustom() const { return customActive_; }
  const char* puzzleName() const;
  int size() const { return size_; }

  void setRules(Rules rules) { rules_ = rules; }
  Rules rules() const { return rules_; }

  Cell cell(int row, int col) const;
  bool solid(int row, int col) const;

  int rowClues(int row, uint8_t* out) const;
  int colClues(int col, uint8_t* out) const;

  bool rowSatisfied(int row) const;
  bool colSatisfied(int col) const;

  bool fill(int row, int col);
  bool mark(int row, int col);

  int mistakes() const { return mistakes_; }
  bool solved() const;
  bool touched() const;
  void reset();

  const uint8_t* cells() const { return &cell_[0][0]; }
  void restore(int index, const uint8_t* cells, int mistakes);

 private:
  void autoMark();
  bool inside(int row, int col) const;
  int filledInRow(int row) const;
  int filledInCol(int col) const;
  int solidInRow(int row) const;
  int solidInCol(int col) const;

  int index_ = 0;
  bool customActive_ = false;
  uint8_t size_ = 5;
  uint16_t rows_[kMaxSize]{};
  std::string customName_;
  Rules rules_ = Rules::Punish;
  uint8_t cell_[kMaxSize][kMaxSize]{};
  int mistakes_ = 0;
};

struct Progress {
  uint32_t solved[kProgressWords]{};

  bool isSolved(int index) const;
  void markSolved(int index);
  int solvedCount() const;
  int nextUnsolved() const;
  int nextUnsolvedAtSize(int size) const;
};

std::string toJson(const Board& board, const Progress& progress);
bool fromJson(const std::string& json, Board& board, Progress& progress);

}  // namespace picross
