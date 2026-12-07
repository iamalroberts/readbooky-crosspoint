add_executable(ReadBookYNotebookTest
  ReadBookYNotebookTest.cpp
  ${REPO_ROOT}/src/readbooky/ReadBookYNotebook.cpp
)

target_include_directories(ReadBookYNotebookTest PRIVATE
  ${REPO_ROOT}/src/readbooky
)

target_link_libraries(ReadBookYNotebookTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(ReadBookYNotebookTest)
