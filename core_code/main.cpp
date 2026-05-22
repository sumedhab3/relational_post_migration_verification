// core_code/main.cpp
#include <iostream>
#include "harness.hpp"
#include "logger.hpp"
#include "../methods/hashtable/hashtable_agents.hpp"
#include "../methods/iblt/iblt_agents.hpp"
#include "../methods/cpi/cpi_agents.hpp"
#include "../methods/rbsr/rbsr_agents.hpp"
#include "../methods/pinsketch/pinsketch_agents.hpp"
#include "../methods/merkle_tree/merkle_agents.hpp"
#include "../methods/PBS/pbs_agents.hpp"
#include "../methods/bloom/bloom_agents.hpp"
#include "../methods/RIBLT/riblt_agents.hpp"
#include "../methods/XOR/xor_agents.hpp"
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
    
    // const std::string conn =
    //     "host="    + env("PGHOST",     "130.63.92.140") +
    //     " dbname=" + env("PGDATABASE", "nyc_taxi")   +
    //     " user="   + env("PGUSER",     "postgresdv") +
    //     " password=" + env("PGPASSWORD", "postgresdv") +
    //     " port=" + env("PGPORT", "5432");

    const std::string conn =
        "host="    + env("PGHOST",     "localhost") +
        " dbname=" + env("PGDATABASE", "evals")   +
        " user="   + env("PGUSER",     "postgres") +
        " password=" + env("PGPASSWORD", "postgres") +
        " port=" + env("PGPORT", "5432");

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
            .name             = "nyctaxismall_vs_nyctaxismall",
            // No ORDER BY here — HashTable uses unordered_set so row order
            // does not matter.  Add ORDER BY only for methods whose algorithm
            // requires sorted input (e.g. sorted-merge, streaming diff).
            .source           = { conn, "SELECT * FROM nyctaxi_small" },
            .verifier         = { conn, "SELECT * FROM nyctaxi_small"   },
            .d = 100,
            .groundTruthSource   = { conn, "SELECT * FROM nyctaxi_small" },
            .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_small"   },
        },

        // {
        //     .name             = "nyctaxi_vs_nyctaxi",
        //     // No ORDER BY here — HashTable uses unordered_set so row order
        //     // does not matter.  Add ORDER BY only for methods whose algorithm
        //     // requires sorted input (e.g. sorted-merge, streaming diff).
        //     .source           = { conn, "SELECT * FROM nyctaxi" },
        //     .verifier         = { conn, "SELECT * FROM nyctaxi"   },
        //     .d = 100,
        //     .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
        //     .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi"   },
        // },

        // {
        //     .name             = "nyctaxi_vs_nyctaxi_clustered_trunc_size0",
        //     // No ORDER BY here — HashTable uses unordered_set so row order
        //     // does not matter.  Add ORDER BY only for methods whose algorithm
        //     // requires sorted input (e.g. sorted-merge, streaming diff).
        //     .source           = { conn, "SELECT * FROM nyctaxi" },
        //     .verifier         = { conn, "SELECT * FROM nyctaxi_clustered_trunc_size0"   },
        //     .d = 1300 * 2,
        //     .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
        //     .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_clustered_trunc_size0"   },
        // },

        // {
        //     .name             = "nyctaxi_vs_nyctaxi_clustered_trunc_size1",
        //     // No ORDER BY here — HashTable uses unordered_set so row order
        //     // does not matter.  Add ORDER BY only for methods whose algorithm
        //     // requires sorted input (e.g. sorted-merge, streaming diff).
        //     .source           = { conn, "SELECT * FROM nyctaxi" },
        //     .verifier         = { conn, "SELECT * FROM nyctaxi_clustered_trunc_size1"   },
        //     .d = 13000 * 2,
        //     .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
        //     .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_clustered_trunc_size1"   },
        // },

        // {
        //     .name             = "nyctaxi_vs_nyctaxi_clustered_trunc_size2",
        //     // No ORDER BY here — HashTable uses unordered_set so row order
        //     // does not matter.  Add ORDER BY only for methods whose algorithm
        //     // requires sorted input (e.g. sorted-merge, streaming diff).
        //     .source           = { conn, "SELECT * FROM nyctaxi" },
        //     .verifier         = { conn, "SELECT * FROM nyctaxi_clustered_trunc_size2"   },
        //     .d = 130000 * 2,
        //     .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
        //     .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_clustered_trunc_size2"   },
        // },
        
        // {
        //     .name             = "nyctaxi_vs_nyctaxi_clustered_trunc_size3",
        //     // No ORDER BY here — HashTable uses unordered_set so row order
        //     // does not matter.  Add ORDER BY only for methods whose algorithm
        //     // requires sorted input (e.g. sorted-merge, streaming diff).
        //     .source           = { conn, "SELECT * FROM nyctaxi" },
        //     .verifier         = { conn, "SELECT * FROM nyctaxi_clustered_trunc_size3"   },
        //     .d = 640000 * 2,
        //     .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
        //     .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_clustered_trunc_size3"   },
        // },

        // {
        //     .name             = "nyctaxi_vs_nyctaxi_clustered_trunc_size4",
        //     // No ORDER BY here — HashTable uses unordered_set so row order
        //     // does not matter.  Add ORDER BY only for methods whose algorithm
        //     // requires sorted input (e.g. sorted-merge, streaming diff).
        //     .source           = { conn, "SELECT * FROM nyctaxi" },
        //     .verifier         = { conn, "SELECT * FROM nyctaxi_clustered_trunc_size4"   },
        //     .d = 1300000 * 2,
        //     .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
        //     .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_clustered_trunc_size4"   },
        // },

        // {
        //     .name             = "nyctaxi_vs_nyctaxi_clustered_trunc_size5",
        //     // No ORDER BY here — HashTable uses unordered_set so row order
        //     // does not matter.  Add ORDER BY only for methods whose algorithm
        //     // requires sorted input (e.g. sorted-merge, streaming diff).
        //     .source           = { conn, "SELECT * FROM nyctaxi" },
        //     .verifier         = { conn, "SELECT * FROM nyctaxi_clustered_trunc_size5"   },
        //     .d = 3900000 * 2,
        //     .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
        //     .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_clustered_trunc_size5"   },
        // },

        // {
        //     .name             = "nyctaxi_vs_nyctaxi_rand_trunc_size0",
        //     // No ORDER BY here — HashTable uses unordered_set so row order
        //     // does not matter.  Add ORDER BY only for methods whose algorithm
        //     // requires sorted input (e.g. sorted-merge, streaming diff).
        //     .source           = { conn, "SELECT * FROM nyctaxi" },
        //     .verifier         = { conn, "SELECT * FROM nyctaxi_rand_trunc_size0"   },
        //     .d = 1300 * 2,
        //     .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
        //     .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_rand_trunc_size0"   },
        // },

        // {
        //     .name             = "nyctaxi_vs_nyctaxi_rand_trunc_size1",
        //     // No ORDER BY here — HashTable uses unordered_set so row order
        //     // does not matter.  Add ORDER BY only for methods whose algorithm
        //     // requires sorted input (e.g. sorted-merge, streaming diff).
        //     .source           = { conn, "SELECT * FROM nyctaxi" },
        //     .verifier         = { conn, "SELECT * FROM nyctaxi_rand_trunc_size1"   },
        //     .d = 13000 * 2,
        //     .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
        //     .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_rand_trunc_size1"   },
        // },

        // {
        //     .name             = "nyctaxi_vs_nyctaxi_rand_trunc_size2",
        //     // No ORDER BY here — HashTable uses unordered_set so row order
        //     // does not matter.  Add ORDER BY only for methods whose algorithm
        //     // requires sorted input (e.g. sorted-merge, streaming diff).
        //     .source           = { conn, "SELECT * FROM nyctaxi" },
        //     .verifier         = { conn, "SELECT * FROM nyctaxi_rand_trunc_size2"   },
        //     .d = 130000 * 2,
        //     .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
        //     .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_rand_trunc_size2"   },
        // },

        // {
        //     .name             = "nyctaxi_vs_nyctaxi_rand_trunc_size3",
        //     // No ORDER BY here — HashTable uses unordered_set so row order
        //     // does not matter.  Add ORDER BY only for methods whose algorithm
        //     // requires sorted input (e.g. sorted-merge, streaming diff).
        //     .source           = { conn, "SELECT * FROM nyctaxi" },
        //     .verifier         = { conn, "SELECT * FROM nyctaxi_rand_trunc_size3"   },
        //     .d = 640000 * 2,
        //     .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
        //     .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_rand_trunc_size3"   },
        // },

        // {
        //     .name             = "nyctaxi_vs_nyctaxi_rand_trunc_size4",
        //     // No ORDER BY here — HashTable uses unordered_set so row order
        //     // does not matter.  Add ORDER BY only for methods whose algorithm
        //     // requires sorted input (e.g. sorted-merge, streaming diff).
        //     .source           = { conn, "SELECT * FROM nyctaxi" },
        //     .verifier         = { conn, "SELECT * FROM nyctaxi_rand_trunc_size4"   },
        //     .d = 1300000 * 2,
        //     .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
        //     .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_rand_trunc_size4"   },
        // },

        // {
        //     .name             = "nyctaxi_vs_nyctaxi_rand_trunc_size5",
        //     // No ORDER BY here — HashTable uses unordered_set so row order
        //     // does not matter.  Add ORDER BY only for methods whose algorithm
        //     // requires sorted input (e.g. sorted-merge, streaming diff).
        //     .source           = { conn, "SELECT * FROM nyctaxi" },
        //     .verifier         = { conn, "SELECT * FROM nyctaxi_rand_trunc_size5"   },
        //     .d = 3900000 * 2,
        //     .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
        //     .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_rand_trunc_size5"   },
        // },

        
    };

    // ── Run each dataset ──────────────────────────────────────────────────
    Harness harness;

    // ── PBS runs ─────────────────────────────────────────────────────────
    // logn=8 → 255 sketch positions per group; t=10 → 10 diffs per group.
    // Tune groupNum and t so expected diffs per group < t.
    for (const auto& ds : datasets) {
        std::cout << "Running dataset [PBS]: " << ds.name << " ...\n";

        PBSSource   pbsSrc(8, 10, 4, 2, 42);
        PBSVerifier pbsVer(8, 10, 4, 2, 42);

        BenchmarkResult r = harness.run(pbsSrc, pbsVer, ds);

        Logger pbsLogger(ds.name + "_pbs", "pbs");
        pbsLogger.log("Dataset: " + ds.name + " [PBS logn=8 t=10 groups=4 split=2]");
        pbsLogger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    // ── Pinsketch runs ────────────────────────────────────────────────

    for (const auto& ds : datasets) {
        std::cout << "Running dataset: " << ds.name << " ...\n";

        PinsketchSource src((uint32_t)12, (size_t)ds.d);
        PinsketchVerifier ver((uint32_t)12, (size_t)ds.d);

        BenchmarkResult r = harness.run(src, ver, ds);

        // Write results to logs/<datasetName>_YYYYMMDD_HHMMSS.log
        Logger logger(ds.name + "_PS", "pinsketch");
        logger.log("Dataset: " + ds.name);
        logger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    // // ── Hashtable runs ─────────────────────────────────────────────────────────
    // for (const auto& ds : datasets) {
    //     std::cout << "Running dataset: " << ds.name << " ...\n";

    //     // Agents are stateful — construct a fresh pair for every run.
    //     HashTableSource   src;
    //     HashTableVerifier ver;

    //     BenchmarkResult r = harness.run(src, ver, ds);

    //     // Write results to logs/<datasetName>_YYYYMMDD_HHMMSS.log
    //     Logger logger(ds.name + "_HT", "hash_table");
    //     logger.log("Dataset: " + ds.name);
    //     logger.logResult(r);

    //     std::cout << "  Done. TP=" << r.truePositives
    //               << " FP=" << r.falsePositives
    //               << " FN=" << r.falseNegatives
    //               << "  Differing rows: " << r.differingKeys.size()
    //               << "\n";
    // }

    // ── IBLT runs ─────────────────────────────────────────────────────────
    // IBLT excels when the symmetric difference d is small relative to n.
    // For reliable peeling you need numCells >= ~1.5 * d.  If d is large
    // (as with customer_vs_orders where every row differs), peeling will fail
    // and "__IBLT_PEELING_FAILED__" will appear as the last reported key.
    // Tune the numCells constructor argument to match your expected d.
    // for (const auto& ds : datasets) {
    //     std::cout << "Running dataset [IBLT]: " << ds.name << " ...\n";

    //     IBLTSource   ibltSrc(ds.d * 1.5, 3);   // 200 cells, 3 hash functions (default)
    //     IBLTVerifier ibltVer(ds.d * 1.5, 3);  // the two values must be the same

    //     BenchmarkResult r = harness.run(ibltSrc, ibltVer, ds);

    //     Logger ibltLogger(ds.name + "_iblt", "iblt");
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

    //     CPISource   cpiSrc(ds.d);
    //     CPIVerifier cpiVer;

    //     BenchmarkResult r = harness.run(cpiSrc, cpiVer, ds);

    //     Logger cpiLogger(ds.name + "_cpi", "cpi");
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

    //     Logger rbsrLogger(ds.name + "_rbsr", "rbsr");
    //     rbsrLogger.log("Dataset: " + ds.name + " [RBSR splitFactor=16 leafThreshold=16]");
    //     rbsrLogger.logResult(r);

    //     std::cout << "  Done. TP=" << r.truePositives
    //               << " FP=" << r.falsePositives
    //               << " FN=" << r.falseNegatives
    //               << "  Differing rows: " << r.differingKeys.size()
    //               << "\n";
    // }

    // ── Merkle tree runs ──────────────────────────────────────────────────────
    // One-shot: source sends the full sorted Merkle tree (node hashes + leaf
    // keys). Verifier compares root hashes for a fast identical-set check,
    // then falls back to a sorted merge for the symmetric difference.
    for (const auto& ds : datasets) {
        std::cout << "Running dataset [MerkleTree]: " << ds.name << " ...\n";

        MerkleTreeSource   mtSrc;
        MerkleTreeVerifier mtVer;

        BenchmarkResult r = harness.run(mtSrc, mtVer, ds);

        Logger mtLogger(ds.name + "_mt", "merkle_tree");
        mtLogger.log("Dataset: " + ds.name + " [MerkleTree]");
        mtLogger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    // ── Bloom filter runs ─────────────────────────────────────────────────────
    // Two-round protocol: source sends BF, verifier finds verifier-only diffs
    // and replies with its own BF; source sends source-only keys in round 2.
    // bitsPerEntry=10 / numHashes=7 → ~0.32% false-positive rate per lookup.
    // False positives suppress true diffs, so expect some FN at high d.
    for (const auto& ds : datasets) {
        std::cout << "Running dataset [Bloom]: " << ds.name << " ...\n";

        BloomSource   bloomSrc(12, 8);
        BloomVerifier bloomVer(12, 8);

        BenchmarkResult r = harness.run(bloomSrc, bloomVer, ds);

        Logger bloomLogger(ds.name + "_bloom", "bloom");
        bloomLogger.log("Dataset: " + ds.name + " [Bloom bitsPerEntry=10 numHashes=7]");
        bloomLogger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    // ── RIBLT runs ────────────────────────────────────────────────────────────
    // numSymbols >= ~1.5 * d for reliable peeling.  Uses the RIBLT library
    // (include/riblt/) which is based on the Rateless IBLT paper.
    for (const auto& ds : datasets) {
        std::cout << "Running dataset [RIBLT]: " << ds.name << " ...\n";

        RIBLTSource   ribltSrc(static_cast<size_t>(ds.d * 1.5));
        RIBLTVerifier ribltVer(static_cast<size_t>(ds.d * 1.5));

        BenchmarkResult r = harness.run(ribltSrc, ribltVer, ds);

        Logger ribltLogger(ds.name + "_riblt", "riblt");
        ribltLogger.log("Dataset: " + ds.name + " [RIBLT numSymbols=" + std::to_string(ds.d * 3 / 2) + "]");
        ribltLogger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    // ── XOR filter runs ───────────────────────────────────────────────────────
    // Two-round protocol identical in structure to Bloom but using xor8 (~0.3%
    // FP rate, ~9.84 bits/key) instead of a Bloom filter (~1% FP, 10 bits/key).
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
        std::cout << "Running dataset [XorFilter]: " << ds.name << " ...\n";

        XorFilterSource   xorSrc;
        XorFilterVerifier xorVer;

        BenchmarkResult r = harness.run(xorSrc, xorVer, ds);

        Logger xorLogger(ds.name + "_xor", "xor");
        xorLogger.log("Dataset: " + ds.name + " [XorFilter xor8 ~0.3% FP]");
        xorLogger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    std::cout << "\nAll runs complete. Results written to logs/\n";
    return 0;
}
