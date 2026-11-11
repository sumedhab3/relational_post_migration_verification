# CMakeLists.txt  (lives at evaluations/)
cmake_minimum_required(VERSION 3.16)
project(ReconciliationBench CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(APPLE)
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -isysroot /Library/Developer/CommandLineTools/SDKs/MacOSX.sdk -I/Library/Developer/CommandLineTools/SDKs/MacOSX.sdk/usr/include/c++/v1")
endif()

# ── Find libpq ────────────────────────────────────────────────────────────
# libpq is the PostgreSQL C client library used by RowStream.
# Install on Ubuntu/Debian:  sudo apt install libpq-dev
# Install on macOS:          brew install libpq
list(APPEND CMAKE_PREFIX_PATH "/opt/homebrew/opt/postgresql@14")
find_package(PostgreSQL REQUIRED)

# ── Find OpenSSL ──────────────────────────────────────────────────────────
# Required by the RIBLT library (include/riblt/Crypto.h uses SHA256).
# Install on Ubuntu/Debian:  sudo apt install libssl-dev
# Install on macOS:          brew install openssl
find_package(OpenSSL REQUIRED)

# ── Find MySQL client (optional) ─────────────────────────────────────────
# Used by MySQLRowStream (core_code/datasource.hpp) so datasets can be
# reconciled against a MySQL source/verifier instead of Postgres. Unlike
# libpq, this is optional — if libmysqlclient isn't installed, the build
# still succeeds with Postgres + CSV support only, and requesting
# SourceKind::MySQL at runtime throws instead of failing to compile.
# Install on Ubuntu/Debian:  sudo apt install libmysqlclient-dev
# Install on macOS:          brew install mysql-client
find_path(MYSQL_INCLUDE_DIR NAMES mysql.h PATH_SUFFIXES mysql)
find_library(MYSQL_LIBRARY NAMES mysqlclient)

if(MYSQL_INCLUDE_DIR AND MYSQL_LIBRARY)
  message(STATUS "Found libmysqlclient — MySQL datasource enabled")
  set(PMDIV_HAVE_MYSQL TRUE)
else()
  message(WARNING "libmysqlclient not found — building without MySQL datasource support "
                  "(SourceKind::MySQL will throw at runtime). Install libmysqlclient-dev to enable it.")
endif()

# ── Source files ──────────────────────────────────────────────────────────

add_executable(bench
    core_code/main.cpp
    core_code/harness.cpp
    core_code/measure.cpp
    core_code/logger.cpp
    methods/hashtable/hashtable_source.cpp
    methods/iblt/iblt_source.cpp
    methods/cpi/cpi_source.cpp
    methods/rbsr/rbsr_source.cpp
    methods/merkle_tree/merkle_source.cpp
    methods/pinsketch/pinsketch_source.cpp
    methods/PBS/pbs_source.cpp
    methods/bloom/bloom_source.cpp
    methods/RIBLT/riblt_source.cpp
    methods/old_RIBLT/old_riblt_source.cpp
    methods/XOR/xor_source.cpp
    methods/BFUSE/bfuse_source.cpp
    methods/cuckoo/cuckoo_source.cpp
    methods/mbt_rlh/mbt_rlh_source.cpp
    methods/mbt/mbt_source.cpp
    methods/aggregates/aggregate_source.cpp
    methods/checksum/checksum_source.cpp
    methods/row_level_hashing/rlh_source.cpp
    methods/certainsync/certainsync_source.cpp
    include/certainsync/certainsync.cpp
    methods/PSR/psr_source.cpp
)

# ── Include paths ─────────────────────────────────────────────────────────
# Both core_code/ and the PostgreSQL headers need to be on the include path.
target_include_directories(bench PRIVATE
    core_code/
    ${PostgreSQL_INCLUDE_DIRS}
)

target_include_directories(bench PUBLIC ./include)

# ── Link libraries ────────────────────────────────────────────────────────
target_link_directories(bench PUBLIC ./lib ./include)

target_link_libraries(bench PRIVATE
    ${PostgreSQL_LIBRARIES}
    minisketch
    xxhash
    OpenSSL::Crypto
)

if(PMDIV_HAVE_MYSQL)
  target_include_directories(bench PRIVATE ${MYSQL_INCLUDE_DIR})
  target_link_libraries(bench PRIVATE ${MYSQL_LIBRARY})
  target_compile_definitions(bench PRIVATE PMDIV_HAVE_MYSQL)
endif()

# ── Compiler flags ────────────────────────────────────────────────────────
# -O2          : optimize (important for meaningful timing benchmarks)
# -march=native: enable auto-vectorization and SIMD
# -Wall        : catch common mistakes
# -Wextra      : catch more
target_compile_options(bench PRIVATE -O3 -march=native -Wall -Wextra)

set_target_properties(bench PROPERTIES
    LINK_FLAGS "-Wl,-rpath,\$ORIGIN/lib"
)

# ── Detect-and-repair experiment (repair/README.md) ───────────────────────
# Separate binary: runs methods through the unchanged Harness, then applies
# the reported differences to a scratch copy of the target table.

add_executable(repair_bench
    repair/repair_main.cpp
    repair/repair.cpp
    core_code/harness.cpp
    core_code/measure.cpp
    core_code/logger.cpp
    methods/row_level_hashing/rlh_source.cpp
    methods/RIBLT/riblt_source.cpp
    methods/mbt_rlh/mbt_rlh_source.cpp
    methods/bloom/bloom_source.cpp
    methods/aggregates/aggregate_source.cpp
)

target_include_directories(repair_bench PRIVATE
    core_code/
    ${PostgreSQL_INCLUDE_DIRS}
)

target_include_directories(repair_bench PUBLIC ./include)

target_link_directories(repair_bench PUBLIC ./lib ./include)

target_link_libraries(repair_bench PRIVATE
    ${PostgreSQL_LIBRARIES}
    xxhash
    OpenSSL::Crypto
)

target_compile_options(repair_bench PRIVATE -O3 -march=native -Wall -Wextra)

set_target_properties(repair_bench PROPERTIES
    LINK_FLAGS "-Wl,-rpath,\$ORIGIN/lib"
)