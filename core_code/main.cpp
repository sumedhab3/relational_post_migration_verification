// core_code/main.cpp
#include <iostream>
#include "harness.hpp"
#include "logger.hpp"
#include "../methods/hashtable/hashtable_agents.hpp"
#include "../methods/iblt/iblt_agents.hpp"
#include "../methods/cpi/cpi_agents.hpp"
#include "../methods/rbsr/rbsr_agents.hpp"
#include "../methods/cuckoo/cuckoo_agents.hpp"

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
        // {
        //     .name             = "customer_vs_orders",
        //     // No ORDER BY here — HashTable uses unordered_set so row order
        //     // does not matter.  Add ORDER BY only for methods whose algorithm
        //     // requires sorted input (e.g. sorted-merge, streaming diff).
        //     .source           = { conn, "SELECT * FROM customer" },
        //     .verifier         = { conn, "SELECT * FROM orders"   },
        //     .groundTruthSource   = { conn, "SELECT * FROM customer" },
        //     .groundTruthVerifier = { conn, "SELECT * FROM orders"   },
        // },

        {
            .name             = "nation_vs_nation",
            // No ORDER BY here — HashTable uses unordered_set so row order
            // does not matter.  Add ORDER BY only for methods whose algorithm
            // requires sorted input (e.g. sorted-merge, streaming diff).
            .source           = { conn, "SELECT * FROM nation" },
            .verifier         = { conn, "SELECT * FROM nation"   },
            .groundTruthSource   = { conn, "SELECT * FROM nation" },
            .groundTruthVerifier = { conn, "SELECT * FROM nation"   },
        },

        {
            .name             = "nation_vs_region",
            // No ORDER BY here — HashTable uses unordered_set so row order
            // does not matter.  Add ORDER BY only for methods whose algorithm
            // requires sorted input (e.g. sorted-merge, streaming diff).
            .source           = { conn, "SELECT * FROM nation" },
            .verifier         = { conn, "SELECT * FROM region"   },
            .groundTruthSource   = { conn, "SELECT * FROM nation" },
            .groundTruthVerifier = { conn, "SELECT * FROM region"   },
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



    // ── Hashtable runs ─────────────────────────────────────────────────────────
    // for (const auto& ds : datasets) {
    //     std::cout << "Running dataset: " << ds.name << " ...\n";

    //     // Agents are stateful — construct a fresh pair for every run.
    //     HashTableSource   src;
    //     HashTableVerifier ver;

    //     BenchmarkResult r = harness.run(src, ver, ds);

    //     // Write results to logs/<datasetName>_YYYYMMDD_HHMMSS.log
    //     Logger logger(ds.name);
    //     logger.log("Dataset: " + ds.name);
    //     logger.logResult(r);

    //     std::cout << "  Done. TP=" << r.truePositives
    //               << " FP=" << r.falsePositives
    //               << " FN=" << r.falseNegatives
    //               << "  Differing rows: " << r.differingKeys.size()
    //               << "\n";
    // }

    // // ── IBLT runs ─────────────────────────────────────────────────────────
    // // IBLT excels when the symmetric difference d is small relative to n.
    // // For reliable peeling you need numCells >= ~1.5 * d.  If d is large
    // // (as with customer_vs_orders where every row differs), peeling will fail
    // // and "__IBLT_PEELING_FAILED__" will appear as the last reported key.
    // // Tune the numCells constructor argument to match your expected d.
    // for (const auto& ds : datasets) {
    //     std::cout << "Running dataset [IBLT]: " << ds.name << " ...\n";

    //     IBLTSource   ibltSrc(5000, 4);   // 200 cells, 3 hash functions (default)
    //     IBLTVerifier ibltVer(5000, 4);  // the two values must be the same

    //     BenchmarkResult r = harness.run(ibltSrc, ibltVer, ds);

    //     Logger ibltLogger(ds.name + "_iblt");
    //     ibltLogger.log("Dataset: " + ds.name + " [IBLT]");
    //     ibltLogger.logResult(r);

    //     std::cout << "  Done. TP=" << r.truePositives
    //               << " FP=" << r.falsePositives
    //               << " FN=" << r.falseNegatives
    //               << "  Differing rows: " << r.differingKeys.size()
    //               << "\n";
    // }

    // // ── CPI runs ──────────────────────────────────────────────────────────────
    // // maxDiff must be ≥ |src △ ver|.  For nation_vs_nation: 0 differences,
    // // but we set 10 as a safe lower bound.  For nation_vs_region: all rows
    // // differ so maxDiff should be ≥ |nation| + |region| ≈ 25+5 = 30.
    // for (const auto& ds : datasets) {
    //     std::cout << "Running dataset [CPI]: " << ds.name << " ...\n";

    //     CPISource   cpiSrc(40);
    //     CPIVerifier cpiVer;

    //     BenchmarkResult r = harness.run(cpiSrc, cpiVer, ds);

    //     Logger cpiLogger(ds.name + "_cpi");
    //     cpiLogger.log("Dataset: " + ds.name + " [CPI maxDiff=50]");
    //     cpiLogger.logResult(r);

    //     std::cout << "  Done. TP=" << r.truePositives
    //               << " FP=" << r.falsePositives
    //               << " FN=" << r.falseNegatives
    //               << "  Differing rows: " << r.differingKeys.size()
    //               << "\n";
    // }

    // // ── RBSR runs ─────────────────────────────────────────────────────────────
    // // splitFactor=16 and leafThreshold=16 match the negentropy defaults.
    // // These parameters trade rounds vs. message size; defaults work well for
    // // both small and large datasets.
    // for (const auto& ds : datasets) {
    //     std::cout << "Running dataset [RBSR]: " << ds.name << " ...\n";

    //     RBSRSource   rbsrSrc(16, 16);
    //     RBSRVerifier rbsrVer(16, 16);

    //     BenchmarkResult r = harness.run(rbsrSrc, rbsrVer, ds);

    //     Logger rbsrLogger(ds.name + "_rbsr");
    //     rbsrLogger.log("Dataset: " + ds.name + " [RBSR splitFactor=16 leafThreshold=16]");
    //     rbsrLogger.logResult(r);

    //     std::cout << "  Done. TP=" << r.truePositives
    //               << " FP=" << r.falsePositives
    //               << " FN=" << r.falseNegatives
    //               << "  Differing rows: " << r.differingKeys.size()
    //               << "\n";
    // }

    // ── Cuckoo Filter runs ────────────────────────────────────────────────────
    // bitsPerFP=16 → FPR ≈ 2*4/65536 ≈ 0.006 % during the intermediate round.
    // The final result is exact (FP correction performed by the source).
    for (const auto& ds : datasets) {
        std::cout << "Running dataset [CuckooFilter]: " << ds.name << " ...\n";

        CuckooFilterSource   cfSrc(16, 4);
        CuckooFilterVerifier cfVer(16, 4);

        BenchmarkResult r = harness.run(cfSrc, cfVer, ds);

        Logger cfLogger(ds.name + "_cuckoo");
        cfLogger.log("Dataset: " + ds.name + " [CuckooFilter bitsPerFP=16 bucketSize=4]");
        cfLogger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    std::cout << "\nAll runs complete. Results written to logs/\n";
    return 0;
}
