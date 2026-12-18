#pragma once

// Wordle core engine (freestanding C++17: no renderer, no Arduino, no network).
// Adapted from CrossPlay (https://github.com/ma-r-s/crossplay, commit ca367cb8,
// MIT License, Copyright (c) 2026 Mario Ruiz (CrossPlay)).
// Uses local SCOWL en_US 5-letter fallback word lists (WordleWords.h) with optional
// SD overrides under /.crosspoint/games/assets/wordle/words-5.txt and guesses-5.txt.

#include <cstddef>
#include <cstdint>
#include <string>

namespace wordle {

constexpr int kLetters = 5;
constexpr int kRows = 6;

enum class Mark : uint8_t { Empty = 0, Typed = 1, Absent = 2, Present = 3, Correct = 4 };

// Exact repeated-letter Wordle scoring: greens first, then each remaining occurrence in
// answer can mark at most one yellow occurrence in guess. Both words must be A-Z.
void score(const char* guess, const char* answer, Mark out[kLetters]);
void mergeKey(Mark& key, Mark mark);

// Binary search over a sorted packed 5-byte-per-word uppercase buffer (no separators).
bool isWordPacked(const char* packedList, size_t wordCount, const char* word);

// Default compiled SCOWL en_US fallback dictionary helpers.
size_t defaultAnswerCount();
bool defaultAnswerAt(size_t index, char out[kLetters + 1]);
bool isDefaultAcceptedWord(const char* word);

// Parses newline-delimited 5-letter words from an optional SD dictionary file into a
// sorted packed uppercase buffer (5 bytes per word).
size_t parsePackedWordList(const std::string& rawText, std::string& outPacked);

struct Stats {
  uint32_t played = 0;
  uint32_t won = 0;
  uint32_t streak = 0;
  uint32_t bestStreak = 0;
};

class Game {
 public:
  enum class Status : uint8_t { Playing = 0, Won = 1, Lost = 2 };
  enum class Submit : uint8_t { Short = 0, NotAWord = 1, Scored = 2, Won = 3, Lost = 4, Over = 5 };

  void start(uint32_t puzzleId, const char* answer);
  uint32_t puzzleId() const { return puzzleId_; }
  const char* answer() const { return answer_; }
  Status status() const { return status_; }
  bool over() const { return status_ != Status::Playing; }
  int guesses() const { return count_; }
  const char* guess(int row) const { return rows_[row]; }
  const Mark* marks(int row) const { return marks_[row]; }
  Mark key(char letter) const { return (letter >= 'A' && letter <= 'Z') ? keys_[letter - 'A'] : Mark::Empty; }
  int typed() const { return typed_; }
  const char* typing() const { return typing_; }

  bool type(char letter);
  bool erase();
  Submit submit(bool (*isAccepted)(void* ctx, const char* word), void* ctx);

  std::string toJson(const Stats& stats) const;
  bool fromJson(const std::string& json, Stats& statsOut);

 private:
  void apply(const char* guess);

  uint32_t puzzleId_ = 0;
  char answer_[kLetters + 1]{};
  char rows_[kRows][kLetters + 1]{};
  Mark marks_[kRows][kLetters]{};
  Mark keys_[26]{};
  char typing_[kLetters + 1]{};
  int count_ = 0;
  int typed_ = 0;
  Status status_ = Status::Playing;
};

}  // namespace wordle
