// harness.hpp
#pragma once
#include <unordered_set>
#include <unordered_map>
#include "agent.hpp"
#include "result.hpp"
#include "datasource.hpp"

/// Configuration for a single dataset pair to benchmark.
struct DatasetConfig {
    std::string name;    // human-readable label used in log filenames + output

    DbConfig source;     // connStr + query for the source agent
    DbConfig verifier;   // connStr + query for the verifier agent

    int d = 0; // parameter d for some methods

    /// Queries used ONLY for ground-truth TP/FP/FN computation — never
    /// passed to the agents.  Typically identical to source/verifier unless
    /// the agents transform rows (e.g. hashing) before storing them.
    DbConfig groundTruthSource;
    DbConfig groundTruthVerifier;
};

class Harness {
public:
    bool skipCorrectness = false;

    BenchmarkResult run(SourceAgent& src, VerifierAgent& ver,
                        const DatasetConfig& cfg);

private:
    // Streams a full dataset from PG into a count map of row keys.
    // Used only for ground truth computation — not part of any measurement.
    std::unordered_map<std::string, int> loadKeyCounts(const DbConfig& cfg);
};