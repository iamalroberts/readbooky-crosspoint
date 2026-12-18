#ifdef GAMES_CORE_STANDALONE_TEST
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace standalone_test {
struct TestCase {
  const char* suite;
  const char* name;
  std::function<void()> fn;
};
inline std::vector<TestCase>& registry() {
  static std::vector<TestCase> cases;
  return cases;
}
struct Registrar {
  Registrar(const char* s, const char* n, std::function<void()> fn) {
    registry().push_back({s, n, std::move(fn)});
  }
};
inline int gFailures = 0;
inline void fail(const char* file, int line, const std::string& msg) {
  ++gFailures;
  std::cerr << "FAIL " << file << ":" << line << ": " << msg << "\n";
}
}  // namespace standalone_test

#define TEST(suite, name)                                                                       \
  static void suite##_##name##_impl();                                                          \
  static standalone_test::Registrar suite##_##name##_reg(#suite, #name, suite##_##name##_impl); \
  static void suite##_##name##_impl()

#define EXPECT_TRUE(cond) \
  do { if (!(cond)) standalone_test::fail(__FILE__, __LINE__, "EXPECT_TRUE failed: " #cond); } while (0)
#define EXPECT_FALSE(cond) \
  do { if (cond) standalone_test::fail(__FILE__, __LINE__, "EXPECT_FALSE failed: " #cond); } while (0)
#define EXPECT_EQ(a, b)                                                                         \
  do {                                                                                          \
    const auto _a = (a);                                                                        \
    const auto _b = (b);                                                                        \
    if (!(_a == _b)) {                                                                          \
      std::ostringstream _oss;                                                                  \
      _oss << "EXPECT_EQ failed (" #a " vs " #b ")";                                            \
      standalone_test::fail(__FILE__, __LINE__, _oss.str());                                    \
    }                                                                                           \
  } while (0)
#define EXPECT_NE(a, b) \
  do { if ((a) == (b)) standalone_test::fail(__FILE__, __LINE__, "EXPECT_NE failed: " #a " != " #b); } while (0)
#define EXPECT_GT(a, b) \
  do { if (!((a) > (b))) standalone_test::fail(__FILE__, __LINE__, "EXPECT_GT failed: " #a " > " #b); } while (0)
#define EXPECT_GE(a, b) \
  do { if (!((a) >= (b))) standalone_test::fail(__FILE__, __LINE__, "EXPECT_GE failed: " #a " >= " #b); } while (0)
#define ASSERT_TRUE(cond) do { const bool _ok = static_cast<bool>(cond); EXPECT_TRUE(_ok); if (!_ok) return; } while (0)
#define ASSERT_EQ(a, b) do { const auto _aa = (a); const auto _bb = (b); EXPECT_EQ(_aa, _bb); if (!(_aa == _bb)) return; } while (0)
#define ASSERT_GE(a, b) do { const auto _aa = (a); const auto _bb = (b); EXPECT_GE(_aa, _bb); if (!(_aa >= _bb)) return; } while (0)
#else
#include <gtest/gtest.h>
#endif

#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "BoardGameSaves.h"
#include "CheckersBrain.h"
#include "CheckersCore.h"
#include "ChessCore.h"
#include "ChessEngine.h"
#include "ConnectFourBrain.h"
#include "ConnectFourCore.h"
#include "Game2048Core.h"
#include "GameStorage.h"
#include "MinesweeperCore.h"
#include "OthelloCore.h"
#include "PicrossCore.h"
#include "SolitaireCore.h"
#include "SudokuCore.h"
#include "SudokuGame.h"
#include "SudokuSave.h"
#include "WordleCore.h"

namespace {

namespace fs = std::filesystem;

struct TempDirGuard {
  fs::path dir;
  explicit TempDirGuard(const std::string& tag) {
    dir = fs::temp_directory_path() / ("cp_games_test_" + tag);
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
  }
  ~TempDirGuard() {
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
};

games::SaveFsOps makeHostSaveFs() {
  games::SaveFsOps ops;
  ops.ensureDir = [](const std::string& d) {
    std::error_code ec;
    fs::create_directories(d, ec);
    return !ec;
  };
  ops.exists = [](const std::string& p) {
    std::error_code ec;
    return fs::exists(p, ec);
  };
  ops.writeFile = [](const std::string& p, const std::string& content) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(content.data(), static_cast<std::streamsize>(content.size()));
    f.flush();
    return static_cast<bool>(f);
  };
  ops.replaceFile = [](const std::string& from, const std::string& to) {
    std::error_code ec;
    fs::remove(to, ec);
    ec.clear();
    fs::rename(from, to, ec);
    return !ec;
  };
  ops.removeFile = [](const std::string& p) {
    std::error_code ec;
    fs::remove(p, ec);
    return !ec;
  };
  ops.readFile = [](const std::string& p, const size_t maxBytes, std::string& out) {
    out.clear();
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::string buf((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (buf.size() > maxBytes) buf.resize(maxBytes);
    out = std::move(buf);
    return true;
  };
  return ops;
}

}  // namespace

TEST(GameStorageTest, AtomicSaveCorruptQuarantineAndIsolation) {
  EXPECT_TRUE(games::isValidGameId("2048"));
  EXPECT_TRUE(games::isValidGameId("connectfour"));
  EXPECT_FALSE(games::isValidGameId("../readbooky"));
  EXPECT_FALSE(games::isValidGameId("a/b"));
  EXPECT_EQ(games::buildSavePath("chess"), "/.crosspoint/games/chess.json");
  EXPECT_EQ(games::buildAssetPath("wordle/words-5.txt"), "/.crosspoint/games/assets/wordle/words-5.txt");
  EXPECT_EQ(games::buildAssetPath("../.readbooky/outbox"), "");

  TempDirGuard tmp("store");
  games::GameSaveStore store(tmp.dir.string(), makeHostSaveFs());

  ASSERT_TRUE(store.saveAtomic("2048", "{\"v\":1,\"score\":128}"));
  ASSERT_TRUE(store.saveAtomic("sudoku", "{CORRUPT_JSON"));
  EXPECT_TRUE(store.hasSave("2048"));
  EXPECT_TRUE(store.hasSave("sudoku"));

  // Quarantining corrupt sudoku save must preserve .corrupt file AND never touch 2048!
  ASSERT_TRUE(store.quarantineCorrupt("sudoku"));
  EXPECT_FALSE(store.hasSave("sudoku"));
  EXPECT_TRUE(fs::exists(tmp.dir / "sudoku.json.corrupt"));
  EXPECT_TRUE(store.hasSave("2048"));

  std::string loaded;
  ASSERT_TRUE(store.loadRaw("2048", loaded));
  EXPECT_EQ(loaded, "{\"v\":1,\"score\":128}");
}

TEST(Game2048Test, RulesMergesScoringWinLossAndSave) {
  game2048::State st{};
  // Single merge per tile per move: [2, 2, 4, 0] -> Left -> [4, 4, 0, 0], score +4
  st.cells[0] = 1;
  st.cells[1] = 1;
  st.cells[2] = 2;
  EXPECT_TRUE(game2048::slide(st, game2048::Direction::Left));
  EXPECT_EQ(st.cells[0], 2);
  EXPECT_EQ(st.cells[1], 2);
  EXPECT_EQ(st.cells[2], 0);
  EXPECT_EQ(st.score, 4U);

  // Win detection at 2048 (1024 + 1024 -> exponent 11)
  st = {};
  st.cells[0] = 10;
  st.cells[1] = 10;
  EXPECT_TRUE(game2048::slide(st, game2048::Direction::Left));
  EXPECT_EQ(st.cells[0], 11);
  EXPECT_TRUE(st.won2048);
  EXPECT_EQ(st.score, 2048U);
  EXPECT_EQ(st.bestScore, 2048U);

  // Full deadlock detection (checkerboard of distinct values -> canMove false)
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) {
      st.cells[r * 4 + c] = static_cast<uint8_t>(1 + ((r + c) % 2) + (r % 2) * 2);
    }
  }
  EXPECT_FALSE(game2048::canMove(st));

  // Save/resume round-trip
  st.continuedAfterWin = true;
  const std::string j = game2048::toJson(st);
  game2048::State restored{};
  ASSERT_TRUE(game2048::fromJson(j, restored));
  EXPECT_EQ(restored.score, st.score);
  EXPECT_EQ(restored.bestScore, st.bestScore);
  EXPECT_TRUE(restored.won2048);
  EXPECT_TRUE(restored.continuedAfterWin);
  for (int i = 0; i < 16; ++i) EXPECT_EQ(restored.cells[i], st.cells[i]);
  EXPECT_FALSE(game2048::fromJson("{bad", restored));
}

TEST(MinesweeperTest, FirstClickSafeFloodFillFlagsWinLossAndSave) {
  minesweeper::Game g{};
  minesweeper::start(g, 42, minesweeper::Difficulty::Hard);
  EXPECT_EQ(g.totalMines, 15);
  EXPECT_EQ(g.status, minesweeper::Status::Fresh);

  // First click MUST be safe and exclude 3x3 neighbourhood, causing an immediate flood!
  ASSERT_TRUE(minesweeper::reveal(g, 4, 5));
  EXPECT_EQ(g.status, minesweeper::Status::Playing);
  for (int dc = -1; dc <= 1; ++dc) {
    for (int dr = -1; dr <= 1; ++dr) {
      EXPECT_FALSE(minesweeper::has(g, 4 + dc, 5 + dr, minesweeper::kMine));
      EXPECT_TRUE(minesweeper::has(g, 4 + dc, 5 + dr, minesweeper::kRevealed));
    }
  }
  int mineCount = 0;
  for (int c = 0; c < minesweeper::kColumns; ++c) {
    for (int r = 0; r < minesweeper::kRows; ++r) {
      if (minesweeper::has(g, c, r, minesweeper::kMine)) ++mineCount;
    }
  }
  EXPECT_EQ(mineCount, 15);

  // Flag & unflag an unrevealed cell
  int flagC = -1, flagR = -1;
  for (int c = 0; c < minesweeper::kColumns && flagC < 0; ++c) {
    for (int r = 0; r < minesweeper::kRows; ++r) {
      if (!minesweeper::has(g, c, r, minesweeper::kRevealed)) {
        flagC = c;
        flagR = r;
        break;
      }
    }
  }
  ASSERT_TRUE(flagC >= 0);
  EXPECT_TRUE(minesweeper::toggleFlag(g, flagC, flagR));
  EXPECT_EQ(minesweeper::minesRemaining(g), 14);
  EXPECT_FALSE(minesweeper::reveal(g, flagC, flagR));  // Flag protects cell
  EXPECT_TRUE(minesweeper::toggleFlag(g, flagC, flagR));
  EXPECT_EQ(minesweeper::minesRemaining(g), 15);

  // Save/resume round-trip
  const std::string j = minesweeper::toJson(g);
  minesweeper::Game r{};
  ASSERT_TRUE(minesweeper::fromJson(j, r));
  EXPECT_EQ(r.totalMines, 15);
  EXPECT_EQ(r.status, minesweeper::Status::Playing);

  // Deterministic win test: reveal every non-mine cell
  minesweeper::Game winG = r;
  for (int c = 0; c < minesweeper::kColumns; ++c) {
    for (int rIdx = 0; rIdx < minesweeper::kRows; ++rIdx) {
      if (!minesweeper::has(winG, c, rIdx, minesweeper::kMine)) {
        minesweeper::reveal(winG, c, rIdx);
      }
    }
  }
  EXPECT_EQ(winG.status, minesweeper::Status::Won);

  // Deterministic loss test: reveal a mine
  minesweeper::Game loseG = r;
  for (int c = 0; c < minesweeper::kColumns && loseG.status == minesweeper::Status::Playing; ++c) {
    for (int rIdx = 0; rIdx < minesweeper::kRows; ++rIdx) {
      if (minesweeper::has(loseG, c, rIdx, minesweeper::kMine)) {
        minesweeper::reveal(loseG, c, rIdx);
        break;
      }
    }
  }
  EXPECT_EQ(loseG.status, minesweeper::Status::Lost);
}

TEST(SudokuTest, GenerateValidateNotesUndoSolvedSdLoadAndSave) {
  auto work = std::make_unique<sudoku::Workspace>();
  sudoku::Puzzle puz{};
  uint32_t rng = 12345;
  ASSERT_TRUE(sudoku::generate(puz, sudoku::Level::Easy, *work, rng, 64));

  sudoku::Game g{};
  sudoku::startGame(g, puz);
  EXPECT_FALSE(sudoku::isSolved(g));

  // Find an empty cell, toggle pencil note, then write clashing digit, then undo
  int emptyCell = -1;
  for (int i = 0; i < sudoku::kCells; ++i) {
    if (!sudoku::isGiven(g, i)) {
      emptyCell = i;
      break;
    }
  }
  ASSERT_TRUE(emptyCell >= 0);

  // Pencil note
  g.armed = puz.solution[emptyCell];
  sudoku::holdCell(g, emptyCell);
  EXPECT_NE(sudoku::visibleNotes(g, emptyCell), 0U);
  EXPECT_TRUE(sudoku::canUndo(g));
  EXPECT_TRUE(sudoku::undoOnce(g));
  EXPECT_EQ(g.note[emptyCell], 0U);

  // Conflict detection: place a digit already present in the same row
  int peerDigit = 0;
  for (int c = 0; c < sudoku::kCells; ++c) {
    if (sudoku::arePeers(emptyCell, c) && sudoku::valueAt(g, c) != 0) {
      peerDigit = sudoku::valueAt(g, c);
      break;
    }
  }
  ASSERT_TRUE(peerDigit >= 1 && peerDigit <= 9);
  g.armed = static_cast<uint8_t>(peerDigit);
  sudoku::tapCell(g, emptyCell);
  EXPECT_TRUE(sudoku::isClashing(g, emptyCell));

  // Save/resume
  const std::string j = sudoku::toJson(g);
  sudoku::Game restored{};
  ASSERT_TRUE(sudoku::fromJson(j, restored));
  EXPECT_EQ(restored.entry[emptyCell], static_cast<uint8_t>(peerDigit));
  EXPECT_TRUE(sudoku::isClashing(restored, emptyCell));

  // Fill exact solution -> solved!
  for (int i = 0; i < sudoku::kCells; ++i) {
    if (!sudoku::isGiven(restored, i)) restored.entry[i] = restored.puzzle.solution[i];
  }
  EXPECT_TRUE(sudoku::isSolved(restored));

  // SD 81-char puzzle line parsing
  const std::string sdLine =
      "530070000600195000098000060800060003400803001700020006060000280000419005000080079";
  sudoku::Puzzle sdPuz{};
  ASSERT_TRUE(sudoku::parseSdPuzzleLine(sdLine, sdPuz));
  EXPECT_EQ(sdPuz.clues, 30);
}

TEST(WordleTest, RepeatedLettersDictionaryWinLossAndSave) {
  // Repeated-letter edge case: guess SPEED against answer EERIE
  // Pos 0: S absent, Pos 1: P absent, Pos 2: E present (1st E), Pos 3: E present (2nd E), Pos 4: D absent
  wordle::Mark m[wordle::kLetters]{};
  wordle::score("SPEED", "EERIE", m);
  EXPECT_EQ(m[0], wordle::Mark::Absent);
  EXPECT_EQ(m[1], wordle::Mark::Absent);
  EXPECT_EQ(m[2], wordle::Mark::Present);
  EXPECT_EQ(m[3], wordle::Mark::Present);
  EXPECT_EQ(m[4], wordle::Mark::Absent);

  // Repeated-letter exact + extra: guess ALLAY against answer ALGAE
  // Pos 0: A Correct, Pos 1: L Correct, Pos 2: L Absent (only 1 L in ALGAE), Pos 3: A Correct, Pos 4: Y Absent
  wordle::score("ALLAY", "ALGAE", m);
  EXPECT_EQ(m[0], wordle::Mark::Correct);
  EXPECT_EQ(m[1], wordle::Mark::Correct);
  EXPECT_EQ(m[2], wordle::Mark::Absent);
  EXPECT_EQ(m[3], wordle::Mark::Correct);
  EXPECT_EQ(m[4], wordle::Mark::Absent);

  // Built-in SCOWL dictionary checks
  EXPECT_GT(wordle::defaultAnswerCount(), 900U);
  EXPECT_TRUE(wordle::isDefaultAcceptedWord("CRANE"));
  EXPECT_TRUE(wordle::isDefaultAcceptedWord("SLATE"));
  EXPECT_FALSE(wordle::isDefaultAcceptedWord("ZZZZZ"));

  // Game flow + save/resume
  auto accept = [](void*, const char* w) { return wordle::isDefaultAcceptedWord(w); };
  wordle::Game g;
  g.start(7, "CRANE");
  for (char c : std::string("ZZZZZ")) g.type(c);
  EXPECT_EQ(g.submit(accept, nullptr), wordle::Game::Submit::NotAWord);
  for (int i = 0; i < 5; ++i) g.erase();
  for (char c : std::string("SLATE")) g.type(c);
  EXPECT_EQ(g.submit(accept, nullptr), wordle::Game::Submit::Scored);
  EXPECT_EQ(g.key('A'), wordle::Mark::Correct);
  EXPECT_EQ(g.key('E'), wordle::Mark::Correct);
  EXPECT_EQ(g.key('S'), wordle::Mark::Absent);

  wordle::Stats st{5, 4, 2, 3};
  const std::string j = g.toJson(st);
  wordle::Game restored;
  wordle::Stats st2{};
  ASSERT_TRUE(restored.fromJson(j, st2));
  EXPECT_EQ(restored.guesses(), 1);
  EXPECT_EQ(st2.streak, 2U);

  for (char c : std::string("CRANE")) restored.type(c);
  EXPECT_EQ(restored.submit(accept, nullptr), wordle::Game::Submit::Won);
  EXPECT_EQ(restored.status(), wordle::Game::Status::Won);
}

TEST(PicrossTest, CluesStatesSolvedSdPackAndSave) {
  int pCount = 0;
  for (int i = 0; i < 64; ++i) {
    if (picross::isPlayable(i)) ++pCount;
  }
  EXPECT_EQ(pCount, 30);
  picross::Board b;
  b.load(0);  // 5x5 Heart
  EXPECT_EQ(b.size(), 5);

  uint8_t clues[picross::kMaxSize]{};
  const int n = b.rowClues(0, clues);  // .#.#. -> 1, 1
  ASSERT_EQ(n, 2);
  EXPECT_EQ(clues[0], 1);
  EXPECT_EQ(clues[1], 1);

  // Mark blank <-> crossed
  EXPECT_TRUE(b.mark(0, 0));
  EXPECT_EQ(b.cell(0, 0), picross::Cell::Crossed);
  EXPECT_TRUE(b.mark(0, 0));
  EXPECT_EQ(b.cell(0, 0), picross::Cell::Blank);

  // Wrong fill under Punish -> Mistake
  EXPECT_TRUE(b.fill(0, 0));
  EXPECT_EQ(b.cell(0, 0), picross::Cell::Mistake);
  EXPECT_EQ(b.mistakes(), 1);

  // Fill every solid cell -> solved!
  for (int r = 0; r < b.size(); ++r) {
    for (int c = 0; c < b.size(); ++c) {
      if (b.solid(r, c)) EXPECT_TRUE(b.fill(r, c));
    }
  }
  EXPECT_TRUE(b.solved());

  picross::Progress prog{};
  prog.markSolved(0);
  const std::string j = picross::toJson(b, prog);
  picross::Board b2;
  picross::Progress p2{};
  ASSERT_TRUE(picross::fromJson(j, b2, p2));
  EXPECT_TRUE(b2.solved());
  EXPECT_TRUE(p2.isSolved(0));

  // Optional SD pack parser
  std::vector<picross::CustomPuzzle> custom;
  const std::string sdText = "Plus\n..#..\n..#..\n#####\n..#..\n..#..\n";
  ASSERT_EQ(picross::parseSdPuzzlePack(sdText, custom), 1U);
  EXPECT_EQ(custom[0].name, "Plus");
  EXPECT_EQ(custom[0].size, 5);
}

TEST(ConnectFourTest, WinsDrawCpuAndSave) {
  // Horizontal win
  {
    connectfour::Game g{};
    connectfour::start(g);
    for (int c = 0; c < 3; ++c) {
      EXPECT_TRUE(connectfour::drop(g, c));  // Light
      EXPECT_TRUE(connectfour::drop(g, c));  // Dark on top
    }
    EXPECT_TRUE(connectfour::drop(g, 3));  // Light horizontal 4
    EXPECT_EQ(g.outcome, connectfour::Outcome::LightWins);
  }
  // Vertical win
  {
    connectfour::Game g{};
    connectfour::start(g);
    for (int i = 0; i < 3; ++i) {
      connectfour::drop(g, 0);  // Light
      connectfour::drop(g, 1);  // Dark
    }
    connectfour::drop(g, 0);  // Light vertical 4
    EXPECT_EQ(g.outcome, connectfour::Outcome::LightWins);
  }
  // Diagonal win (+1, +1)
  {
    connectfour::Game g{};
    connectfour::start(g);
    // Light at (0,0), (1,1), (2,2), (3,3)
    connectfour::drop(g, 0);  // L(0,0)
    connectfour::drop(g, 1);  // D(1,0)
    connectfour::drop(g, 1);  // L(1,1)
    connectfour::drop(g, 2);  // D(2,0)
    connectfour::drop(g, 3);  // L(3,0)
    connectfour::drop(g, 2);  // D(2,1)
    connectfour::drop(g, 2);  // L(2,2)
    connectfour::drop(g, 3);  // D(3,1)
    connectfour::drop(g, 5);  // L(5,0)
    connectfour::drop(g, 3);  // D(3,2)
    connectfour::drop(g, 3);  // L(3,3)
    EXPECT_EQ(g.outcome, connectfour::Outcome::LightWins);
  }
  // Diagonal win (+1, -1)
  {
    connectfour::Game g{};
    connectfour::start(g);
    connectfour::drop(g, 3);  // L(3,0)
    connectfour::drop(g, 2);  // D(2,0)
    connectfour::drop(g, 2);  // L(2,1)
    connectfour::drop(g, 1);  // D(1,0)
    connectfour::drop(g, 0);  // L(0,0)
    connectfour::drop(g, 1);  // D(1,1)
    connectfour::drop(g, 1);  // L(1,2)
    connectfour::drop(g, 0);  // D(0,1)
    connectfour::drop(g, 6);  // L(6,0)
    connectfour::drop(g, 0);  // D(0,2)
    connectfour::drop(g, 0);  // L(0,3)
    EXPECT_EQ(g.outcome, connectfour::Outcome::LightWins);
  }
  // CPU must take immediate winning drop + save round-trip
  {
    connectfour::Game g{};
    connectfour::start(g);
    connectfour::drop(g, 0);
    connectfour::drop(g, 3);
    connectfour::drop(g, 1);
    connectfour::drop(g, 3);
    connectfour::drop(g, 2);
    connectfour::drop(g, 3);
    // Light has 0,1,2 -> col 3 wins immediately (row 0 already occupied? No, col 3 has 3 darks -> wait, col 3 is dark threat!)
    // Actually drop Light on 0,1,2 and Dark on 4,4,4 -> Light wins at col 3!
    connectfour::start(g);
    connectfour::drop(g, 0); connectfour::drop(g, 4);
    connectfour::drop(g, 1); connectfour::drop(g, 4);
    connectfour::drop(g, 2); connectfour::drop(g, 5);
    EXPECT_EQ(connectfour::chooseColumn(g), 3);

    const std::string j = games::connectFourToJson(g, true);
    connectfour::Game g2{};
    bool vsCpu = false;
    ASSERT_TRUE(games::connectFourFromJson(j, g2, vsCpu));
    EXPECT_TRUE(vsCpu);
    EXPECT_EQ(g2.turn, g.turn);
  }
}

TEST(OthelloTest, LegalMovesFlippingPassGameOverCpuAndSave) {
  othello::Game g{};
  othello::start(g);
  EXPECT_EQ(othello::disks(g, othello::kBlack), 2);
  EXPECT_EQ(othello::disks(g, othello::kWhite), 2);
  EXPECT_EQ(othello::flips(g, 19, othello::kBlack), 1);  // d3 flips d4 (27)
  ASSERT_TRUE(othello::play(g, 19));
  EXPECT_EQ(othello::disks(g, othello::kBlack), 4);
  EXPECT_EQ(othello::disks(g, othello::kWhite), 1);
  EXPECT_EQ(g.turn, othello::kWhite);

  // CPU replies legally
  EXPECT_TRUE(othello::playBot(g, 1));
  EXPECT_EQ(g.turn, othello::kBlack);

  // Pass-turn + game-over behavior: board with only black pieces except one white + one empty -> black plays -> game over
  othello::Game endG{};
  for (int i = 0; i < 64; ++i) endG.board[i] = othello::kBlack;
  endG.board[0] = othello::kEmpty;
  endG.board[1] = othello::kWhite;
  endG.turn = othello::kBlack;
  ASSERT_TRUE(othello::play(endG, 0));
  EXPECT_TRUE(endG.over);
  EXPECT_EQ(othello::disks(endG, othello::kBlack), 64);

  // Save/resume round-trip
  const std::string j = othello::toJson(g, true, 2);
  othello::Game g2{};
  bool cpu = false;
  int lvl = 0;
  ASSERT_TRUE(othello::fromJson(j, g2, cpu, lvl));
  EXPECT_TRUE(cpu);
  EXPECT_EQ(lvl, 2);
  EXPECT_EQ(othello::disks(g2, othello::kBlack), othello::disks(g, othello::kBlack));
}

TEST(CheckersTest, MovementMandatoryMultiCaptureKingingWinCpuAndSave) {
  checkers::Game g{};
  checkers::start(g);
  checkers::Move list[checkers::kMaxMoves]{};
  const int openingMoves = checkers::moves(g, list);
  EXPECT_EQ(openingMoves, 7);  // Standard English draughts opening has 7 legal moves

  // Mandatory double-jump + kinging test:
  // Light man at (2, 5) jumps dark at (3, 4) -> (4, 3), then jumps dark at (5, 2) -> (6, 1)
  checkers::Game jump{};
  jump.turn = checkers::kLight;
  jump.cell[checkers::indexOf(2, 5)] = checkers::kPiece;  // Light man
  jump.cell[checkers::indexOf(3, 4)] = checkers::kPiece | checkers::kDark;
  jump.cell[checkers::indexOf(5, 2)] = checkers::kPiece | checkers::kDark;
  jump.cell[checkers::indexOf(0, 7)] = checkers::kPiece;  // Another quiet light man that must be ignored!
  const int n = checkers::moves(jump, list);
  ASSERT_EQ(n, 1);  // Mandatory multi-jump ONLY
  EXPECT_EQ(checkers::takenCountOf(list[0]), 2);
  EXPECT_EQ(list[0].to, static_cast<uint8_t>(checkers::indexOf(6, 1)));
  ASSERT_TRUE(checkers::play(jump, list[0]));
  EXPECT_EQ(checkers::outcome(jump), checkers::Outcome::LightWins);

  // King promotion test: light man at (1, 1) steps to (0, 0) -> wait, dark square is (2, 1) -> (1, 0)
  checkers::Game prom{};
  prom.turn = checkers::kLight;
  prom.cell[checkers::indexOf(2, 1)] = checkers::kPiece;
  prom.cell[checkers::indexOf(6, 5)] = checkers::kPiece | checkers::kDark;
  const int pn = checkers::moves(prom, list);
  ASSERT_GE(pn, 1);
  ASSERT_TRUE(checkers::play(prom, list[0]));
  EXPECT_TRUE(checkers::isKing(prom, list[0].to));

  // CPU & JSON save
  checkers::Move cpuMove{};
  EXPECT_TRUE(checkers::chooseMove(prom, cpuMove));
  const std::string j = games::checkersToJson(prom, true);
  checkers::Game restored{};
  bool cpu = false;
  ASSERT_TRUE(games::checkersFromJson(j, restored, cpu));
  EXPECT_TRUE(cpu);
  EXPECT_EQ(restored.turn, prom.turn);
}

TEST(SolitaireTest, InitialDealStockWasteMovesUndoAutoFinishAndSave) {
  solitaire::Game g;
  g.deal(999, false);
  // 24 cards in stock + 1+2+3+4+5+6+7 = 28 in tableau = 52 unique cards
  int total = g.pile(solitaire::kStockPile).count;
  std::set<uint8_t> seen;
  for (int i = 0; i < g.pile(solitaire::kStockPile).count; ++i) {
    seen.insert(solitaire::faceDown(g.pile(solitaire::kStockPile).at(i)));
  }
  for (int t = 0; t < solitaire::kTableauPiles; ++t) {
    const auto& p = g.pile(solitaire::kFirstTableau + t);
    EXPECT_EQ(p.count, t + 1);
    EXPECT_TRUE(solitaire::isFaceUp(p.top()));
    total += p.count;
    for (int i = 0; i < p.count; ++i) seen.insert(solitaire::faceDown(p.at(i)));
  }
  EXPECT_EQ(total, 52);
  EXPECT_EQ(seen.size(), 52U);

  // Stock draw -> waste -> undo
  ASSERT_TRUE(g.drawFromStock());
  EXPECT_EQ(g.pile(solitaire::kWastePile).count, 1);
  EXPECT_EQ(g.pile(solitaire::kStockPile).count, 23);
  ASSERT_TRUE(g.undo());
  EXPECT_EQ(g.pile(solitaire::kWastePile).count, 0);
  EXPECT_EQ(g.pile(solitaire::kStockPile).count, 24);

  // Draw-3 test
  solitaire::Game g3;
  g3.deal(999, true);
  ASSERT_TRUE(g3.drawFromStock());
  EXPECT_EQ(g3.pile(solitaire::kWastePile).count, 3);

  // Save/resume round-trip
  const std::string j = games::solitaireToJson(g3);
  solitaire::Game g3r;
  ASSERT_TRUE(games::solitaireFromJson(j, g3r));
  EXPECT_EQ(g3r.pile(solitaire::kWastePile).count, 3);
  EXPECT_TRUE(g3r.drawThree());

  // Win + autoFinish: build a valid save with all 52 cards face up on foundations except 1 king on tableau
  solitaire::Game::Save winSave{};
  winSave.seed = 1;
  for (int s = 0; s < 4; ++s) {
    const int topRank = (s == 3) ? 11 : 12;
    for (int r = 0; r <= topRank; ++r) {
      winSave.piles[solitaire::kFirstFoundation + s][r] =
          solitaire::faceUp(solitaire::makeCard(static_cast<solitaire::Suit>(s), r));
    }
    winSave.counts[solitaire::kFirstFoundation + s] = static_cast<uint8_t>(topRank + 1);
  }
  winSave.piles[solitaire::kFirstTableau][0] =
      solitaire::faceUp(solitaire::makeCard(static_cast<solitaire::Suit>(3), 12));
  winSave.counts[solitaire::kFirstTableau] = 1;

  solitaire::Game wg;
  ASSERT_TRUE(wg.restore(winSave));
  EXPECT_TRUE(wg.canAutoFinish());
  EXPECT_GT(wg.autoPlay(), 0);
  EXPECT_TRUE(wg.won());
}

TEST(ChessTest, PerftCheckCheckmateStalemateCastlingEnPassantPromotionCpuAndSave) {
  // 1. Perft from start position proves move generation correctness
  chess::Position pos{};
  chess::setStartPosition(pos);
  EXPECT_EQ(chess::perft(pos, 1), 20ULL);
  EXPECT_EQ(chess::perft(pos, 2), 400ULL);
  EXPECT_EQ(chess::perft(pos, 3), 8902ULL);

  // 2. Checkmate (Scholar's Mate)
  chess::Position mate{};
  ASSERT_TRUE(chess::parseFen("r1bqkb1r/pppp1Qpp/2n2n2/4p3/2B1P3/8/PPPP1PPP/RNB1K1NR b KQkq - 0 4", mate));
  EXPECT_TRUE(chess::isInCheck(mate));
  chess::MoveList list;
  chess::generateLegalMoves(mate, list);
  EXPECT_EQ(list.count, 0);

  // 3. Stalemate
  chess::Position stale{};
  ASSERT_TRUE(chess::parseFen("7k/5Q2/6K1/8/8/8/8/8 b - - 0 1", stale));
  EXPECT_FALSE(chess::isInCheck(stale));
  chess::generateLegalMoves(stale, list);
  EXPECT_EQ(list.count, 0);

  // 4. Castling legal AND blocked through check
  chess::Position castle{};
  ASSERT_TRUE(chess::parseFen("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1", castle));
  chess::generateLegalMoves(castle, list);
  int castleMoves = 0;
  for (int i = 0; i < list.count; ++i) {
    if (list.moves[i].flags & chess::FlagCastle) ++castleMoves;
  }
  EXPECT_EQ(castleMoves, 2);

  chess::Position castleBlocked{};
  ASSERT_TRUE(chess::parseFen("4k3/8/8/8/8/5r2/8/4K2R w K - 0 1", castleBlocked));  // f1 attacked by rook on f3
  chess::generateLegalMoves(castleBlocked, list);
  castleMoves = 0;
  for (int i = 0; i < list.count; ++i) {
    if (list.moves[i].flags & chess::FlagCastle) ++castleMoves;
  }
  EXPECT_EQ(castleMoves, 0);

  // 5. En passant
  chess::Position ep{};
  ASSERT_TRUE(chess::parseFen("4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1", ep));
  chess::generateLegalMoves(ep, list);
  bool hasEp = false;
  for (int i = 0; i < list.count; ++i) {
    if (list.moves[i].flags & chess::FlagEnPassant) hasEp = true;
  }
  EXPECT_TRUE(hasEp);

  // 6. Promotion (4 choices: Q, R, B, N)
  chess::Position prom{};
  ASSERT_TRUE(chess::parseFen("8/4P3/8/8/8/8/6k1/4K3 w - - 0 1", prom));
  chess::generateLegalMoves(prom, list);
  int promMoves = 0;
  for (int i = 0; i < list.count; ++i) {
    if (list.moves[i].flags & chess::FlagPromotion) ++promMoves;
  }
  EXPECT_EQ(promMoves, 4);

  // 7. Compact CPU finds mate-in-1 (Qg7#) using heap-owned SearchBuffers
  chess::Position m1{};
  ASSERT_TRUE(chess::parseFen("6k1/5ppp/8/8/8/5Q2/8/6K1 w - - 0 1", m1));
  auto bufs = std::make_unique<chess::SearchBuffers>();
  const chess::SearchResult sr = chess::search(m1, 2, *bufs, 4000);
  ASSERT_TRUE(sr.hasMove);
  chess::Undo u{};
  chess::makeMove(m1, sr.best, u);
  chess::generateLegalMoves(m1, list);
  EXPECT_TRUE(chess::isInCheck(m1));
  EXPECT_EQ(list.count, 0);  // Delivered checkmate!

  // 8. FEN + JSON save/resume round-trip
  const std::string j = games::chessToJson(m1, true, sr.best.from, sr.best.to);
  chess::Position restored{};
  bool vsCpu = false;
  int lf = -1, lt = -1;
  ASSERT_TRUE(games::chessFromJson(j, restored, vsCpu, lf, lt));
  EXPECT_TRUE(vsCpu);
  EXPECT_EQ(lf, static_cast<int>(sr.best.from));
  EXPECT_EQ(lt, static_cast<int>(sr.best.to));
  EXPECT_EQ(restored.whiteToMove, m1.whiteToMove);
}

TEST(LifecycleTest, TwentyCyclesSaveResumeAndCorruptRecoveryAllTenGames) {
  TempDirGuard tmp("lifecycle_20x");
  const fs::path gamesRoot = tmp.dir / ".crosspoint" / "games";
  games::GameSaveStore store(gamesRoot.string(), makeHostSaveFs());

  static const char* kIds[10] = {"2048",    "minesweeper", "sudoku",   "wordle",    "picross",
                                 "connectfour", "othello", "checkers", "solitaire", "chess"};

  // 20 full open -> play -> atomic save -> exit -> reopen -> resume cycles across all 10 games.
  for (uint32_t cycle = 1; cycle <= 20; ++cycle) {
    // 1. 2048
    {
      game2048::State s{};
      std::string raw;
      if (!store.loadRaw("2048", raw) || !game2048::fromJson(raw, s)) {
        game2048::start(s, 100U + cycle);
      }
      game2048::move(s, static_cast<game2048::Direction>(cycle % 4));
      ASSERT_TRUE(store.saveAtomic("2048", game2048::toJson(s)));
      game2048::State check{};
      ASSERT_TRUE(store.loadRaw("2048", raw));
      ASSERT_TRUE(game2048::fromJson(raw, check));
      EXPECT_EQ(check.score, s.score);
    }
    // 2. Minesweeper
    {
      minesweeper::Game g{};
      std::string raw;
      if (!store.loadRaw("minesweeper", raw) || !minesweeper::fromJson(raw, g)) {
        minesweeper::start(g, 200U + cycle, minesweeper::Difficulty::Classic);
      }
      if (g.status == minesweeper::Status::Fresh || g.status == minesweeper::Status::Playing) {
        minesweeper::reveal(g, static_cast<int>(cycle % minesweeper::kColumns),
                            static_cast<int>((cycle / 2) % minesweeper::kRows));
      } else {
        minesweeper::start(g, 200U + cycle, minesweeper::Difficulty::Classic);
      }
      ASSERT_TRUE(store.saveAtomic("minesweeper", minesweeper::toJson(g)));
      minesweeper::Game check{};
      ASSERT_TRUE(store.loadRaw("minesweeper", raw));
      ASSERT_TRUE(minesweeper::fromJson(raw, check));
      EXPECT_EQ(check.totalMines, g.totalMines);
    }
    // 3. Sudoku (heap-allocated just like SudokuActivity)
    {
      auto g = std::make_unique<sudoku::Game>();
      std::string raw;
      if (!store.loadRaw("sudoku", raw) || !sudoku::fromJson(raw, *g)) {
        auto ws = std::make_unique<sudoku::Workspace>();
        sudoku::Puzzle p{};
        uint32_t rng = 300U + cycle;
        ASSERT_TRUE(sudoku::generate(p, sudoku::Level::Easy, *ws, rng, 64));
        sudoku::startGame(*g, p);
      }
      for (int i = 0; i < sudoku::kCells; ++i) {
        if (!sudoku::isGiven(*g, i)) {
          g->armed = static_cast<uint8_t>((cycle % 9) + 1);
          sudoku::tapCell(*g, i);
          break;
        }
      }
      ASSERT_TRUE(store.saveAtomic("sudoku", sudoku::toJson(*g)));
      auto check = std::make_unique<sudoku::Game>();
      ASSERT_TRUE(store.loadRaw("sudoku", raw));
      ASSERT_TRUE(sudoku::fromJson(raw, *check));
      EXPECT_EQ(check->puzzle.level, g->puzzle.level);
    }
    // 4. Wordle
    {
      wordle::Game g;
      wordle::Stats st{};
      std::string raw;
      if (!store.loadRaw("wordle", raw) || !g.fromJson(raw, st)) {
        g.start(cycle, "CRANE");
      }
      if (g.status() == wordle::Game::Status::Playing && g.guesses() < 6) {
        for (char c : std::string("SLATE")) g.type(c);
        auto ok = [](void*, const char* w) { return wordle::isDefaultAcceptedWord(w); };
        g.submit(ok, nullptr);
      } else {
        g.start(cycle, "CRANE");
      }
      ASSERT_TRUE(store.saveAtomic("wordle", g.toJson(st)));
      wordle::Game check;
      wordle::Stats st2{};
      ASSERT_TRUE(store.loadRaw("wordle", raw));
      ASSERT_TRUE(check.fromJson(raw, st2));
      EXPECT_EQ(check.guesses(), g.guesses());
    }
    // 5. Picross
    {
      picross::Board b;
      picross::Progress p{};
      std::string raw;
      if (!store.loadRaw("picross", raw) || !picross::fromJson(raw, b, p)) {
        b.load(static_cast<int>(cycle % 30));
      }
      b.mark(0, static_cast<int>(cycle % static_cast<uint32_t>(b.size())));
      ASSERT_TRUE(store.saveAtomic("picross", picross::toJson(b, p)));
      picross::Board b2;
      picross::Progress p2{};
      ASSERT_TRUE(store.loadRaw("picross", raw));
      ASSERT_TRUE(picross::fromJson(raw, b2, p2));
      EXPECT_EQ(b2.size(), b.size());
    }
    // 6. Connect Four
    {
      connectfour::Game g{};
      bool vsCpu = false;
      std::string raw;
      if (!store.loadRaw("connectfour", raw) || !games::connectFourFromJson(raw, g, vsCpu)) {
        connectfour::start(g);
      }
      if (g.outcome != connectfour::Outcome::Running) connectfour::start(g);
      connectfour::drop(g, static_cast<int>(cycle % connectfour::kColumns));
      ASSERT_TRUE(store.saveAtomic("connectfour", games::connectFourToJson(g, vsCpu)));
      connectfour::Game check{};
      bool cpu2 = true;
      ASSERT_TRUE(store.loadRaw("connectfour", raw));
      ASSERT_TRUE(games::connectFourFromJson(raw, check, cpu2));
      EXPECT_EQ(check.turn, g.turn);
    }
    // 7. Othello
    {
      othello::Game g{};
      bool vsCpu = false;
      int lvl = 1;
      std::string raw;
      if (!store.loadRaw("othello", raw) || !othello::fromJson(raw, g, vsCpu, lvl)) {
        othello::start(g);
      }
      if (g.over) othello::start(g);
      othello::playBot(g, 0);
      ASSERT_TRUE(store.saveAtomic("othello", othello::toJson(g, vsCpu, lvl)));
      othello::Game check{};
      ASSERT_TRUE(store.loadRaw("othello", raw));
      ASSERT_TRUE(othello::fromJson(raw, check, vsCpu, lvl));
      EXPECT_EQ(othello::disks(check, othello::kBlack), othello::disks(g, othello::kBlack));
    }
    // 8. Checkers
    {
      checkers::Game g{};
      bool vsCpu = false;
      std::string raw;
      if (!store.loadRaw("checkers", raw) || !games::checkersFromJson(raw, g, vsCpu)) {
        checkers::start(g);
      }
      checkers::Move list[checkers::kMaxMoves]{};
      const int n = checkers::moves(g, list);
      if (n > 0) checkers::play(g, list[0]);
      else checkers::start(g);
      ASSERT_TRUE(store.saveAtomic("checkers", games::checkersToJson(g, vsCpu)));
      checkers::Game check{};
      ASSERT_TRUE(store.loadRaw("checkers", raw));
      ASSERT_TRUE(games::checkersFromJson(raw, check, vsCpu));
      EXPECT_EQ(check.turn, g.turn);
    }
    // 9. Solitaire (heap-allocated just like SolitaireActivity)
    {
      auto g = std::make_unique<solitaire::Game>();
      std::string raw;
      if (!store.loadRaw("solitaire", raw) || !games::solitaireFromJson(raw, *g)) {
        g->deal(400U + cycle, (cycle % 2) == 0);
      }
      g->drawFromStock();
      ASSERT_TRUE(store.saveAtomic("solitaire", games::solitaireToJson(*g)));
      auto check = std::make_unique<solitaire::Game>();
      ASSERT_TRUE(store.loadRaw("solitaire", raw));
      ASSERT_TRUE(games::solitaireFromJson(raw, *check));
      EXPECT_EQ(check->pile(solitaire::kStockPile).count, g->pile(solitaire::kStockPile).count);
    }
    // 10. Chess (MoveList & SearchBuffers heap-allocated just like ChessActivity)
    {
      chess::Position pos{};
      bool vsCpu = false;
      int lf = -1, lt = -1;
      std::string raw;
      if (!store.loadRaw("chess", raw) || !games::chessFromJson(raw, pos, vsCpu, lf, lt)) {
        chess::setStartPosition(pos);
      }
      auto ml = std::make_unique<chess::MoveList>();
      chess::generateLegalMoves(pos, *ml);
      if (ml->count > 0) {
        chess::Undo u{};
        const chess::Move m = ml->moves[cycle % static_cast<uint32_t>(ml->count)];
        chess::makeMove(pos, m, u);
        lf = m.from;
        lt = m.to;
      } else {
        chess::setStartPosition(pos);
        lf = lt = -1;
      }
      ASSERT_TRUE(store.saveAtomic("chess", games::chessToJson(pos, vsCpu, lf, lt)));
      chess::Position check{};
      int lf2 = -1, lt2 = -1;
      ASSERT_TRUE(store.loadRaw("chess", raw));
      ASSERT_TRUE(games::chessFromJson(raw, check, vsCpu, lf2, lt2));
      EXPECT_EQ(lf2, lf);
      EXPECT_EQ(lt2, lt);
    }
  }

  // Verify every single game save exists under /.crosspoint/games/<id>.json and zero /.readbooky directory exists.
  for (const char* id : kIds) {
    EXPECT_TRUE(store.hasSave(id));
  }
  EXPECT_FALSE(fs::exists(tmp.dir / ".readbooky"));

  // Corrupt one game save and verify quarantine does NOT disturb the other 9 saves!
  ASSERT_TRUE(store.saveAtomic("2048", "{not-valid-json"));
  game2048::State bad{};
  std::string raw2048;
  ASSERT_TRUE(store.loadRaw("2048", raw2048));
  EXPECT_FALSE(game2048::fromJson(raw2048, bad));
  ASSERT_TRUE(store.quarantineCorrupt("2048"));
  EXPECT_FALSE(store.hasSave("2048"));
  EXPECT_TRUE(fs::exists(gamesRoot / "2048.json.corrupt"));
  for (int i = 1; i < 10; ++i) {
    EXPECT_TRUE(store.hasSave(kIds[i]));
  }
}

#ifdef GAMES_CORE_STANDALONE_TEST
int main() {
  int passed = 0;
  for (const auto& tc : standalone_test::registry()) {
    const int before = standalone_test::gFailures;
    tc.fn();
    if (standalone_test::gFailures == before) {
      ++passed;
      std::cout << "[PASS] " << tc.suite << "." << tc.name << "\n";
    } else {
      std::cout << "[FAIL] " << tc.suite << "." << tc.name << "\n";
    }
  }
  std::cout << "Summary: " << passed << "/" << standalone_test::registry().size() << " tests passed, "
            << standalone_test::gFailures << " assertion failure(s).\n";
  return standalone_test::gFailures == 0 ? 0 : 1;
}
#endif
