// core_code/main.cpp
#include <cmath>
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
#include "../methods/mbt/mbt_agents.hpp"
#include "../methods/aggregates/aggregate_agents.hpp"
#include "../methods/checksum/checksum_agents.hpp"
#include "../methods/row_level_hashing/rlh_agents.hpp"
#include "../methods/certainsync/certainsync_agents.hpp"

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
        "host="    + env("PGHOST",     "130.63.92.140") +
        " dbname=" + env("PGDATABASE", "nyc_taxi")   +
        " user="   + env("PGUSER",     "postgresdv") +
        " password=" + env("PGPASSWORD", "postgresdv") +
        " port=" + env("PGPORT", "5432");1

    // const std::string conn =
    //     "host="    + env("PGHOST",     "localhost") +
    //     " dbname=" + env("PGDATABASE", "evals")   +
    //     " user="   + env("PGUSER",     "postgres") +
    //     " password=" + env("PGPASSWORD", "postgres") +
    //     " port=" + env("PGPORT", "5432");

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
        //     .name             = "nyctaxismall_vs_nyctaxismaller",
        //     // No ORDER BY here — HashTable uses unordered_set so row order
        //     // does not matter.  Add ORDER BY only for methods whose algorithm
        //     // requires sorted input (e.g. sorted-merge, streaming diff).
        //     .source           = { conn, "SELECT * FROM nyctaxi_small" },
        //     .verifier         = { conn, "SELECT * FROM nyctaxi_smaller"   },
        //     .d = 10000,
        //     .groundTruthSource   = { conn, "SELECT * FROM nyctaxi_small" },
        //     .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_smaller"   },
        // },

        {
            .name             = "nyctaxi_vs_nyctaxi",
            // No ORDER BY here — HashTable uses unordered_set so row order
            // does not matter.  Add ORDER BY only for methods whose algorithm
            // requires sorted input (e.g. sorted-merge, streaming diff).
            .source           = { conn, "SELECT * FROM nyctaxi" },
            .verifier         = { conn, "SELECT * FROM nyctaxi"   },
            .d = 100,
            .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
            .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi"   },
        },

        {
            .name             = "nyctaxi_vs_nyctaxi_clustered_duprows_size0",
            // No ORDER BY here — HashTable uses unordered_set so row order
            // does not matter.  Add ORDER BY only for methods whose algorithm
            // requires sorted input (e.g. sorted-merge, streaming diff).
            .source           = { conn, "SELECT * FROM nyctaxi" },
            .verifier         = { conn, "SELECT * FROM nyctaxi_clustered_duprows_size0"   },
            .d = 1300,
            .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
            .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_clustered_duprows_size0"   },
        },

        {
            .name             = "nyctaxi_vs_nyctaxi_clustered_duprows_size1",
            // No ORDER BY here — HashTable uses unordered_set so row order
            // does not matter.  Add ORDER BY only for methods whose algorithm
            // requires sorted input (e.g. sorted-merge, streaming diff).
            .source           = { conn, "SELECT * FROM nyctaxi" },
            .verifier         = { conn, "SELECT * FROM nyctaxi_clustered_duprows_size1"   },
            .d = 13000,
            .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
            .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_clustered_duprows_size1"   },
        },

        {
            .name             = "nyctaxi_vs_nyctaxi_clustered_duprows_size2",
            // No ORDER BY here — HashTable uses unordered_set so row order
            // does not matter.  Add ORDER BY only for methods whose algorithm
            // requires sorted input (e.g. sorted-merge, streaming diff).
            .source           = { conn, "SELECT * FROM nyctaxi" },
            .verifier         = { conn, "SELECT * FROM nyctaxi_clustered_duprows_size2"   },
            .d = 130000,
            .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
            .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_clustered_duprows_size2"   },
        },
        
        {
            .name             = "nyctaxi_vs_nyctaxi_clustered_duprows_size3",
            // No ORDER BY here — HashTable uses unordered_set so row order
            // does not matter.  Add ORDER BY only for methods whose algorithm
            // requires sorted input (e.g. sorted-merge, streaming diff).
            .source           = { conn, "SELECT * FROM nyctaxi" },
            .verifier         = { conn, "SELECT * FROM nyctaxi_clustered_duprows_size3"   },
            .d = 640000,
            .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
            .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_clustered_duprows_size3"   },
        },

        {
            .name             = "nyctaxi_vs_nyctaxi_clustered_duprows_size4",
            // No ORDER BY here — HashTable uses unordered_set so row order
            // does not matter.  Add ORDER BY only for methods whose algorithm
            // requires sorted input (e.g. sorted-merge, streaming diff).
            .source           = { conn, "SELECT * FROM nyctaxi" },
            .verifier         = { conn, "SELECT * FROM nyctaxi_clustered_duprows_size4"   },
            .d = 1300000,
            .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
            .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_clustered_duprows_size4"   },
        },

        {
            .name             = "nyctaxi_vs_nyctaxi_clustered_duprows_size5",
            // No ORDER BY here — HashTable uses unordered_set so row order
            // does not matter.  Add ORDER BY only for methods whose algorithm
            // requires sorted input (e.g. sorted-merge, streaming diff).
            .source           = { conn, "SELECT * FROM nyctaxi" },
            .verifier         = { conn, "SELECT * FROM nyctaxi_clustered_duprows_size5"   },
            .d = 3900000,
            .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
            .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_clustered_duprows_size5"   },
        },

        {
            .name             = "nyctaxi_vs_nyctaxi_rand_duprows_size0",
            // No ORDER BY here — HashTable uses unordered_set so row order
            // does not matter.  Add ORDER BY only for methods whose algorithm
            // requires sorted input (e.g. sorted-merge, streaming diff).
            .source           = { conn, "SELECT * FROM nyctaxi" },
            .verifier         = { conn, "SELECT * FROM nyctaxi_rand_duprows_size0"   },
            .d = 1300 ,
            .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
            .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_rand_duprows_size0"   },
        },

        {
            .name             = "nyctaxi_vs_nyctaxi_rand_duprows_size1",
            // No ORDER BY here — HashTable uses unordered_set so row order
            // does not matter.  Add ORDER BY only for methods whose algorithm
            // requires sorted input (e.g. sorted-merge, streaming diff).
            .source           = { conn, "SELECT * FROM nyctaxi" },
            .verifier         = { conn, "SELECT * FROM nyctaxi_rand_duprows_size1"   },
            .d = 13000 ,
            .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
            .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_rand_duprows_size1"   },
        },

        {
            .name             = "nyctaxi_vs_nyctaxi_rand_duprows_size2",
            // No ORDER BY here — HashTable uses unordered_set so row order
            // does not matter.  Add ORDER BY only for methods whose algorithm
            // requires sorted input (e.g. sorted-merge, streaming diff).
            .source           = { conn, "SELECT * FROM nyctaxi" },
            .verifier         = { conn, "SELECT * FROM nyctaxi_rand_duprows_size2"   },
            .d = 130000 ,
            .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
            .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_rand_duprows_size2"   },
        },

        {
            .name             = "nyctaxi_vs_nyctaxi_rand_duprows_size3",
            // No ORDER BY here — HashTable uses unordered_set so row order
            // does not matter.  Add ORDER BY only for methods whose algorithm
            // requires sorted input (e.g. sorted-merge, streaming diff).
            .source           = { conn, "SELECT * FROM nyctaxi" },
            .verifier         = { conn, "SELECT * FROM nyctaxi_rand_duprows_size3"   },
            .d = 640000 ,
            .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
            .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_rand_duprows_size3"   },
        },

        {
            .name             = "nyctaxi_vs_nyctaxi_rand_duprows_size4",
            // No ORDER BY here — HashTable uses unordered_set so row order
            // does not matter.  Add ORDER BY only for methods whose algorithm
            // requires sorted input (e.g. sorted-merge, streaming diff).
            .source           = { conn, "SELECT * FROM nyctaxi" },
            .verifier         = { conn, "SELECT * FROM nyctaxi_rand_duprows_size4"   },
            .d = 1300000 ,
            .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
            .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_rand_duprows_size4"   },
        },

        {
            .name             = "nyctaxi_vs_nyctaxi_rand_duprows_size5",
            // No ORDER BY here — HashTable uses unordered_set so row order
            // does not matter.  Add ORDER BY only for methods whose algorithm
            // requires sorted input (e.g. sorted-merge, streaming diff).
            .source           = { conn, "SELECT * FROM nyctaxi" },
            .verifier         = { conn, "SELECT * FROM nyctaxi_rand_duprows_size5"   },
            .d = 3900000 ,
            .groundTruthSource   = { conn, "SELECT * FROM nyctaxi" },
            .groundTruthVerifier = { conn, "SELECT * FROM nyctaxi_rand_duprows_size5"   },
        },

        
    };

    // ── Run each dataset ──────────────────────────────────────────────────
    Harness harness;

    // ── PBS runs ─────────────────────────────────────────────────────────
    // logn=8 → 255 sketch positions per group; t=10 → 10 diffs per group.
    // Tune groupNum and t so expected diffs per group < t.
    // for (const auto& ds : datasets) {
    //     if (ds.d > 500000) continue;

    //     std::cout << "Running dataset [PBS]: " << ds.name << " ...\n";

    //     uint32_t t        = (uint32_t)std::sqrt(ds.d);
    //     uint32_t groupNum = std::max(1u, (uint32_t)std::ceil(1.5 * ds.d / t));
    //     PBSSource   pbsSrc(16, t, groupNum, 2, 42);
    //     PBSVerifier pbsVer(16, t, groupNum, 2, 42);

    //     BenchmarkResult r = harness.run(pbsSrc, pbsVer, ds);

    //     Logger pbsLogger(ds.name + "_pbs", "pbs");
    //     pbsLogger.log("Dataset: " + ds.name + " [PBS logn=16 t=" + std::to_string(t) + " groups="+ std::to_string(groupNum) + " split=2]");
    //     pbsLogger.logResult(r);

    //     std::cout << "  Done. TP=" << r.truePositives
    //               << " FP=" << r.falsePositives
    //               << " FN=" << r.falseNegatives
    //               << "  Differing rows: " << r.differingKeys.size()
    //               << "\n";
    // }

    // // ── Hashtable runs ─────────────────────────────────────────────────────────
    for (const auto& ds : datasets) {
        std::cout << "Running dataset: [hash_table]" << ds.name << " ...\n";

        // Agents are stateful — construct a fresh pair for every run.
        HashTableSource   src;
        HashTableVerifier ver;

        BenchmarkResult r = harness.run(src, ver, ds);

        // Write results to logs/<datasetName>_YYYYMMDD_HHMMSS.log
        Logger logger(ds.name + "_HT", "hash_table");
        logger.log("Dataset: " + ds.name);
        logger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    // ── IBLT runs ─────────────────────────────────────────────────────────
    // IBLT excels when the symmetric difference d is small relative to n.
    // For reliable peeling you need numCells >= ~1.5 * d.  If d is large
    // (as with customer_vs_orders where every row differs), peeling will fail
    // and "__IBLT_PEELING_FAILED__" will appear as the last reported key.
    // Tune the numCells constructor argument to match your expected d.
    
    for (const auto& ds : datasets) {
        std::cout << "Running dataset [IBLT]: " << ds.name << " ...\n";

        IBLTSource   ibltSrc(ds.d * 1.5, 3);   // 200 cells, 3 hash functions (default)
        IBLTVerifier ibltVer(ds.d * 1.5, 3);  // the two values must be the same

        BenchmarkResult r = harness.run(ibltSrc, ibltVer, ds);

        Logger ibltLogger(ds.name + "_iblt", "iblt");
        ibltLogger.log("Dataset: " + ds.name + " [IBLT]");
        ibltLogger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    // // ── CPI runs ──────────────────────────────────────────────────────────────
    // // maxDiff must be ≥ |src △ ver|.  For nation_vs_nation: 0 differences,
    // // but we set 10 as a safe lower bound.  For nation_vs_region: all rows
    // // differ so maxDiff should be ≥ |nation| + |region| ≈ 25+5 = 30.
    for (const auto& ds : datasets) {
        if (ds.d > 10000) continue;
        std::cout << "Running dataset [CPI]: " << ds.name << " ...\n";

        CPISource   cpiSrc(ds.d);
        CPIVerifier cpiVer;

        BenchmarkResult r = harness.run(cpiSrc, cpiVer, ds);

        Logger cpiLogger(ds.name + "_cpi", "cpi");
        cpiLogger.log("Dataset: " + ds.name + " [CPI maxDiff=50]");
        cpiLogger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    // // ── RBSR runs ─────────────────────────────────────────────────────────────
    // // splitFactor=16 and leafThreshold=16 match the negentropy defaults.
    // // These parameters trade rounds vs. message size; defaults work well for
    // // both small and large datasets.
    
    for (const auto& ds : datasets) {
        std::cout << "Running dataset [RBSR]: " << ds.name << " ...\n";

        RBSRSource   rbsrSrc(16, 16);
        RBSRVerifier rbsrVer(16, 16);

        BenchmarkResult r = harness.run(rbsrSrc, rbsrVer, ds);

        Logger rbsrLogger(ds.name + "_rbsr", "rbsr");
        rbsrLogger.log("Dataset: " + ds.name + " [RBSR splitFactor=16 leafThreshold=16]");
        rbsrLogger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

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
    // Multi-round: source sends chunkSize symbols per round until the verifier
    // decodes or maxSymbols is reached.  chunkSize = ceil(d/2), maxSymbols = 10*d.
    
    for (const auto& ds : datasets) {
        std::cout << "Running dataset [RIBLT]: " << ds.name << " ...\n";

        size_t ribltChunk = std::max(size_t(50), static_cast<size_t>(ds.d / 4));
        size_t ribltMax   = static_cast<size_t>(ds.d * 10);
        RIBLTSource   ribltSrc(ribltChunk, ribltMax);
        RIBLTVerifier ribltVer(ribltChunk, ribltMax);

        BenchmarkResult r = harness.run(ribltSrc, ribltVer, ds);

        Logger ribltLogger(ds.name + "_riblt", "riblt");
        ribltLogger.log("Dataset: " + ds.name + " [RIBLT chunkSize=" + std::to_string(ribltChunk) +
                        " maxSymbols=" + std::to_string(ribltMax) + "]");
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

    // ── Cuckoo Filter runs ────────────────────────────────────────────────────
    // bitsPerFP=16 → FPR ≈ 2*4/65536 ≈ 0.006 % during the intermediate round.
    // The final result is exact (FP correction performed by the source).
    // for (const auto& ds : datasets) {
    //     std::cout << "Running dataset [CuckooFilter]: " << ds.name << " ...\n";

    //     CuckooFilterSource   cfSrc(16, 4);
    //     CuckooFilterVerifier cfVer(16, 4);

    //     BenchmarkResult r = harness.run(cfSrc, cfVer, ds);

    //     Logger cfLogger(ds.name + "_cuckoo", "cuckoo");
    //     cfLogger.log("Dataset: " + ds.name + " [CuckooFilter bitsPerFP=16 bucketSize=4]");
    //     cfLogger.logResult(r);

    //     std::cout << "  Done. TP=" << r.truePositives
    //               << " FP=" << r.falsePositives
    //               << " FN=" << r.falseNegatives
    //               << "  Differing rows: " << r.differingKeys.size()
    //               << "\n";
    // }

    // ── Merkle Bucket Tree runs ───────────────────────────────────────────────
    // b buckets (leaves); keys are assigned via hashKey(key) % b.
    // Tune b to trade granularity vs. message size: larger b localizes diffs
    // to smaller buckets but grows the serialized node array.
    
    for (const auto& ds : datasets) {
        std::cout << "Running dataset [MerkleBucketTree b=1024]: " << ds.name << " ...\n";

        uint32_t size = 32768;

        MerkleBucketTreeSource   mbtSrc(size);
        MerkleBucketTreeVerifier mbtVer(size);

        BenchmarkResult r = harness.run(mbtSrc, mbtVer, ds);

        Logger mbtLogger(ds.name + "_mbt", "mbt");
        mbtLogger.log("Dataset: " + ds.name + " [MerkleBucketTree b="+ std::to_string(size) + "]");
        mbtLogger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    // ── Pinsketch runs ────────────────────────────────────────────────

    for (const auto& ds : datasets) {
        if (ds.d > 10000) continue;

        std::cout << "Running dataset [pinsketch]: " << ds.name << " ...\n";

        PinsketchSource src((uint32_t)64, (size_t)ds.d);
        PinsketchVerifier ver((uint32_t)64, (size_t)ds.d);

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

    // ── Aggregate runs ────────────────────────────────────────────────────────
    // Detection-only: compares row count and per-column min/max/sum/nulls.
    // Reports "__AGGREGATE_MISMATCH__" as the sole key when any aggregate differs.
    // TP/FP/FN metrics are not meaningful for this method; treat as a pass/fail check.
    for (const auto& ds : datasets) {
        std::cout << "Running dataset [Aggregate]: " << ds.name << " ...\n";

        AggregateSource   aggSrc;
        AggregateVerifier aggVer;

        BenchmarkResult r = harness.run(aggSrc, aggVer, ds);

        Logger aggLogger(ds.name + "_agg", "aggregate");
        aggLogger.log("Dataset: " + ds.name + " [Aggregate]");
        aggLogger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    // ── Checksum runs ─────────────────────────────────────────────────────────
    // Detection-only: XORs XXH64(rowKey) for every row into a 64-bit fingerprint.
    // Reports "__CHECKSUM_MISMATCH__" when fingerprints differ, empty when equal.
    // No row-level identification — O(n) time, O(1) memory, 8 bytes on the wire.
    for (const auto& ds : datasets) {
        std::cout << "Running dataset [Checksum]: " << ds.name << " ...\n";

        ChecksumSource   csSrc;
        ChecksumVerifier csVer;

        BenchmarkResult r = harness.run(csSrc, csVer, ds);

        Logger csLogger(ds.name + "_checksum", "checksum");
        csLogger.log("Dataset: " + ds.name + " [Checksum XOR-XXH64]");
        csLogger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    // ── Row Level Hashing runs ────────────────────────────────────────────────
    // Two-round protocol: source sends all row hashes; verifier identifies
    // verifier-only diffs locally and requests source-only keys by hash;
    // source resolves hashes to row keys and sends them back.
    // Exact (no FP/FN from hashing), O(n) time and memory, 8 bytes per row on
    // the wire in round 1.
    for (const auto& ds : datasets) {
        std::cout << "Running dataset [RLH]: " << ds.name << " ...\n";

        RLHSource   rlhSrc;
        RLHVerifier rlhVer;

        BenchmarkResult r = harness.run(rlhSrc, rlhVer, ds);

        Logger rlhLogger(ds.name + "_rlh", "row_level_hashing");
        rlhLogger.log("Dataset: " + ds.name + " [RLH]");
        rlhLogger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    // ── CertainSync OLS runs ──────────────────────────────────────────────────
    // Multi-round rateless IBF using Orthogonal Latin Square mapping.
    // order=65537 (F4 prime) → 65537 cells/round at ~1.57 MB/round.
    // Tune order and maxIter to match expected d: need ceil(1.5·d / order) rounds.

    for (const auto& ds : datasets) {
        std::cout << "Running dataset [CertainSync-OLS]: " << ds.name << " ...\n";

        uint64_t csOrder   = 262147;
        uint64_t csMaxIter = std::max(uint64_t(10),
                                 static_cast<uint64_t>(std::ceil(2.0 * ds.d / csOrder)));
        CertainSyncOLSSource   csSrc(csOrder, csMaxIter);
        CertainSyncOLSVerifier csVer(csOrder, csMaxIter);

        BenchmarkResult r = harness.run(csSrc, csVer, ds);

        Logger csLogger(ds.name + "_cs_ols", "certainsync_ols");
        csLogger.log("Dataset: " + ds.name + " [CertainSync-OLS order=65537]");
        csLogger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    std::cout << "\nAll runs complete. Results written to logs/\n";
    return 0;
}
