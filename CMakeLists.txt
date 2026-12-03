cmake_minimum_required(VERSION 4.4)
project(MicroDb)

set(CMAKE_CXX_STANDARD 20)

add_library(MicroDb STATIC src/library.cpp)
