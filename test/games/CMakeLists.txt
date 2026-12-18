add_executable(GamesCoreTest
  GamesCoreTest.cpp
  ${REPO_ROOT}/src/games/GameStorage.cpp
  ${REPO_ROOT}/src/games/Game2048Core.cpp
  ${REPO_ROOT}/src/games/MinesweeperCore.cpp
  ${REPO_ROOT}/src/games/SudokuCore.cpp
  ${REPO_ROOT}/src/games/SudokuSave.cpp
  ${REPO_ROOT}/src/games/WordleCore.cpp
  ${REPO_ROOT}/src/games/PicrossCore.cpp
  ${REPO_ROOT}/src/games/OthelloCore.cpp
  ${REPO_ROOT}/src/games/SolitaireCore.cpp
  ${REPO_ROOT}/src/games/ChessCore.cpp
  ${REPO_ROOT}/src/games/ChessEngine.cpp
  ${REPO_ROOT}/src/games/BoardGameSaves.cpp
)

target_include_directories(GamesCoreTest PRIVATE
  ${REPO_ROOT}/src
  ${REPO_ROOT}/src/games
)

target_link_libraries(GamesCoreTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(GamesCoreTest)
