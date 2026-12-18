#include "WordleActivity.h"

#include <GfxRenderer.h>

#include <algorithm>
#include <cstring>

#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "fontIds.h"

namespace games {

namespace {
constexpr const char* kKbRow0 = "QWERTYUIOP";  // 10 keys
constexpr const char* kKbRow1 = "ASDFGHJKL";   // 9 keys
constexpr const char* kKbRow2 = "ZXCVBNM";     // 7 letter keys + ENT (col 0) + DEL (col 8) = 9 slots

int rowKeyCount(const int row) {
  if (row == 0) return 10;
  return 9;
}
}  // namespace

WordleActivity::WordleActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : GameActivityBase("Wordle", "wordle", renderer, mappedInput) {}

std::string WordleActivity::statusLine() const {
  if (game_.status() == wordle::Game::Status::Won) {
    return "SOLVED in " + std::to_string(game_.guesses()) + "/6 | Streak " + std::to_string(stats_.streak);
  }
  if (game_.status() == wordle::Game::Status::Lost) {
    return std::string("Answer: ") + game_.answer() + " | Streak 0";
  }
  return "Try " + std::to_string(game_.guesses() + 1) + "/6 | Streak " + std::to_string(stats_.streak);
}

void WordleActivity::onGameEnter() {
  // Load optional SD word packs if present (fallback to compiled SCOWL en_US tables)
  std::string rawAsset;
  if (loadGameAssetText("wordle/words-5.txt", rawAsset, 64 * 1024)) {
    sdAnswersCount_ = wordle::parsePackedWordList(rawAsset, sdAnswersPacked_);
  }
  rawAsset.clear();
  if (loadGameAssetText("wordle/guesses-5.txt", rawAsset, 96 * 1024)) {
    sdGuessesCount_ = wordle::parsePackedWordList(rawAsset, sdGuessesPacked_);
  }
  rawAsset.clear();
  rawAsset.shrink_to_fit();

  std::string raw;
  if (loadGameJson(gameId_, raw)) {
    if (game_.fromJson(raw, stats_)) {
      roundRecorded_ = game_.over();
      return;
    }
    quarantineCorruptGameSave(gameId_);
  }
  startNewWord();
}

void WordleActivity::onGameExit() {
  sdAnswersPacked_.clear();
  sdAnswersPacked_.shrink_to_fit();
  sdAnswersCount_ = 0;
  sdGuessesPacked_.clear();
  sdGuessesPacked_.shrink_to_fit();
  sdGuessesCount_ = 0;
}

void WordleActivity::saveGameState() { saveGameJson(gameId_, game_.toJson(stats_)); }

bool WordleActivity::isAcceptedWord(const char* word) const {
  if (sdGuessesCount_ > 0 && wordle::isWordPacked(sdGuessesPacked_.data(), sdGuessesCount_, word)) return true;
  if (sdAnswersCount_ > 0 && wordle::isWordPacked(sdAnswersPacked_.data(), sdAnswersCount_, word)) return true;
  return wordle::isDefaultAcceptedWord(word);
}

bool WordleActivity::acceptTrampoline(void* ctx, const char* word) {
  return static_cast<const WordleActivity*>(ctx)->isAcceptedWord(word);
}

void WordleActivity::startNewWord() {
  const uint32_t seed = nextHardwareSeed();
  char answer[wordle::kLetters + 1] = "CRANE";
  if (sdAnswersCount_ > 0) {
    const size_t idx = seed % sdAnswersCount_;
    std::memcpy(answer, sdAnswersPacked_.data() + idx * wordle::kLetters, wordle::kLetters);
    answer[wordle::kLetters] = '\0';
  } else {
    wordle::defaultAnswerAt(seed, answer);
  }
  game_.start(seed & 0xFFFFU, answer);
  roundRecorded_ = false;
  notice_.clear();
  saveGameState();
  requestCleanRefresh(false);
}

WordleActivity::Layout WordleActivity::layout(const Rect& canvas) const {
  Layout l;
  const int legendH = 22;
  const int kbH = 150;
  const int availH = std::max(180, canvas.height - legendH - kbH - 12);
  const int tileByH = (availH - l.tileGap * 5) / 6;
  const int tileByW = (canvas.width - 24 - l.tileGap * 4) / 5;
  l.tile = std::max(32, std::min(62, std::min(tileByH, tileByW)));
  const int gridW = l.tile * 5 + l.tileGap * 4;
  const int gridH = l.tile * 6 + l.tileGap * 5;
  l.gridX = canvas.x + (canvas.width - gridW) / 2;
  l.gridY = canvas.y + 4;
  l.kbY = l.gridY + gridH + legendH + 10;
  l.kbRowH = std::max(38, std::min(48, (canvas.y + canvas.height - l.kbY - 12) / 3));
  return l;
}

void WordleActivity::submitGuess() {
  const auto res = game_.submit(&WordleActivity::acceptTrampoline, this);
  if (res == wordle::Game::Submit::Short) {
    notice_ = "Type 5 letters first";
    requestUpdate();
    return;
  }
  if (res == wordle::Game::Submit::NotAWord) {
    notice_ = std::string("Not in word list: ") + game_.typing();
    requestUpdate();
    return;
  }
  notice_.clear();
  if ((res == wordle::Game::Submit::Won || res == wordle::Game::Submit::Lost) && !roundRecorded_) {
    roundRecorded_ = true;
    ++stats_.played;
    if (res == wordle::Game::Submit::Won) {
      ++stats_.won;
      ++stats_.streak;
      if (stats_.streak > stats_.bestStreak) stats_.bestStreak = stats_.streak;
    } else {
      stats_.streak = 0;
    }
  }
  saveGameState();

  if (res == wordle::Game::Submit::Won || res == wordle::Game::Submit::Lost) {
    refreshPolicy_.forceCleanNext(false);
    const char* opts[] = {"New Word", "View Board"};
    const std::string title = (res == wordle::Game::Submit::Won) ? "Word Solved!" : "Out of Tries";
    const std::string msg =
        (res == wordle::Game::Submit::Won)
            ? ("Solved " + std::string(game_.answer()) + " in " + std::to_string(game_.guesses()) + "/6. Streak: " +
               std::to_string(stats_.streak))
            : ("The word was " + std::string(game_.answer()) + ". Won: " + std::to_string(stats_.won) + "/" +
               std::to_string(stats_.played));
    popup_.showMessage(title.c_str(), msg.c_str(), opts, 2, 0, [this](const int idx) {
      if (idx == 0) startNewWord();
      else requestUpdate();
    });
  }
  requestUpdate();
}

void WordleActivity::pressKeyIndex(const int row, const int col) {
  if (game_.over()) {
    startNewWord();
    return;
  }
  if (row == 0 && col >= 0 && col < 10) {
    if (game_.type(kKbRow0[col])) {
      notice_.clear();
      requestUpdate();
    }
  } else if (row == 1 && col >= 0 && col < 9) {
    if (game_.type(kKbRow1[col])) {
      notice_.clear();
      requestUpdate();
    }
  } else if (row == 2) {
    if (col == 0) {
      submitGuess();
    } else if (col == 8) {
      if (game_.erase()) {
        notice_.clear();
        requestUpdate();
      }
    } else if (col >= 1 && col <= 7) {
      if (game_.type(kKbRow2[col - 1])) {
        notice_.clear();
        requestUpdate();
      }
    }
  }
}

void WordleActivity::handleGameTap(const int tx, const int ty) {
  const int tb = hitTestGameToolbar(renderer, tx, ty, 3);
  if (tb >= 0) {
    haptic_feedback::touchAction();
    if (tb == 0) submitGuess();
    else if (tb == 1) {
      if (game_.erase()) requestUpdate();
    } else if (tb == 2) {
      startNewWord();
    }
    return;
  }

  const Rect canvas = computeGameCanvas(renderer);
  const Layout l = layout(canvas);
  const int rowGap = 5;
  for (int r = 0; r < 3; ++r) {
    const int ry = l.kbY + r * (l.kbRowH + rowGap);
    if (ty < ry || ty >= ry + l.kbRowH) continue;
    const int n = rowKeyCount(r);
    const int keyGap = 4;
    const int sideInset = (r == 1) ? 18 : 0;
    const int rowX = canvas.x + sideInset;
    const int rowW = std::max(40, canvas.width - sideInset * 2);
    const int keyW = (rowW - keyGap * (n - 1)) / n;
    for (int c = 0; c < n; ++c) {
      const int kx = rowX + c * (keyW + keyGap);
      if (tx >= kx && tx < kx + keyW) {
        kbRow_ = r;
        kbCol_ = c;
        haptic_feedback::touchAction();
        pressKeyIndex(r, c);
        return;
      }
    }
  }
}

void WordleActivity::handleGameButtons() {
  if (mappedInput.wasPressed(MappedInputManager::Button::Left)) {
    const int n = rowKeyCount(kbRow_);
    kbCol_ = (kbCol_ + n - 1) % n;
    requestUpdate();
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Right)) {
    const int n = rowKeyCount(kbRow_);
    kbCol_ = (kbCol_ + 1) % n;
    requestUpdate();
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Up)) {
    kbRow_ = (kbRow_ + 2) % 3;
    kbCol_ = std::min(kbCol_, rowKeyCount(kbRow_) - 1);
    requestUpdate();
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Down)) {
    kbRow_ = (kbRow_ + 1) % 3;
    kbCol_ = std::min(kbCol_, rowKeyCount(kbRow_) - 1);
    requestUpdate();
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    pressKeyIndex(kbRow_, kbCol_);
  }
}

void WordleActivity::openGameMenu() {
  const std::string statLine = "Played: " + std::to_string(stats_.played) + " | Won: " + std::to_string(stats_.won) +
                               " | Best: " + std::to_string(stats_.bestStreak);
  const char* opts[] = {"New Word", "Full Refresh", "Back to Games"};
  popup_.show("Wordle", statLine.c_str(), opts, 3, 0, [this](const int idx) {
    if (idx == 0) startNewWord();
    else if (idx == 1) requestCleanRefresh(true);
    else if (idx == 2) finish();
  });
  requestUpdate();
}

void WordleActivity::renderGameBody(const Rect& canvas) {
  const Layout l = layout(canvas);

  // Draw 6x5 guess grid with unmistakable monochrome encodings (solid=Correct, double-box=Present, dither=Absent)
  for (int r = 0; r < wordle::kRows; ++r) {
    for (int c = 0; c < wordle::kLetters; ++c) {
      const int x = l.gridX + c * (l.tile + l.tileGap);
      const int y = l.gridY + r * (l.tile + l.tileGap);
      const Rect tr{x, y, l.tile, l.tile};

      char ch = '\0';
      wordle::Mark mk = wordle::Mark::Empty;
      if (r < game_.guesses()) {
        ch = game_.guess(r)[c];
        mk = game_.marks(r)[c];
      } else if (r == game_.guesses() && !game_.over() && c < game_.typed()) {
        ch = game_.typing()[c];
        mk = wordle::Mark::Typed;
      }

      if (mk == wordle::Mark::Correct) {
        renderer.fillRoundedRect(x, y, l.tile, l.tile, 5, Color::Black);
      } else if (mk == wordle::Mark::Present) {
        renderer.fillRoundedRect(x, y, l.tile, l.tile, 5, Color::White);
        renderer.drawRoundedRect(x, y, l.tile, l.tile, 3, 5, true);
        renderer.drawRect(x + 5, y + 5, l.tile - 10, l.tile - 10, true);
      } else if (mk == wordle::Mark::Absent) {
        renderer.fillRectDither(x + 2, y + 2, l.tile - 4, l.tile - 4, Color::LightGray);
        renderer.drawRoundedRect(x, y, l.tile, l.tile, 1, 5, true);
      } else if (mk == wordle::Mark::Typed) {
        renderer.drawRoundedRect(x, y, l.tile, l.tile, 2, 5, true);
      } else {
        renderer.drawRoundedRect(x, y, l.tile, l.tile, 1, 5, true);
      }

      if (ch != '\0') {
        char buf[2] = {ch, '\0'};
        drawCenteredTextInRect(renderer, tr, NOTOSANS_18_FONT_ID, buf, mk != wordle::Mark::Correct,
                               EpdFontFamily::BOLD);
      }
    }
  }

  // Notice or monochrome legend line
  const int legendY = l.gridY + (l.tile * 6 + l.tileGap * 5) + 4;
  const std::string legend =
      notice_.empty() ? "SOLID=Exact  DOUBLE=In Word  SHADE=Miss" : notice_;
  drawCenteredTextInRect(renderer, Rect{canvas.x, legendY, canvas.width, 22}, SMALL_FONT_ID, legend.c_str(), true,
                         notice_.empty() ? EpdFontFamily::REGULAR : EpdFontFamily::BOLD);

  // 3-row touch QWERTY keyboard
  const int rowGap = 5;
  for (int r = 0; r < 3; ++r) {
    const int ry = l.kbY + r * (l.kbRowH + rowGap);
    const int n = rowKeyCount(r);
    const int keyGap = 4;
    const int sideInset = (r == 1) ? 18 : 0;
    const int rowX = canvas.x + sideInset;
    const int rowW = std::max(40, canvas.width - sideInset * 2);
    const int keyW = (rowW - keyGap * (n - 1)) / n;

    for (int c = 0; c < n; ++c) {
      const int kx = rowX + c * (keyW + keyGap);
      const Rect kr{kx, ry, keyW, l.kbRowH};
      char label[6]{};
      wordle::Mark mk = wordle::Mark::Empty;

      if (r == 0) {
        label[0] = kKbRow0[c];
        mk = game_.key(label[0]);
      } else if (r == 1) {
        label[0] = kKbRow1[c];
        mk = game_.key(label[0]);
      } else {
        if (c == 0) std::strcpy(label, "OK");
        else if (c == 8) std::strcpy(label, "DEL");
        else {
          label[0] = kKbRow2[c - 1];
          mk = game_.key(label[0]);
        }
      }

      if (mk == wordle::Mark::Correct) {
        renderer.fillRoundedRect(kx, ry, keyW, l.kbRowH, 4, Color::Black);
      } else if (mk == wordle::Mark::Present) {
        renderer.drawRoundedRect(kx, ry, keyW, l.kbRowH, 2, 4, true);
        renderer.drawRect(kx + 4, ry + 4, keyW - 8, l.kbRowH - 8, true);
      } else if (mk == wordle::Mark::Absent) {
        renderer.fillRectDither(kx + 1, ry + 1, keyW - 2, l.kbRowH - 2, Color::LightGray);
        renderer.drawRoundedRect(kx, ry, keyW, l.kbRowH, 1, 4, true);
      } else {
        renderer.drawRoundedRect(kx, ry, keyW, l.kbRowH, 1, 4, true);
      }

      if (r == kbRow_ && c == kbCol_) {
        drawThickFocusRect(renderer, kx, ry, keyW, l.kbRowH, 2, mk != wordle::Mark::Correct);
      }
      drawCenteredTextInRect(renderer, kr, SMALL_FONT_ID, label, mk != wordle::Mark::Correct, EpdFontFamily::BOLD);
    }
  }

  const ToolbarButton bar[3] = {
      {"Submit", false, !game_.over() && game_.typed() == wordle::kLetters},
      {"Erase", false, !game_.over() && game_.typed() > 0},
      {"New Word", false, true},
  };
  drawGameToolbar(renderer, bar, 3);
}

}  // namespace games
