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
    methods/cuckoo/cuckoo_source.cpp
)

# ── Include paths ─────────────────────────────────────────────────────────
# Both core_code/ and the PostgreSQL headers need to be on the include path.
target_include_directories(bench PRIVATE
    core_code/
    ${PostgreSQL_INCLUDE_DIRS}
)

# ── Link libraries ────────────────────────────────────────────────────────
target_link_libraries(bench PRIVATE
    ${PostgreSQL_LIBRARIES}
)

# ── Compiler flags ────────────────────────────────────────────────────────
# -O2        : optimize (important for meaningful timing benchmarks)
# -Wall      : catch common mistakes
# -Wextra    : catch more
target_compile_options(bench PRIVATE -O2 -Wall -Wextra)