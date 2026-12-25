add_executable(ReadBookYBookPagesTest
  ReadBookYBookPagesTest.cpp
  ${REPO_ROOT}/src/readbooky/ReadBookYBookPages.cpp
)

target_include_directories(ReadBookYBookPagesTest PRIVATE
  ${REPO_ROOT}/src/readbooky
  ${REPO_ROOT}/lib/Epub
)

target_link_libraries(ReadBookYBookPagesTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(ReadBookYBookPagesTest)
