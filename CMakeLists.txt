cmake_minimum_required(VERSION 4.4)
project(MicroDb)


set(CMAKE_CXX_STANDARD 20)
add_library(${CMAKE_PROJECT_NAME}_run STATIC src/library.cpp)
#add_executable(${CMAKE_PROJECT_NAME}_run src/main.cpp)

# set this flag when running coverage tests in Clion
#set(CMAKE_CXX_FLAGS "--coverage")

# generate debug information
#set(CMAKE_CXX_FLAGS "-g -Os")
set(CMAKE_CXX_FLAGS "-g")

include_directories(src)
add_subdirectory(src)

add_subdirectory(tests)

include(FetchContent)
FetchContent_Declare(
        googletest
        GIT_REPOSITORY https://github.com/google/googletest.git
        GIT_TAG v1.18.0
)

set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

target_link_libraries(${CMAKE_PROJECT_NAME}_run ${CMAKE_PROJECT_NAME}_lib)