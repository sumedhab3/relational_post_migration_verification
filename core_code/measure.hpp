#pragma once
#include <cstdlib>
#include <cstddef>
#include <ctime>
#include <new>
#include <stdexcept>
#include <fstream>   // for RSS reading
#include <string>

// ─────────────────────────────────────────────────────────────────────────
// PART 1: Thread-local C++ allocation tracker (unchanged)
// Tracks operator new/delete only — C++ heap, not malloc from C libraries.
// ─────────────────────────────────────────────────────────────────────────

struct AllocState {
    size_t currentBytes = 0;
    size_t peakBytes    = 0;
    bool   active       = false;
};

inline thread_local AllocState g_allocState;

// inline 
// in measure.hpp, replace the definitions with just declarations:
void* operator new(std::size_t sz);
void  operator delete(void* ptr) noexcept;
void* operator new[](std::size_t sz);
void  operator delete[](void* ptr) noexcept;




// ─────────────────────────────────────────────────────────────────────────
// PART 2: RSS reader
//
// RSS (Resident Set Size) = total physical memory pages currently mapped
// for this process, as reported by the kernel. Includes everything:
// C++ heap, malloc from C libraries (libpq), stack, mmap'd regions.
//
// We read this from /proc/self/status, which the Linux kernel updates
// after every allocation. This is coarser than operator new tracking
// (whole-process, not per-call) but catches malloc that we can't intercept.
//
// Returns bytes. Returns 0 on non-Linux platforms gracefully.
// ─────────────────────────────────────────────────────────────────────────

inline size_t currentRssBytes() {
    std::ifstream f("/proc/self/status");
    if (!f.is_open()) return 0;

    std::string line;
    while (std::getline(f, line)) {
        // VmRSS line looks like: "VmRSS:     14532 kB"
        if (line.rfind("VmRSS:", 0) == 0) {
            size_t kb = 0;
            // Parse the number after the colon
            const char* p = line.c_str() + 6; // skip "VmRSS:"
            while (*p == ' ' || *p == '\t') p++;
            while (*p >= '0' && *p <= '9') { kb = kb * 10 + (*p - '0'); p++; }
            return kb * 1024;
        }
    }
    return 0;
}

// ─────────────────────────────────────────────────────────────────────────
// PART 3: MeasureResult — now carries both memory views
// ─────────────────────────────────────────────────────────────────────────

struct MeasureResult {
    double cpuNs         = 0;  // CPU nanoseconds (thread-local, immune to scheduling)

    // Two memory views — use both, they measure different things:
    size_t peakCppBytes  = 0;  // peak C++ heap (operator new only)
                               // → accurate for method's own data structures
                               // → misses libpq, other C library malloc

    size_t rssGrowthBytes = 0; // RSS delta (whole-process, before → after)
                               // → catches libpq and all malloc
                               // → noisy: includes unrelated background allocations
                               // → can be negative if GC/free happens concurrently
};

// ─────────────────────────────────────────────────────────────────────────
// PART 4: MeasureScope — now snapshots RSS at start and stop
// ─────────────────────────────────────────────────────────────────────────

class MeasureScope {
public:
    MeasureScope() {
        // Reset C++ tracker
        g_allocState = {0, 0, true};

        // Snapshot RSS before the call
        rss_start_ = currentRssBytes();

        // Snapshot CPU time (thread-local, nanosecond precision)
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t_start_);
    }

    MeasureResult stop() {
        if (!g_allocState.active) return last_;

        // CPU time snapshot
        struct timespec t_end;
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t_end);

        // RSS snapshot after the call
        size_t rss_end = currentRssBytes();

        g_allocState.active = false;

        double ns = static_cast<double>(t_end.tv_sec  - t_start_.tv_sec)  * 1e9
                  + static_cast<double>(t_end.tv_nsec - t_start_.tv_nsec);

        // RSS delta: how much more physical memory the process is using.
        // We clamp to 0 — a negative delta just means memory was freed
        // concurrently, which isn't meaningful for our purposes.
        size_t rss_growth = (rss_end > rss_start_) ? (rss_end - rss_start_) : 0;

        last_ = {
            .cpuNs          = ns,
            .peakCppBytes   = g_allocState.peakBytes,
            .rssGrowthBytes = rss_growth
        };
        return last_;
    }

    ~MeasureScope() {
        g_allocState.active = false;
    }

private:
    struct timespec t_start_{};
    size_t          rss_start_ = 0;
    MeasureResult   last_{};
};