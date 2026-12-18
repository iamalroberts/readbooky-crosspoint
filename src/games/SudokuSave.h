#pragma once

// Sudoku JSON persistence & optional SD puzzle-bank parser (/.crosspoint/games/assets/sudoku/).
// Works on top of CrossPlay's freestanding SudokuCore + SudokuGame (MIT).

#include <string>

#include "SudokuGame.h"

namespace sudoku {

// Parses an 81-character Sudoku line ('0' or '.' for empty, '1'..'9' for clues),
// solves it via the technique solver to verify uniqueness & compute its solution + grade.
bool parseSdPuzzleLine(const std::string& line, Puzzle& out);

// Picks the N-th valid puzzle from an SD text file (one 81-char puzzle per line).
bool pickSdPuzzle(const std::string& fileText, uint32_t index, Puzzle& out);

std::string toJson(const Game& game);
bool fromJson(const std::string& json, Game& out);

}  // namespace sudoku
