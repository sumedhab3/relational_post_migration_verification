// result.hpp
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
#include "measure.hpp"

// ── Per-agent accumulated cost ────────────────────────────────────────────
// Covers everything that runs on one "machine": init + all round work.
// Time is summed across all phases; memory is the global peak across all phases.
struct AgentCost {
    double cpuNs          = 0;
    size_t peakCppBytes   = 0;  // peak C++ heap across all calls
    size_t totalRssGrowth = 0;  // sum of RSS deltas across all calls

    void record(const MeasureResult& r) {
        cpuNs         += r.cpuNs;
        if (r.peakCppBytes > peakCppBytes) peakCppBytes = r.peakCppBytes;
        // RSS growth is summed, not max'd.
        // Rationale: RSS doesn't drop between calls the way heap does —
        // the OS keeps pages mapped even after free(). So the delta per
        // call is how much NEW physical memory was committed, and summing
        // across calls gives total new memory committed for this agent.
        totalRssGrowth += r.rssGrowthBytes;
    }
};

// ── Per-round communication record ───────────────────────────────────────
struct RoundRecord {
    int    roundIndex       = 0;
    size_t srcToVerBytes    = 0;  // bytes sent source → verifier this round
    size_t verToSrcBytes    = 0;  // bytes sent verifier → source (feedback)
};

// ── Full benchmark result ─────────────────────────────────────────────────
struct BenchmarkResult {
    AgentCost source;
    AgentCost verifier;

    // Communication geometry
    std::vector<RoundRecord> rounds;         // one entry per exchange
    size_t totalBytesTransferred() const {
        size_t t = 0;
        for (auto& r : rounds) t += r.srcToVerBytes + r.verToSrcBytes;
        return t;
    }

    // Correctness (filled after protocol completes)
    int truePositives  = 0;
    int falsePositives = 0;
    int falseNegatives = 0;

    // Row keys the verifier reported as differing between the two datasets.
    // True positives are keys present in both this list and the ground-truth
    // symmetric difference; false positives are extras; false negatives are
    // ground-truth keys the verifier missed.
    std::vector<std::string> differingKeys;
};