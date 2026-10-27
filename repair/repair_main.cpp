// repair/repair_main.cpp
//
// Driver for the detect-and-repair experiment (separate binary: repair_bench).
//
// For each dataset that names a repair_target_table, and each selected mode:
//   1. setup (untimed)  copy the injected target table to a scratch work table
//                       and build a non-unique index on the key column(s);
//   2. detection        run the method through the unchanged Harness with
//                       skipCorrectness = true.  Bytes, rounds and per-agent CPU
//                       time come from the harness and are logged with
//                       Logger::logResult exactly as bench does;
//   3. scoring (untimed) TP/FP/FN of the reported keys, same accounting as bench;
//   4. repair           apply the result to the work table.  CPU time is measured
//                       per side with MeasureScope, as the harness measures each
//                       agent call, so it covers client work only — the DELETE /
//                       INSERT execution inside Postgres is not included, just as
//                       detection excludes the server's query work.  Wall-clock
//                       time is recorded too: target side from opening the
//                       connection to COMMIT returning; for T1 also the source
//                       side (reading S and building the resend message);
//   5. residual (untimed) |S Δ T| via the harness's rowKey multiset comparison,
//                       cross-checked with EXCEPT ALL.
// Each run writes its log and appends one line to logs/repair_summary.csv.
//
// Modes:
//   rlh, riblt, mbt, bloom  T2b: method detection, then applyDiff.  No repair
//                           messages: S-only rows reached T during detection.
//   t1                      AGG detection; if it signals a mismatch, S resends
//                           every row (one S→T message) and T reloads the table.
//   t2a                     MBT detection, then every flagged bucket is replaced
//                           wholesale.  Its bytes are MBT's harness rounds: round 2
//                           of MBT already ships the source rows of those buckets.
//
// Per-dataset config fields (in addition to bench's):
//   "repair_target_table": injected table to copy (never modified)
//   "repair_key_columns":  column(s) for the index on the work table, e.g. ["tconst"]
// The source side uses source_query / ground_truth_source_query from the config;
// both target-side queries are replaced by SELECT * FROM <work table>.

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <unordered_set>
#include <json.hpp>
#include "harness.hpp"
#include "logger.hpp"
#include "measure.hpp"
#include "repair.hpp"
#include "../methods/row_level_hashing/rlh_agents.hpp"
#include "../methods/RIBLT/riblt_agents.hpp"
#include "../methods/mbt/mbt_agents.hpp"
#include "../methods/bloom/bloom_agents.hpp"
#include "../methods/aggregates/aggregate_agents.hpp"

// MBT bucket count used by bench (core_code/main.cpp: 32768 * 4).
static constexpr uint32_t kMbtBuckets = 32768 * 4;

enum class RepairKind { Diff, Reload, Buckets };

struct Mode {
    std::string name;      // -m value; also names the log directory
    std::string detector;  // method run through the harness
    RepairKind  kind;
    std::string label;
};

static const std::vector<Mode> kModes = {
    {"rlh",   "rlh",       RepairKind::Diff,    "RLH detection + diff repair"},
    {"riblt", "riblt",     RepairKind::Diff,    "RIBLT detection + diff repair"},
    {"mbt",   "mbt",       RepairKind::Diff,    "MBT detection + diff repair"},
    {"bloom", "bloom",     RepairKind::Diff,    "Bloom detection + diff repair"},
    {"t1",    "aggregate", RepairKind::Reload,  "T1: AGG detection + resend all of S"},
    {"t2a",   "mbt",       RepairKind::Buckets, "T2a: MBT detection + replace flagged buckets"},
};

struct Agents {
    std::unique_ptr<SourceAgent>   src;
    std::unique_ptr<VerifierAgent> ver;
};

// Constructor parameters copied from core_code/main.cpp so detection is the
// same configuration bench measures.
static Agents makeAgents(const std::string& detector, int d) {
    if (detector == "rlh")
        return {std::make_unique<RLHSource>(), std::make_unique<RLHVerifier>()};
    if (detector == "riblt") {
        size_t chunk = std::max(size_t(50), static_cast<size_t>(d / 4));
        size_t max   = static_cast<size_t>(15 * d);
        return {std::make_unique<RIBLTSource>(chunk, max), std::make_unique<RIBLTVerifier>(max)};
    }
    if (detector == "mbt")
        return {std::make_unique<MerkleBucketTreeSource>(kMbtBuckets),
                std::make_unique<MerkleBucketTreeVerifier>(kMbtBuckets)};
    if (detector == "bloom")
        return {std::make_unique<BloomSource>(12, 8), std::make_unique<BloomVerifier>(12, 8)};
    return {std::make_unique<AggregateSource>(), std::make_unique<AggregateVerifier>()};
}

static double msSince(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

// ── Summary CSV ───────────────────────────────────────────────────────────

static const std::string kSummaryCsv = "logs/repair_summary.csv";

// Opens the summary CSV for appending; writes the header if the file is new.
static std::ofstream openSummaryCsv() {
    std::filesystem::create_directories("logs");
    bool fresh = !std::filesystem::exists(kSummaryCsv) || std::filesystem::file_size(kSummaryCsv) == 0;
    std::ofstream f(kSummaryCsv, std::ios::app);
    if (!f) throw std::runtime_error("cannot open " + kSummaryCsv);
    if (fresh)
        f << "dataset,mode,detection_bytes,detection_rounds,detection_cpu_src_ms,detection_cpu_ver_ms,"
             "repair_bytes,repair_rounds,repair_cpu_src_ms,repair_cpu_ver_ms,"
             "repair_wall_src_ms,repair_wall_ver_ms,rows_deleted,rows_inserted,"
             "residual_rowkey,residual_except_all\n";
    return f;
}

static std::string csvField(const std::string& v) {
    if (v.find_first_of(",\"\n") == std::string::npos) return v;
    std::string q = "\"";
    for (char ch : v) q += (ch == '"') ? std::string("\"\"") : std::string(1, ch);
    return q + "\"";
}

// ── Per-dataset state shared by every mode (computed once, untimed) ──────

struct RepairDataset {
    DatasetConfig            ds;
    std::string              targetTable;   // injected table; never modified
    std::vector<std::string> keyCols;

    KeyCounts srcCounts;          // ground truth, source side
    KeyCounts tgtCounts;          // ground truth, injected target
    long      before = 0;         // |S Δ T| before repair
    bool      srcHasDuplicates = false;
};

static void runMode(const RepairDataset& rd, const Mode& mode, const std::string& work) {
    const std::string& conn = rd.ds.source.connStr;

    if (mode.kind == RepairKind::Diff && rd.srcHasDuplicates)
        throw std::runtime_error("source has duplicate rows; applyDiff decides the side of a "
                                 "reported row by its presence at T, which needs a duplicate-free S");

    // ── 1. Setup (untimed) ────────────────────────────────────────────────
    PgConn setup(conn);
    prepareWorkTable(setup, work, rd.targetTable, rd.keyCols);
    TableSchema schema = loadSchema(setup, work, rd.keyCols);

    DatasetConfig dsw = rd.ds;
    dsw.verifier            = {conn, "SELECT * FROM " + work};
    dsw.groundTruthVerifier = {conn, "SELECT * FROM " + work};

    // ── 2. Detection (CPU time measured inside the harness) ───────────────
    Agents a = makeAgents(mode.detector, dsw.d);
    Harness harness;
    harness.skipCorrectness = true;
    BenchmarkResult r = harness.run(*a.src, *a.ver, dsw);

    // ── 3. Scoring (untimed) ──────────────────────────────────────────────
    std::vector<std::string> reported = a.ver->result().reportedKeys;
    Correctness sc = scoreReported(rd.srcCounts, rd.tgtCounts, reported);
    r.truePositives  = sc.truePositives;
    r.falsePositives = sc.falsePositives;
    r.falseNegatives = sc.falseNegatives;
    r.differingKeys  = reported;

    KeyCounts repCounts;
    int sentinels = 0;
    for (const auto& k : reported) {
        if (isSentinel(k)) sentinels++;
        else               repCounts[k]++;
    }

    // ── 4. Repair (CPU time per side, measured like the harness's agents) ─
    // Wall-clock on the target side runs from opening the connection to
    // COMMIT returning; the CPU scopes are unchanged and also cover closing it.
    std::vector<RoundRecord> repairRounds;
    std::vector<std::string> notes;
    RepairStats st;
    AgentCost repairSrc, repairVer;
    double wallSrcMs = 0, wallVerMs = 0;
    bool applied = false;

    switch (mode.kind) {
    case RepairKind::Diff:
        if (!repCounts.empty()) {
            MeasureScope m;
            {
                auto w0 = std::chrono::steady_clock::now();
                PgConn tc(conn);
                st = applyDiff(tc, schema, repCounts);
                wallVerMs = msSince(w0);
            }
            repairVer.record(m.stop());
            applied = true;
        }
        break;

    case RepairKind::Reload:
        // T1 has only a divergence signal: any reported mismatch means resend.
        if (!reported.empty()) {
            Message msg;
            {
                MeasureScope m;   // source: read S and serialize it
                auto w0 = std::chrono::steady_clock::now();
                msg = buildResendMessage(dsw.source);
                wallSrcMs = msSince(w0);
                repairSrc.record(m.stop());
            }
            RoundRecord rr;
            rr.roundIndex    = 0;
            rr.srcToVerBytes = msg.size();
            repairRounds.push_back(rr);
            {
                MeasureScope m;   // target: truncate and reload from the message
                {
                    auto w0 = std::chrono::steady_clock::now();
                    PgConn tc(conn);
                    st = applyReload(tc, schema, msg);
                    wallVerMs = msSince(w0);
                }
                repairVer.record(m.stop());
            }
            applied = true;
        }
        break;

    case RepairKind::Buckets: {
        // A bucket is flagged iff its leaf XOR differs, and the merge then
        // reports at least one key in it, so the reported keys give the
        // flagged set exactly.
        std::unordered_set<uint32_t> flagged;
        for (const auto& [k, n] : repCounts)
            flagged.insert(static_cast<uint32_t>(MerkleBucketTree::hashKey(k) % kMbtBuckets));

        // The agents' bucket contents are private, so rebuild the rows MBT
        // holds after detection (untimed): T's rows in the flagged buckets,
        // and the S rows round 2 shipped for them.
        KeyCounts sRows, tRows;
        size_t sKeyBytes = 0;
        auto inFlagged = [&](const std::string& k) {
            return flagged.count(static_cast<uint32_t>(MerkleBucketTree::hashKey(k) % kMbtBuckets)) > 0;
        };
        RowStream(dsw.source.connStr, dsw.source.query).forEach([&](const Row& row) {
            std::string k = rowKey(row);
            if (inFlagged(k)) { sRows[k]++; sKeyBytes += 4 + k.size(); }
        });
        RowStream(dsw.verifier.connStr, dsw.verifier.query).forEach([&](const Row& row) {
            std::string k = rowKey(row);
            if (inFlagged(k)) tRows[k]++;
        });

        // Cross-check against MBT's own message sizes (mbt_source.cpp wire format).
        size_t expFeedback = flagged.empty() ? 0 : 4 + 4 * flagged.size();
        size_t expRound2   = flagged.empty() ? 0 : 4 + 8 * flagged.size() + sKeyBytes;
        size_t gotFeedback = r.rounds.size() > 0 ? r.rounds[0].verToSrcBytes : 0;
        size_t gotRound2   = r.rounds.size() > 1 ? r.rounds[1].srcToVerBytes : 0;
        long sRowCount = 0, tRowCount = 0;
        for (const auto& [k, n] : sRows) sRowCount += n;
        for (const auto& [k, n] : tRows) tRowCount += n;
        notes.push_back("Flagged buckets          : " + std::to_string(flagged.size()) +
                        " (round-0 ver→src " + std::to_string(gotFeedback) + " B, expected " +
                        std::to_string(expFeedback) + " B)");
        notes.push_back("S rows in flagged buckets: " + std::to_string(sRowCount) +
                        " (round-1 src→ver " + std::to_string(gotRound2) + " B, expected " +
                        std::to_string(expRound2) + " B)");
        notes.push_back("T rows in flagged buckets: " + std::to_string(tRowCount));

        if (!flagged.empty()) {
            MeasureScope m;
            {
                auto w0 = std::chrono::steady_clock::now();
                PgConn tc(conn);
                st = applyReplace(tc, schema, tRows, sRows);
                wallVerMs = msSince(w0);
            }
            repairVer.record(m.stop());
            applied = true;
        }
        break;
    }
    }

    // ── 5. Residual (untimed) ─────────────────────────────────────────────
    long residual  = symmetricDifference(rd.srcCounts, loadKeyCounts(dsw.groundTruthVerifier));
    long exceptAll = exceptAllCount(setup, rd.ds.groundTruthSource.query, work);

    // ── Log ───────────────────────────────────────────────────────────────
    Logger logger(rd.ds.name + "_repair_" + mode.name, "repair_" + mode.name);
    logger.log("Dataset: " + rd.ds.name + " [" + mode.label + "; target=" + rd.targetTable +
               "; work=" + work + "]");
    logger.logResult(r);

    size_t repairBytes = 0;
    for (const auto& rr : repairRounds) repairBytes += rr.srcToVerBytes + rr.verToSrcBytes;

    std::ostringstream out;
    out << std::fixed << std::setprecision(3);
    out << "\n=== REPAIR: " << mode.label << " ===\n";
    if (sentinels > 0)
        out << "  Failure sentinels in reported keys: " << sentinels << " (not applied)\n";
    out << "  Rounds              : " << repairRounds.size() << "\n"
        << "  Total bytes         : " << repairBytes << " B\n"
        << "  Per-round breakdown:\n";
    for (const auto& rr : repairRounds)
        out << "    Round " << rr.roundIndex << ": src→ver " << rr.srcToVerBytes
            << " B, ver→src " << rr.verToSrcBytes << " B\n";
    if (applied) {
        out << "  Source CPU time     : " << repairSrc.cpuNs / 1e6 << " ms\n"
            << "  Source wall-clock   : " << wallSrcMs << " ms\n"
            << "  Verifier CPU time   : " << repairVer.cpuNs / 1e6 << " ms\n"
            << "  Verifier wall-clock : " << wallVerMs << " ms\n"
            << "  Rows deleted        : " << st.rowsDeleted << "\n"
            << "  Rows inserted       : " << st.rowsInserted << "\n";
    } else {
        out << "  No repair applied (detection reported nothing to apply)\n";
    }
    for (const auto& n : notes) out << "  " << n << "\n";

    out << "\n=== RESIDUAL ===\n"
        << "  |S Δ T| before repair             : " << rd.before << "\n"
        << "  |S Δ T| after repair (rowKey)     : " << residual << "\n"
        << "  |S Δ T| after repair (EXCEPT ALL) : " << exceptAll << "\n";
    logger.log(out.str());

    std::ofstream csv = openSummaryCsv();
    csv << std::fixed << std::setprecision(3)
        << csvField(rd.ds.name) << ',' << csvField(mode.name) << ','
        << r.totalBytesTransferred() << ',' << r.rounds.size() << ','
        << r.source.cpuNs / 1e6 << ',' << r.verifier.cpuNs / 1e6 << ','
        << repairBytes << ',' << repairRounds.size() << ','
        << repairSrc.cpuNs / 1e6 << ',' << repairVer.cpuNs / 1e6 << ','
        << wallSrcMs << ',' << wallVerMs << ','
        << st.rowsDeleted << ',' << st.rowsInserted << ','
        << residual << ',' << exceptAll << '\n';

    std::cout << std::fixed << std::setprecision(1)
              << "  [" << mode.name << "] TP=" << r.truePositives << " FP=" << r.falsePositives
              << " FN=" << r.falseNegatives
              << "  detect CPU src+ver=" << r.source.cpuNs / 1e6 << "+" << r.verifier.cpuNs / 1e6
              << "ms (" << r.rounds.size() << " rounds, " << r.totalBytesTransferred() << " B)"
              << "  repair CPU src+ver=" << repairSrc.cpuNs / 1e6 << "+" << repairVer.cpuNs / 1e6
              << "ms (" << repairBytes << " B)  residual=" << residual
              << " (EXCEPT ALL " << exceptAll << ")\n";
}

static std::string lower(std::string s) {
    for (auto& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

int main(int argc, char* argv[]) {
    std::string configPath = "config.json";
    std::string dataset;
    std::string modeName;
    std::string work = "pmdiv_repair_work";
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if      ((arg == "--config"  || arg == "-c") && i + 1 < argc) configPath = argv[++i];
        else if ((arg == "--dataset" || arg == "-d") && i + 1 < argc) dataset    = argv[++i];
        else if ((arg == "--mode"    || arg == "-m") && i + 1 < argc) modeName   = argv[++i];
        else if ((arg == "--work-table" || arg == "-w") && i + 1 < argc) work    = argv[++i];
        else {
            std::cerr << "Usage: " << argv[0]
                      << " [--config <path>] [--dataset <name>] [--mode <name>] [--work-table <name>]\n"
                      << "Modes: rlh riblt mbt bloom t1 t2a (default: all)\n";
            return 1;
        }
    }
    if (configPath == "config.json")
        if (const char* env = std::getenv("PMDIV_CONFIG")) configPath = env;

    std::vector<Mode> modes;
    for (const auto& m : kModes)
        if (modeName.empty() || m.name == modeName) modes.push_back(m);
    if (modes.empty()) {
        std::cerr << "Unknown mode: " << modeName << " (valid: rlh riblt mbt bloom t1 t2a)\n";
        return 1;
    }

    // ── Config (same format and PG* overrides as bench) ───────────────────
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

    auto envOr = [](const char* var, const std::string& fallback) -> std::string {
        const char* v = std::getenv(var);
        return v ? v : fallback;
    };
    const auto& cc = cfg.at("connection");
    const std::string conn =
        "host="      + envOr("PGHOST",     cc.at("host").get<std::string>()) +
        " dbname="   + envOr("PGDATABASE", cc.at("dbname").get<std::string>()) +
        " user="     + envOr("PGUSER",     cc.at("user").get<std::string>()) +
        " password=" + envOr("PGPASSWORD", cc.at("password").get<std::string>()) +
        " port="     + envOr("PGPORT",     cc.at("port").get<std::string>());

    std::vector<RepairDataset> datasets;
    for (const auto& ds : cfg.at("datasets")) {
        if (!ds.contains("repair_target_table")) continue;
        RepairDataset rd;
        rd.ds = {
            .name                = ds.at("name").get<std::string>(),
            .source              = { conn, ds.at("source_query").get<std::string>() },
            .verifier            = { conn, "" },   // set per mode to the work table
            .d                   = ds.at("d").get<int>(),
            .groundTruthSource   = { conn, ds.at("ground_truth_source_query").get<std::string>() },
            .groundTruthVerifier = { conn, "" },
        };
        rd.targetTable = ds.at("repair_target_table").get<std::string>();
        rd.keyCols     = ds.at("repair_key_columns").get<std::vector<std::string>>();
        if (dataset.empty() || rd.ds.name == dataset) datasets.push_back(std::move(rd));
    }
    if (datasets.empty()) {
        std::cerr << "No dataset with \"repair_target_table\""
                  << (dataset.empty() ? "" : " named " + dataset) << " in " << configPath << "\n";
        return 1;
    }

    // The work table is dropped and recreated for every run, so it must not
    // name any table the experiment reads from.
    for (const auto& rd : datasets) {
        if (lower(work) == lower(rd.targetTable) ||
            lower(rd.ds.source.query).find(lower(work)) != std::string::npos ||
            lower(rd.ds.groundTruthSource.query).find(lower(work)) != std::string::npos) {
            std::cerr << "Refusing to use work table '" << work << "': it appears in dataset "
                      << rd.ds.name << "\n";
            return 1;
        }
    }

    int rc = 0;
    for (auto& rd : datasets) {
        std::cout << "Repair dataset: " << rd.ds.name << " (target " << rd.targetTable << ")\n";
        try {
            // Ground truth and preconditions, once per dataset (untimed).
            rd.srcCounts = loadKeyCounts(rd.ds.groundTruthSource);
            rd.tgtCounts = loadKeyCounts({conn, "SELECT * FROM " + rd.targetTable});
            rd.before    = symmetricDifference(rd.srcCounts, rd.tgtCounts);
            rd.srcHasDuplicates = std::any_of(rd.srcCounts.begin(), rd.srcCounts.end(),
                                              [](const auto& kv) { return kv.second > 1; });

            PgConn c(conn);
            TableSchema schema = loadSchema(c, rd.targetTable, rd.keyCols);
            checkInvertible(c, rd.ds.source.query, schema.sortedCols);
            checkInvertible(c, "SELECT * FROM " + rd.targetTable, schema.sortedCols);
        } catch (const std::exception& e) {
            std::cerr << "  Setup failed: " << e.what() << "\n";
            rc = 1;
            continue;
        }

        for (const auto& m : modes) {
            try {
                runMode(rd, m, work);
            } catch (const std::exception& e) {
                std::cerr << "  [" << m.name << "] FAILED: " << e.what() << "\n";
                rc = 1;
            }
        }
    }

    std::cout << "\nAll repair runs complete. Results written to logs/repair_*/\n";
    return rc;
}
