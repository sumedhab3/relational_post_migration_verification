// core_code/main.cpp
#include <iostream>
#include "harness.hpp"
#include "logger.hpp"
#include "../methods/hashtable/hashtable_agents.hpp"

int main() {
    // ── Connection string ─────────────────────────────────────────────────
    // Reads host, database, and user from environment variables with fallbacks.
    // Set PGPASSWORD in your shell — libpq picks it up automatically so it
    // never needs to appear in source code.
    //   export PGHOST=localhost PGDATABASE=tpchnew PGUSER=sumedha. PGPASSWORD=secret
    auto env = [](const char* var, const char* fallback) -> std::string {
        const char* v = std::getenv(var);
        return v ? v : fallback;
    };
    const std::string conn =
        "host="    + env("PGHOST",     "localhost") +
        " dbname=" + env("PGDATABASE", "tpchnew")   +
        " user="   + env("PGUSER",     "sumedha.");

    // ── Dataset configurations ────────────────────────────────────────────
    // Each entry defines one benchmark run.  Both sides must return the same
    // columns (or at least comparable rowKey() output) for reconciliation to
    // be meaningful.  groundTruth queries can mirror source/verifier exactly
    // unless your agents transform rows before storing (e.g. hashing).
    //
    // To add a new dataset: copy one block, set a unique name, and supply
    // the two SQL queries.  See DEVELOPING.md for the full guide.
    std::vector<DatasetConfig> datasets = {
        {
            .name             = "customer_vs_orders",
            // No ORDER BY here — HashTable uses unordered_set so row order
            // does not matter.  Add ORDER BY only for methods whose algorithm
            // requires sorted input (e.g. sorted-merge, streaming diff).
            .source           = { conn, "SELECT * FROM customer" },
            .verifier         = { conn, "SELECT * FROM orders"   },
            .groundTruthSource   = { conn, "SELECT * FROM customer" },
            .groundTruthVerifier = { conn, "SELECT * FROM orders"   },
        },
        // ── Add more datasets here ────────────────────────────────────────
        // {
        //     .name             = "lineitem_vs_partsupp",
        //     .source           = { conn, "SELECT * FROM lineitem  ORDER BY l_orderkey" },
        //     .verifier         = { conn, "SELECT * FROM partsupp  ORDER BY ps_partkey" },
        //     .groundTruthSource   = { conn, "SELECT * FROM lineitem  ORDER BY l_orderkey" },
        //     .groundTruthVerifier = { conn, "SELECT * FROM partsupp  ORDER BY ps_partkey" },
        // },
    };

    // ── Run each dataset ──────────────────────────────────────────────────
    Harness harness;

    for (const auto& ds : datasets) {
        std::cout << "Running dataset: " << ds.name << " ...\n";

        // Agents are stateful — construct a fresh pair for every run.
        HashTableSource   src;
        HashTableVerifier ver;

        BenchmarkResult r = harness.run(src, ver, ds);

        // Write results to logs/<datasetName>_YYYYMMDD_HHMMSS.log
        Logger logger(ds.name);
        logger.log("Dataset: " + ds.name);
        logger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    std::cout << "\nAll runs complete. Results written to logs/\n";
    return 0;
}
