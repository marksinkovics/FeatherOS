cmake_minimum_required(VERSION 3.20)
project(hello_cmake CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(shapes STATIC shapes/shapes.cpp shapes/stats.cpp)
target_include_directories(shapes PUBLIC shapes)

add_executable(hello_cmake app/main.cpp)
target_link_libraries(hello_cmake PRIVATE shapes)
