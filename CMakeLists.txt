cmake_minimum_required(VERSION 3.10)

project(DATA_VERIFICATION VERSION 1.0)

set(CMAKE_CXX_STANDARD 11)

add_executable(main src/test_pinsketch.cpp)

target_include_directories(main PUBLIC ./include)
target_link_directories(main PUBLIC ./lib)
target_link_libraries(main PUBLIC spdlog xxhash minisketch)
# target_compile_options(main PUBLIC -02)

set_target_properties(main PROPERTIES OUTPUT_NAME "main")
