cmake_minimum_required(VERSION 3.16)
project(teaching_management LANGUAGES CXX)

set(CMAKE_CXX_EXTENSIONS OFF)

add_library(teaching_core src/grade_book.cpp)
target_include_directories(teaching_core PUBLIC include)
target_compile_features(teaching_core PUBLIC cxx_std_17)

add_library(teaching_csv src/csv_store.cpp)
target_link_libraries(teaching_csv PUBLIC teaching_core)

add_executable(teaching src/main.cpp)
target_link_libraries(teaching PRIVATE teaching_csv)
