add_executable(ReadBookYNotificationsTest
  ReadBookYNotificationsTest.cpp
  ${REPO_ROOT}/src/readbooky/ReadBookYErrors.cpp
  ${REPO_ROOT}/src/readbooky/ReadBookYNotifications.cpp
)

target_include_directories(ReadBookYNotificationsTest PRIVATE
  ${REPO_ROOT}/src/readbooky
)

target_link_libraries(ReadBookYNotificationsTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(ReadBookYNotificationsTest)
