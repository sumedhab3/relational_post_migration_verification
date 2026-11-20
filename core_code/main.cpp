// core_code/main.cpp
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unordered_set>
#include <json.hpp>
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
#include "../methods/old_RIBLT/old_riblt_agents.hpp"
#include "../methods/XOR/xor_agents.hpp"
#include "../methods/BFUSE/bfuse_agents.hpp"
#include "../methods/cuckoo/cuckoo_agents.hpp"
#include "../methods/mbt_rlh/mbt_rlh_agents.hpp"
#include "../methods/mbt/mbt_agents.hpp"
#include "../methods/aggregates/aggregate_agents.hpp"
#include "../methods/checksum/checksum_agents.hpp"
#include "../methods/row_level_hashing/rlh_agents.hpp"
#include "../methods/certainsync/certainsync_agents.hpp"
#include "../methods/PSR/psr_agents.hpp"

static const std::unordered_set<std::string> kValidMethods = {
    "iblt", "rbsr", "bloom", "riblt", "xor", "bfuse",
    "pinsketch", "aggregate", "checksum", "rlh",
    "certainsync", "merkle", "mbt_rlh", "mbt",
    "pbs", "hashtable", "cpi", "cuckoo", "old_riblt", "psr"
};

int main(int argc, char* argv[]) {
    // ── Parse CLI args ────────────────────────────────────────────────────
    // --config / -c  path to the JSON config file
    // --method / -m  run only the named method (omit to run all active methods)
    //
    // Priority for config path: --config arg > PMDIV_CONFIG env var > config.json
    std::string configPath = "config.json";
    std::string method;   // empty = run all active methods
    std::string dataset;  // empty = run all datasets
    bool skipCorrectness = false;
    bool badKappa = false;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if ((arg == "--config" || arg == "-c") && i + 1 < argc) {
            configPath = argv[++i];
        } else if ((arg == "--method" || arg == "-m") && i + 1 < argc) {
            method = argv[++i];
            if (!kValidMethods.count(method)) {
                std::cerr << "Unknown method: " << method << "\n"
                          << "Valid methods: iblt rbsr bloom riblt xor bfuse pinsketch aggregate"
                             " checksum rlh certainsync merkle mbt_rlh mbt pbs hashtable cpi cuckoo old_riblt psr\n";
                return 1;
            }
        } else if ((arg == "--dataset" || arg == "-d") && i + 1 < argc) {
            dataset = argv[++i];
        } else if (arg == "--skip-correctness" || arg == "-s") {
            skipCorrectness = true;
        } else if (arg == "--bad-kappa" || arg == "-b") {
            badKappa = true;
        } else {
            std::cerr << "Usage: " << argv[0]
                      << " [--config <path>] [--method <name>] [--dataset <name>] [--skip-correctness] [--bad-kappa]\n"
                      << "Methods: iblt rbsr bloom riblt xor bfuse pinsketch aggregate"
                         " checksum rlh certainsync merkle mbt_rlh pbs hashtable cpi cuckoo old_riblt psr\n";
            return 1;
        }
    }
    if (configPath == "config.json") {
        if (const char* env = std::getenv("PMDIV_CONFIG")) configPath = env;
    }

    // ── Load config file ──────────────────────────────────────────────────
    std::ifstream configFile(configPath);
    if (!configFile.is_open()) {
        std::cerr << "Error: could not open config file: " << configPath << "\n";
        return 1;
    }

    nlohmann::json cfg;
    try {
        configFile >> cfg;
    } catch (const nlohmann::json::parse_error& e) {
        std::cerr << "Error: failed to parse " << configPath << ": " << e.what() << "\n";
        return 1;
    }

    // ── Connections ────────────────────────────────────────────────────────
    // Exactly two named connections: "source_connection" and "target_connection".
    // Every dataset's source/ground_truth_source role reads through the former,
    // and its verifier/ground_truth_verifier role through the latter — this is
    // what lets a dataset compare a Postgres table against a MySQL table
    // (post-migration verification across engines).
    struct ConnInfo { std::string connStr; SourceKind kind; };

    // Builds a ConnInfo from a "source_connection"/"target_connection" object.
    //   type: "postgres" | "mysql" → host/dbname/user/password/port required
    //   type: "csv"                → "path" required, query is ignored.
    //                                A relative path is resolved against the
    //                                config file's directory, not the CWD.
    const std::filesystem::path configDir = std::filesystem::path(configPath).parent_path();
    auto buildConn = [&configDir](const nlohmann::json& c, const std::string& label) -> ConnInfo {
        std::string type = c.value("type", std::string("postgres"));
        if (type == "postgres" || type == "mysql") {
            const std::string cstr =
                "host="      + c.at("host").get<std::string>() +
                " dbname="   + c.at("dbname").get<std::string>() +
                " user="     + c.at("user").get<std::string>() +
                " password=" + c.at("password").get<std::string>() +
                " port="     + c.at("port").get<std::string>();
            return { cstr, type == "postgres" ? SourceKind::Postgres : SourceKind::MySQL };
        }
        if (type == "csv") {
            std::filesystem::path p = c.at("path").get<std::string>();
            if (p.is_relative()) p = configDir / p;
            return { p.string(), SourceKind::Csv };
        }

        throw std::runtime_error(label + ": unsupported type '" + type +
            "' (use \"postgres\", \"mysql\", or \"csv\")");
    };

    ConnInfo sourceConn, targetConn;
    try {
        sourceConn = buildConn(cfg.at("source_connection"), "source_connection");
        targetConn = buildConn(cfg.at("target_connection"), "target_connection");
    } catch (const std::exception& e) {
        std::cerr << "Error building connections: " << e.what() << "\n";
        return 1;
    }

    // Resolves one role of a dataset entry to a DbConfig against a fixed
    // connection. For CSV connections queryKey is ignored (CsvRowStream
    // doesn't consume a query — see datasource.hpp).
    auto resolveRole = [](const nlohmann::json& ds, const ConnInfo& conn,
                          const std::string& queryKey, bool bad,
                          const std::vector<std::string>& pkCols) -> DbConfig {
        if (conn.kind == SourceKind::Csv)
            return DbConfig{ conn.connStr, "", bad, SourceKind::Csv, pkCols };
        return DbConfig{ conn.connStr, ds.at(queryKey).get<std::string>(), bad, conn.kind, pkCols };
    };

    // ── Build dataset list ────────────────────────────────────────────────
    // To add a new dataset: add an entry to config.json.  See DEVELOPING.md.
    // "pk" is optional per dataset — an array of primary-key column names.
    // When present, methods that support it (currently mbt, mbt_rlh) query
    // rows ordered by these columns and bucket them by position (fixed-size
    // chunks of the ordered stream) instead of by hashing full row content;
    // omit it to keep the default hash-based behavior.
    std::vector<DatasetConfig> datasets;
    try {
        for (const auto& ds : cfg.at("datasets")) {
            auto pkCols = ds.value("pk", std::vector<std::string>{});
            datasets.push_back({
                .name             = ds.at("name").get<std::string>(),
                .source           = resolveRole(ds, sourceConn, "source_query",   false,    pkCols),
                .verifier         = resolveRole(ds, targetConn, "verifier_query", badKappa, pkCols),
                .d                = ds.at("d").get<int>(),
                .groundTruthSource   = resolveRole(ds, sourceConn, "ground_truth_source_query",   false, pkCols),
                .groundTruthVerifier = resolveRole(ds, targetConn, "ground_truth_verifier_query", false, pkCols),
            });
        }
    } catch (const std::exception& e) {
        std::cerr << "Error building dataset list: " << e.what() << "\n";
        return 1;
    }

    // ── Filter datasets ───────────────────────────────────────────────────
    if (!dataset.empty()) {
        auto it = std::find_if(datasets.begin(), datasets.end(),
                               [&](const DatasetConfig& ds) { return ds.name == dataset; });
        if (it == datasets.end()) {
            std::cerr << "Unknown dataset: " << dataset << "\n"
                      << "Available datasets:";
            for (const auto& ds : datasets) std::cerr << " " << ds.name;
            std::cerr << "\n";
            return 1;
        }
        datasets = { *it };
    }

    // ── Run each dataset ──────────────────────────────────────────────────
    Harness harness;
    harness.skipCorrectness = skipCorrectness;

    // Returns true when the named method should run.
    auto run = [&](const std::string& name) { return method.empty() || method == name; };

    // ── PBS runs ─────────────────────────────────────────────────────────
    // logn=8 → 255 sketch positions per group; t=10 → 10 diffs per group.
    // Tune groupNum and t so expected diffs per group < t.

    if (run("pbs")) for (const auto& ds : datasets) {
        // if (ds.d > 500000) continue;

        std::cout << "Running dataset [PBS]: " << ds.name << " ...\n";

        uint32_t t        = (uint32_t)std::sqrt(ds.d);
        uint32_t logn     = std::max(10u, (uint32_t)std::ceil(log2(t)) + 3);
        uint32_t groupNum = std::max(1u,  (uint32_t)std::ceil(1.5 * ds.d / t));
        PBSSource   pbsSrc(logn, t, groupNum, t, 42);
        PBSVerifier pbsVer(logn, t, groupNum, t, 42);

        BenchmarkResult r = harness.run(pbsSrc, pbsVer, ds);

        Logger pbsLogger(ds.name + "_pbs", "pbs");
        pbsLogger.log("Dataset: " + ds.name + " [PBS logn=16 t=" + std::to_string(t) +
                      " groups=" + std::to_string(groupNum) + " split=2]");
        pbsLogger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    // ── Hashtable runs ────────────────────────────────────────────────────

    if (run("hashtable")) for (const auto& ds : datasets) {
        std::cout << "Running dataset [HashTable]: " << ds.name << " ...\n";

        HashTableSource   src;
        HashTableVerifier ver;

        BenchmarkResult r = harness.run(src, ver, ds);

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

    if (run("iblt")) for (const auto& ds : datasets) {
        std::cout << "Running dataset [IBLT]: " << ds.name << " ...\n";

        IBLTSource   ibltSrc(ds.d * 2, 3);
        IBLTVerifier ibltVer(ds.d * 2, 3);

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

    // ── CPI runs ──────────────────────────────────────────────────────────────
    // maxDiff must be ≥ |src △ ver|.  For nation_vs_nation: 0 differences,
    // but we set 10 as a safe lower bound.  For nation_vs_region: all rows
    // differ so maxDiff should be ≥ |nation| + |region| ≈ 25+5 = 30.

    if (run("cpi")) for (const auto& ds : datasets) {
        // if (ds.d > 10000) continue;

        std::cout << "Running dataset [CPI]: " << ds.name << " ...\n";

        CPISource   cpiSrc(ds.d);
        CPIVerifier cpiVer;

        BenchmarkResult r = harness.run(cpiSrc, cpiVer, ds);

        Logger cpiLogger(ds.name + "_cpi", "cpi");
        cpiLogger.log("Dataset: " + ds.name + " [CPI maxDiff=" + std::to_string(ds.d) + "]");
        cpiLogger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    // ── RBSR runs ─────────────────────────────────────────────────────────────
    // splitFactor=16 and leafThreshold=16 match the negentropy defaults.
    // These parameters trade rounds vs. message size; defaults work well for
    // both small and large datasets.

    if (run("rbsr")) for (const auto& ds : datasets) {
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

    // ── Bloom filter runs ─────────────────────────────────────────────────────
    // Two-round protocol: source sends BF, verifier finds verifier-only diffs
    // and replies with its own BF; source sends source-only keys in round 2.
    // numHashes is derived from bitsPerEntry as k = round(bitsPerEntry * ln 2),
    // the value that minimizes the false-positive rate for a Bloom filter.
    // False positives suppress true diffs, so expect some FN at high d.

    if (run("bloom")) for (const auto& ds : datasets) {
        std::cout << "Running dataset [Bloom]: " << ds.name << " ...\n";

        uint32_t bitsPerEntry = 12;
        uint32_t numHashes = static_cast<uint32_t>(std::round(bitsPerEntry * std::log(2)));

        BloomSource   bloomSrc(bitsPerEntry, numHashes);
        BloomVerifier bloomVer(bitsPerEntry, numHashes);

        BenchmarkResult r = harness.run(bloomSrc, bloomVer, ds);

        Logger bloomLogger(ds.name + "_bloom", "bloom");
        bloomLogger.log("Dataset: " + ds.name + " [Bloom bitsPerEntry=" + std::to_string(bitsPerEntry) +
                         " numHashes=" + std::to_string(numHashes) + "]");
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

    if (run("old_riblt")) for (const auto& ds : datasets) {
        std::cout << "Running dataset [RIBLT]: " << ds.name << " ...\n";

        size_t ribltChunk = std::max(size_t(50), static_cast<size_t>(ds.d / 4));
        size_t ribltMax   = static_cast<size_t>(15 * ds.d);
        OldRIBLTSource   ribltSrc(ribltChunk, ribltMax);
        OldRIBLTVerifier ribltVer(ribltMax);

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

    // ── RIBLT runs ────────────────────────────────────────────────────────────
    // Multi-round: source sends chunkSize symbols per round until the verifier
    // decodes or maxSymbols is reached.  chunkSize = ceil(d/2), maxSymbols = 10*d.

    if (run("riblt")) for (const auto& ds : datasets) {
        std::cout << "Running dataset [RIBLT]: " << ds.name << " ...\n";

        size_t ribltChunk = std::max(size_t(50), static_cast<size_t>(ds.d / 4));
        size_t ribltMax   = static_cast<size_t>(15 * ds.d);
        RIBLTSource   ribltSrc(ribltChunk, ribltMax);
        RIBLTVerifier ribltVer(ribltMax);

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

    if (run("xor")) for (const auto& ds : datasets) {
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

    // ── Binary Fuse filter runs ────────────────────────────────────────────────
    // Two-round protocol identical in structure to XOR but using binary_fuse8
    // (~0.4% FP rate, ~9-9.9 bits/key with lower static overhead than xor8
    // for larger key counts) instead of xor8.

    if (run("bfuse")) for (const auto& ds : datasets) {
        std::cout << "Running dataset [BFuseFilter]: " << ds.name << " ...\n";

        BFuseSource   bfuseSrc;
        BFuseVerifier bfuseVer;

        BenchmarkResult r = harness.run(bfuseSrc, bfuseVer, ds);

        Logger bfuseLogger(ds.name + "_bfuse", "bfuse");
        bfuseLogger.log("Dataset: " + ds.name + " [BFuseFilter binary_fuse8 ~0.4% FP]");
        bfuseLogger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    // ── Cuckoo Filter runs ────────────────────────────────────────────────────
    // bitsPerFP=16 → FPR ≈ 2*4/65536 ≈ 0.006 % during the intermediate round.
    // The final result is exact (FP correction performed by the source).

    if (run("cuckoo")) for (const auto& ds : datasets) {
        std::cout << "Running dataset [CuckooFilter]: " << ds.name << " ...\n";

        CuckooFilterSource   cfSrc(16, 4);
        CuckooFilterVerifier cfVer(16, 4);

        BenchmarkResult r = harness.run(cfSrc, cfVer, ds);

        Logger cfLogger(ds.name + "_cuckoo", "cuckoo");
        cfLogger.log("Dataset: " + ds.name + " [CuckooFilter bitsPerFP=16 bucketSize=4]");
        cfLogger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    // ── Pinsketch runs ────────────────────────────────────────────────────────

    if (run("pinsketch")) for (const auto& ds : datasets) {
        // if (ds.d > 10000) continue;

        std::cout << "Running dataset [pinsketch]: " << ds.name << " ...\n";

        PinsketchSource src((uint32_t)64, (size_t)ds.d);
        PinsketchVerifier ver((uint32_t)64, (size_t)ds.d);

        BenchmarkResult r = harness.run(src, ver, ds);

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

    if (run("aggregate")) for (const auto& ds : datasets) {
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

    if (run("checksum")) for (const auto& ds : datasets) {
        std::cout << "Running dataset [Checksum]: " << ds.name << " ...\n";

        ChecksumSource   csSrc;
        ChecksumVerifier csVer;

        BenchmarkResult r = harness.run(csSrc, csVer, ds);

        Logger csLogger(ds.name + "_checksum", "checksum");
        csLogger.log("Dataset: " + ds.name + " [Column Checksum XOR-XXH64]");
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

    if (run("rlh")) for (const auto& ds : datasets) {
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

    if (run("certainsync")) for (const auto& ds : datasets) {
        std::cout << "Running dataset [CertainSync-OLS]: " << ds.name << " ...\n";

        uint64_t csOrder   = 36116771;
        uint64_t csMaxIter = std::max(uint64_t(10),
                                 static_cast<uint64_t>(std::ceil(1.5 * ds.d / csOrder)));
        CertainSyncOLSSource   csSrc(csOrder, csMaxIter);
        CertainSyncOLSVerifier csVer(csOrder, csMaxIter);

        BenchmarkResult r = harness.run(csSrc, csVer, ds);

        Logger csLogger(ds.name + "_CSOLS", "certainsync_ols");
        csLogger.log("Dataset: " + ds.name + " [CertainSync-OLS order=" + std::to_string(csOrder) + "]");
        csLogger.logResult(r);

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

    if (run("merkle")) for (const auto& ds : datasets) {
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

    // ── Merkle Bucket Tree runs ───────────────────────────────────────────────
    // b buckets (leaves); keys are assigned via hashKey(key) % b.
    // Tune b to trade granularity vs. message size: larger b localizes diffs
    // to smaller buckets but grows the serialized node array.

    if (run("mbt_rlh")) for (const auto& ds : datasets) {
        std::cout << "Running dataset [MerkleBucketTree_RLH]: " << ds.name << " ...\n";

        uint32_t size = 32768 * 4;
        // uint32_t size = ds.d;
        // uint32_t size = static_cast<int>(std::ceil(std::sqrt(ds.d)));

        MerkleBucketTreeSource   mbtSrc(size);
        MerkleBucketTreeVerifier mbtVer(size);

        BenchmarkResult r = harness.run(mbtSrc, mbtVer, ds);

        Logger mbtLogger(ds.name + "_mbt_rlh", "mbt_rlh");
        mbtLogger.log("Dataset: " + ds.name + " [MerkleBucketTree_RLH b=" + std::to_string(size) + "]");
        mbtLogger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    // ── MBT (naive leaf reporting) runs ───────────────────────────────────────
    // Same descent protocol as mbt_rlh, but flagged buckets report every key
    // the source holds instead of merging against the local bucket — cheaper,
    // but expected to have worse accuracy (false positives from bucket
    // collisions that don't actually differ).

    if (run("mbt")) for (const auto& ds : datasets) {
        uint32_t size = 32768 * 4;
        // uint32_t size = ds.d;
        // uint32_t size = static_cast<int>(std::ceil(std::sqrt(ds.d)));

        std::cout << "Running dataset [MBT b=" << std::to_string(size) <<"]: " << ds.name << " ...\n";

        MBTSource   mbtSrc(size);
        MBTVerifier mbtVer(size);

        BenchmarkResult r = harness.run(mbtSrc, mbtVer, ds);

        Logger mbtLogger(ds.name + "_mbt", "mbt");
        mbtLogger.log("Dataset: " + ds.name + " [MBT b=" + std::to_string(size) + "]");
        mbtLogger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    // ── PSR (Practical Set Reconciliation) runs ───────────────────────────────
    // Partitions the element space into ceil(2·d / mbar) groups of ≤ mbar
    // expected differences each, then applies CPI independently to each partition.
    // Arithmetic cost is O(d·mbar) vs O(d²) for plain CPI; with mbar = ⌈√d⌉
    // total work is O(d^1.5).  Skip very large datasets where d > 100 000.

    if (run("psr")) for (const auto& ds : datasets) {
        // if (ds.d > 100000) continue;

        std::cout << "Running dataset [PSR]: " << ds.name << " ...\n";

        int mbar = std::max(5, static_cast<int>(std::ceil(std::sqrt(ds.d))));
        PSRSource   psrSrc(ds.d, mbar);
        PSRVerifier psrVer;

        BenchmarkResult r = harness.run(psrSrc, psrVer, ds);

        Logger psrLogger(ds.name + "_psr", "psr");
        psrLogger.log("Dataset: " + ds.name + " [PSR mbar=" + std::to_string(mbar) + "]");
        psrLogger.logResult(r);

        std::cout << "  Done. TP=" << r.truePositives
                  << " FP=" << r.falsePositives
                  << " FN=" << r.falseNegatives
                  << "  Differing rows: " << r.differingKeys.size()
                  << "\n";
    }

    std::cout << "\nAll runs complete. Results written to logs/\n";
    return 0;
}
