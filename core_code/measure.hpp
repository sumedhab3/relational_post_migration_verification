#pragma once
#include <cstdlib>
#include <cstddef>
#include <ctime>
#include <new>
#include <stdexcept>
#include <cstdio>
#include <unistd.h>
#include <malloc.h>

// ─────────────────────────────────────────────────────────────────────────
// PART 1: RSS reader + glibc heap reader
//
// RSS (Resident Set Size): total physical memory pages mapped for this
// process. Catches everything (C++ new, libpq malloc, stack, mmap) but
// is noisy — background activity in other threads shows up here too.
//
// We read from /proc/self/statm (one line, space-separated) rather than
// /proc/self/status to avoid scanning many lines.
//
// glibcHeapBytes(): reads glibc malloc arena stats via mallinfo2().
// Captures both C++ new (which delegates to malloc) and libpq malloc,
// without the whole-process noise of RSS. Requires glibc 2.33+.
// Does NOT capture mmap'd regions above MMAP_THRESHOLD (~128 KB) —
// those are counted in hblkhd and added in.
//
// Returns bytes. Returns 0 on non-Linux platforms gracefully.
// ─────────────────────────────────────────────────────────────────────────

inline size_t currentRssBytes() {
    FILE* f = fopen("/proc/self/statm", "r");
    if (!f) return 0;
    long total = 0, rss = 0;
    fscanf(f, "%ld %ld", &total, &rss);
    fclose(f);
    return static_cast<size_t>(rss) * static_cast<size_t>(sysconf(_SC_PAGESIZE));
}

inline size_t glibcHeapBytes() {
    struct mallinfo2 mi = mallinfo2();
    return mi.uordblks + mi.hblkhd;
}

// ─────────────────────────────────────────────────────────────────────────
// PART 2: MeasureResult
// ─────────────────────────────────────────────────────────────────────────

struct MeasureResult {
    double cpuNs               = 0;  // CPU nanoseconds (thread-local, immune to scheduling)

    size_t glibcHeapGrowthBytes = 0; // glibc malloc delta (uordblks + hblkhd)
                                     // → catches C++ new AND libpq malloc
                                     // → less noisy than RSS (arena-local, not OS pages)

    size_t rssGrowthBytes       = 0; // RSS delta (whole-process, before → after)
                                     // → catches everything including large mmap regions
                                     // → noisy: includes unrelated background allocations
};

// ─────────────────────────────────────────────────────────────────────────
// PART 3: MeasureScope
// ─────────────────────────────────────────────────────────────────────────

class MeasureScope {
public:
    MeasureScope() {
        heap_start_ = glibcHeapBytes();
        rss_start_  = currentRssBytes();
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t_start_);
        active_ = true;
    }

    MeasureResult stop() {
        if (!active_) return last_;
        active_ = false;

        struct timespec t_end;
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t_end);
        size_t heap_end = glibcHeapBytes();
        size_t rss_end  = currentRssBytes();

        double ns = static_cast<double>(t_end.tv_sec  - t_start_.tv_sec)  * 1e9
                  + static_cast<double>(t_end.tv_nsec - t_start_.tv_nsec);

        last_ = {
            .cpuNs               = ns,
            .glibcHeapGrowthBytes = (heap_end > heap_start_) ? (heap_end - heap_start_) : 0,
            .rssGrowthBytes       = (rss_end  > rss_start_)  ? (rss_end  - rss_start_)  : 0,
        };
        return last_;
    }

    ~MeasureScope() { active_ = false; }

private:
    struct timespec t_start_{};
    size_t          heap_start_ = 0;
    size_t          rss_start_  = 0;
    bool            active_     = false;
    MeasureResult   last_{};
};