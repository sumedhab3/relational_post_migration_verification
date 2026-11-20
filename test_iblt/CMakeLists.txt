# test_iblt/CMakeLists.txt
#
# Standalone build for the IBLT peeling test. Kept separate from the main
# benchmark build; it only borrows headers/libs from the parent directory.
#
# Build (from test_iblt/):
#   cmake -S . -B build && cmake --build build
cmake_minimum_required(VERSION 3.16)
project(IBLTPeelTest CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(PMDIV_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)

# ── Dependencies (same as the main build) ─────────────────────────────────
list(APPEND CMAKE_PREFIX_PATH "/opt/homebrew/opt/postgresql@14")
find_package(PostgreSQL REQUIRED)

find_path(MYSQL_INCLUDE_DIR NAMES mysql.h PATH_SUFFIXES mysql)
find_library(MYSQL_LIBRARY NAMES mysqlclient)

# ── Target ────────────────────────────────────────────────────────────────
add_executable(iblt_peel_test
    test_iblt_main.cpp
    ${PMDIV_ROOT}/core_code/logger.cpp
)

target_include_directories(iblt_peel_test PRIVATE
    ${PMDIV_ROOT}/core_code
    ${PMDIV_ROOT}/include
    ${PostgreSQL_INCLUDE_DIRS}
)

target_link_directories(iblt_peel_test PRIVATE ${PMDIV_ROOT}/lib)

find_package(Threads REQUIRED)

target_link_libraries(iblt_peel_test PRIVATE
    ${PostgreSQL_LIBRARIES}
    xxhash
    Threads::Threads
)

if(MYSQL_INCLUDE_DIR AND MYSQL_LIBRARY)
  target_include_directories(iblt_peel_test PRIVATE ${MYSQL_INCLUDE_DIR})
  target_link_libraries(iblt_peel_test PRIVATE ${MYSQL_LIBRARY})
  target_compile_definitions(iblt_peel_test PRIVATE PMDIV_HAVE_MYSQL)
endif()

target_compile_options(iblt_peel_test PRIVATE -O3 -march=native -Wall -Wextra)

# Find libxxhash in the parent lib/ at runtime.
set_target_properties(iblt_peel_test PROPERTIES
    BUILD_RPATH "${PMDIV_ROOT}/lib"
)
