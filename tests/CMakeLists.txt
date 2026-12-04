project(Google_tests)

# adding the Google_Tests_run target
add_executable(google_tests
    InitialisationTests.cpp
    InsertingDataTests.cpp
    )

# linking Google_Tests_run with the main project which will be tested
target_link_libraries(google_tests ${CMAKE_PROJECT_NAME}_lib)

target_link_libraries(google_tests gtest gtest_main)