#pragma once

#include <string>

#include "GameUiHelpers.h"
#include "games/WordleCore.h"

namespace games {

class WordleActivity final : public GameActivityBase {
 public:
  WordleActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

 protected:
  const char* gameTitle() const override { return "Wordle"; }
  std::string statusLine() const override;
  void onGameEnter() override;
  void onGameExit() override;
  void saveGameState() override;
  void handleGameTap(int tx, int ty) override;
  void handleGameButtons() override;
  void openGameMenu() override;
  void renderGameBody(const Rect& canvas) override;

 private:
  struct Layout {
    int gridX = 0;
    int gridY = 0;
    int tile = 52;
    int tileGap = 6;
    int kbY = 0;
    int kbRowH = 44;
  };
  Layout layout(const Rect& canvas) const;
  void startNewWord();
  void pressKeyIndex(int row, int col);
  void submitGuess();
  bool isAcceptedWord(const char* word) const;
  static bool acceptTrampoline(void* ctx, const char* word);

  wordle::Game game_;
  wordle::Stats stats_{};
  bool roundRecorded_ = false;
  std::string notice_;

  // Optional SD word overrides (freed cleanly in onGameExit())
  std::string sdAnswersPacked_;
  size_t sdAnswersCount_ = 0;
  std::string sdGuessesPacked_;
  size_t sdGuessesCount_ = 0;

  // Physical-button cursor on the 3-row QWERTY keyboard
  int kbRow_ = 0;
  int kbCol_ = 0;
};

}  // namespace games
