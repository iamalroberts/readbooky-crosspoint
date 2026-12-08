add_executable(ReadBookYDiagnosticsTest
  ReadBookYDiagnosticsTest.cpp
  ${REPO_ROOT}/src/readbooky/ReadBookYErrors.cpp
  ${REPO_ROOT}/src/readbooky/ReadBookYLog.cpp
  ${REPO_ROOT}/src/readbooky/ReadBookYDiagnostics.cpp
)

target_include_directories(ReadBookYDiagnosticsTest PRIVATE
  ${REPO_ROOT}/src/readbooky
)

target_link_libraries(ReadBookYDiagnosticsTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(ReadBookYDiagnosticsTest)
