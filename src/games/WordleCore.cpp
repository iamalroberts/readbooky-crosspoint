// Wordle core engine (freestanding C++17).
// Adapted from CrossPlay (https://github.com/ma-r-s/crossplay, commit ca367cb8, MIT License).

#include "WordleCore.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include "GameStorage.h"
#include "WordleWords.h"

namespace wordle {

namespace {

bool normalizeWord5(const char* in, char out[kLetters + 1]) {
  if (!in) return false;
  for (int i = 0; i < kLetters; ++i) {
    char c = in[i];
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    if (c < 'A' || c > 'Z') return false;
    out[i] = c;
  }
  out[kLetters] = '\0';
  return true;
}

}  // namespace

void score(const char* guess, const char* answer, Mark out[kLetters]) {
  int spare[26] = {};
  for (int i = 0; i < kLetters; ++i) {
    if (guess[i] == answer[i]) {
      out[i] = Mark::Correct;
    } else {
      out[i] = Mark::Absent;
      if (answer[i] >= 'A' && answer[i] <= 'Z') {
        ++spare[answer[i] - 'A'];
      }
    }
  }
  for (int i = 0; i < kLetters; ++i) {
    if (out[i] == Mark::Correct) continue;
    if (guess[i] < 'A' || guess[i] > 'Z') continue;
    int& left = spare[guess[i] - 'A'];
    if (left > 0) {
      out[i] = Mark::Present;
      --left;
    }
  }
}

void mergeKey(Mark& key, const Mark mark) {
  if (static_cast<uint8_t>(mark) > static_cast<uint8_t>(key)) key = mark;
}

bool isWordPacked(const char* packedList, const size_t wordCount, const char* word) {
  if (!packedList || wordCount == 0 || !word) return false;
  char norm[kLetters + 1];
  if (!normalizeWord5(word, norm)) return false;

  size_t lo = 0;
  size_t hi = wordCount;
  while (lo < hi) {
    const size_t mid = lo + (hi - lo) / 2;
    const int cmp = std::memcmp(packedList + mid * kLetters, norm, kLetters);
    if (cmp == 0) return true;
    if (cmp < 0) lo = mid + 1;
    else hi = mid;
  }
  return false;
}

size_t defaultAnswerCount() { return kDefaultAnswersCount; }

bool defaultAnswerAt(const size_t index, char out[kLetters + 1]) {
  if (!out || kDefaultAnswersCount == 0) return false;
  const size_t idx = index % kDefaultAnswersCount;
  std::memcpy(out, kDefaultAnswersPacked + idx * kLetters, kLetters);
  out[kLetters] = '\0';
  return true;
}

bool isDefaultAcceptedWord(const char* word) {
  return isWordPacked(kDefaultGuessesPacked, kDefaultGuessesCount, word) ||
         isWordPacked(kDefaultAnswersPacked, kDefaultAnswersCount, word);
}

size_t parsePackedWordList(const std::string& rawText, std::string& outPacked) {
  outPacked.clear();
  std::vector<std::string> words;
  size_t pos = 0;
  while (pos < rawText.size()) {
    size_t nl = rawText.find('\n', pos);
    if (nl == std::string::npos) nl = rawText.size();
    std::string tok = rawText.substr(pos, nl - pos);
    pos = nl + 1;
    while (!tok.empty() && (tok.back() == '\r' || tok.back() == ' ' || tok.back() == '\t')) tok.pop_back();
    size_t start = 0;
    while (start < tok.size() && (tok[start] == ' ' || tok[start] == '\t')) ++start;
    if (tok.size() - start != kLetters) continue;
    char norm[kLetters + 1];
    if (normalizeWord5(tok.c_str() + start, norm)) {
      words.emplace_back(norm, kLetters);
    }
  }
  std::sort(words.begin(), words.end());
  words.erase(std::unique(words.begin(), words.end()), words.end());
  outPacked.reserve(words.size() * kLetters);
  for (const auto& w : words) outPacked.append(w, 0, kLetters);
  return words.size();
}

void Game::start(const uint32_t puzzleId, const char* answer) {
  puzzleId_ = puzzleId;
  std::memset(answer_, 0, sizeof(answer_));
  std::memset(rows_, 0, sizeof(rows_));
  std::memset(marks_, 0, sizeof(marks_));
  std::memset(keys_, 0, sizeof(keys_));
  std::memset(typing_, 0, sizeof(typing_));
  count_ = 0;
  typed_ = 0;
  status_ = Status::Playing;
  if (!normalizeWord5(answer, answer_)) {
    std::memcpy(answer_, "CRANE", kLetters + 1);
  }
}

bool Game::type(char letter) {
  if (over() || typed_ >= kLetters) return false;
  if (letter >= 'a' && letter <= 'z') letter = static_cast<char>(letter - 'a' + 'A');
  if (letter < 'A' || letter > 'Z') return false;
  typing_[typed_++] = letter;
  typing_[typed_] = '\0';
  return true;
}

bool Game::erase() {
  if (over() || typed_ <= 0) return false;
  typing_[--typed_] = '\0';
  return true;
}

void Game::apply(const char* guess) {
  if (count_ >= kRows) return;
  std::memcpy(rows_[count_], guess, kLetters);
  rows_[count_][kLetters] = '\0';
  score(rows_[count_], answer_, marks_[count_]);
  bool allCorrect = true;
  for (int i = 0; i < kLetters; ++i) {
    mergeKey(keys_[rows_[count_][i] - 'A'], marks_[count_][i]);
    if (marks_[count_][i] != Mark::Correct) allCorrect = false;
  }
  ++count_;
  typed_ = 0;
  std::memset(typing_, 0, sizeof(typing_));
  if (allCorrect) {
    status_ = Status::Won;
  } else if (count_ >= kRows) {
    status_ = Status::Lost;
  }
}

Game::Submit Game::submit(bool (*isAccepted)(void* ctx, const char* word), void* ctx) {
  if (over()) return Submit::Over;
  if (typed_ < kLetters) return Submit::Short;
  if (isAccepted && !isAccepted(ctx, typing_)) return Submit::NotAWord;
  apply(typing_);
  if (status_ == Status::Won) return Submit::Won;
  if (status_ == Status::Lost) return Submit::Lost;
  return Submit::Scored;
}

std::string Game::toJson(const Stats& stats) const {
  std::string guessesJoined;
  for (int r = 0; r < count_; ++r) {
    if (r > 0) guessesJoined.push_back(',');
    guessesJoined.append(rows_[r], kLetters);
  }
  std::string j = "{\"v\":1,\"id\":" + std::to_string(puzzleId_);
  j += ",\"ans\":\"" + std::string(answer_) + "\"";
  j += ",\"guesses\":\"" + guessesJoined + "\"";
  j += ",\"typing\":\"" + std::string(typing_) + "\"";
  j += ",\"played\":" + std::to_string(stats.played);
  j += ",\"won\":" + std::to_string(stats.won);
  j += ",\"streak\":" + std::to_string(stats.streak);
  j += ",\"best\":" + std::to_string(stats.bestStreak) + "}";
  return j;
}

bool Game::fromJson(const std::string& json, Stats& statsOut) {
  int ver = 0;
  uint32_t id = 0;
  std::string ans, guessesStr, typingStr;
  if (!games::jsonGetInt(json, "v", ver) || ver != 1) return false;
  if (!games::jsonGetString(json, "ans", ans)) return false;
  char normAns[kLetters + 1];
  if (!normalizeWord5(ans.c_str(), normAns)) return false;

  games::jsonGetUint32(json, "id", id);
  games::jsonGetString(json, "guesses", guessesStr);
  games::jsonGetString(json, "typing", typingStr);

  Game tmp;
  tmp.start(id, normAns);

  if (!guessesStr.empty()) {
    size_t pos = 0;
    while (pos < guessesStr.size()) {
      size_t comma = guessesStr.find(',', pos);
      if (comma == std::string::npos) comma = guessesStr.size();
      const std::string g = guessesStr.substr(pos, comma - pos);
      pos = comma + 1;
      char normG[kLetters + 1];
      if (g.size() != kLetters || !normalizeWord5(g.c_str(), normG)) return false;
      if (tmp.count_ >= kRows) return false;
      tmp.apply(normG);
    }
  }
  if (!tmp.over()) {
    for (char c : typingStr) tmp.type(c);
  }

  Stats st{};
  games::jsonGetUint32(json, "played", st.played);
  games::jsonGetUint32(json, "won", st.won);
  games::jsonGetUint32(json, "streak", st.streak);
  games::jsonGetUint32(json, "best", st.bestStreak);

  *this = tmp;
  statsOut = st;
  return true;
}

}  // namespace wordle
