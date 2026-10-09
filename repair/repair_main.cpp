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
//                       cross-checked with EXCEPT ALL when source and target
//                       are the same database.
// Each run writes its log and appends one line to logs/repair_summary.csv.
//
// Modes:
//   rlh, riblt, mbt, bloom  T2b: method detection, then applyDiff.  No repair
//                           messages: S-only rows reached T during detection.
//   t1                      AGG detection; if it signals a mismatch, S resends
//                           every row (one S→T message) and T reloads the table.
//   t2a                     MBT detection, then every flagged bucket is replaced
//                           wholesale.  Its bytes are MBT's harness rounds: MBT's
//                           last round already ships the source rows of those buckets.
// "MBT" is bench's mbt_rlh (methods/mbt_rlh): flagged buckets are reconciled by
// a sorted merge, so only differing rows are reported.  Bench's mbt is a
// different variant that reports every row of a flagged bucket, rows both
// sides agree on included; applyDiff would delete those from T.
//
// Config: the same file bench reads.  "source_connection" and
// "target_connection" must both be Postgres: the work table is created and
// repaired through the target connection, and the source side is read through
// the source connection.  "pk" is passed to the methods exactly as bench does.
// Per-dataset fields used here (in addition to bench's):
//   "repair_target_table": injected table to copy (never modified)
//   "repair_key_columns":  column(s) for the index on the work table, e.g. ["tconst"];
//                          defaults to the dataset's "pk"
// The source side uses source_query / ground_truth_source_query from the config;
// both target-side queries are replaced by SELECT * FROM <work table>.

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <sstream>
#include <json.hpp>
#include "datasource.hpp"
#include "harness.hpp"
#include "logger.hpp"
#include "measure.hpp"
#include "repair.hpp"
#include "../methods/row_level_hashing/rlh_agents.hpp"
#include "../methods/RIBLT/riblt_agents.hpp"
#include "../methods/mbt_rlh/mbt_rlh_agents.hpp"
#include "../methods/bloom/bloom_agents.hpp"
#include "../methods/aggregates/aggregate_agents.hpp"

// MBT bucket count used by bench (core_code/main.cpp, mbt_rlh: 32768 * 4).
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
    {"mbt",   "mbt_rlh",   RepairKind::Diff,    "MBT (mbt_rlh) detection + diff repair"},
    {"bloom", "bloom",     RepairKind::Diff,    "Bloom detection + diff repair"},
    {"t1",    "aggregate", RepairKind::Reload,  "T1: AGG detection + resend all of S"},
    {"t2a",   "mbt_rlh",   RepairKind::Buckets, "T2a: MBT (mbt_rlh) detection + replace flagged buckets"},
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
    if (detector == "mbt_rlh")
        return {std::make_unique<MerkleBucketTreeSource>(kMbtBuckets),
                std::make_unique<MerkleBucketTreeVerifier>(kMbtBuckets)};
    if (detector == "bloom") {
        uint32_t bitsPerEntry = 12;
        uint32_t numHashes    = static_cast<uint32_t>(std::round(bitsPerEntry * std::log(2)));
        return {std::make_unique<BloomSource>(bitsPerEntry, numHashes),
                std::make_unique<BloomVerifier>(bitsPerEntry, numHashes)};
    }
    return {std::make_unique<AggregateSource>(), std::make_unique<AggregateVerifier>()};
}

// ── MBT tree rebuild for T2a (untimed) ─────────────────────────────────────

// Builds the tree mbt_rlh builds for one side, with its own MerkleBucketTree
// class (a copy of buildTree() in methods/mbt_rlh/mbt_rlh_source.cpp, which is
// file-local there): hash bucketing by default; with "pk" set, rows read in
// primary-key order and chunked by position into b ranges.
static void buildMbtTree(MerkleBucketTree& tree, const DbConfig& cfg) {
    if (cfg.pkCols.empty()) {
        auto stream = makeRowStream(cfg);
        stream->forEach([&](const Row& row) { tree.insert(rowKey(row)); });
        tree.build();
        return;
    }

    DbConfig ordered = cfg;
    if (cfg.kind != SourceKind::Csv) {
        ordered.query += " ORDER BY ";
        for (size_t i = 0; i < cfg.pkCols.size(); i++) {
            if (i) ordered.query += ", ";
            ordered.query += cfg.pkCols[i];
        }
    }

    std::vector<std::string> keys;
    auto stream = makeRowStream(ordered);
    stream->forEach([&](const Row& row) { keys.push_back(rowKey(row)); });

    const uint32_t b = tree.b();
    const size_t   n = keys.size();
    for (size_t i = 0; i < n; i++) {
        uint32_t bkt = static_cast<uint32_t>((static_cast<uint64_t>(i) * b) / n);
        if (bkt >= b) bkt = b - 1;
        tree.insertAt(std::move(keys[i]), bkt);
    }
    tree.build();
}

// The buckets MerkleBucketTreeVerifier flags: descend from the root through
// mismatching nodes only; a mismatching leaf is a flagged bucket.
static std::vector<uint32_t> flaggedBuckets(const MerkleBucketTree& s, const MerkleBucketTree& t) {
    const uint32_t cap = s.cap();
    const auto& sn = s.nodes();
    const auto& tn = t.nodes();
    std::vector<uint32_t> frontier = {0}, flagged;
    while (!frontier.empty()) {
        std::vector<uint32_t> next;
        for (uint32_t idx : frontier) {
            if (sn[idx] == tn[idx]) continue;
            if (idx >= cap - 1) {
                flagged.push_back(idx - (cap - 1));
            } else {
                next.push_back(2*idx + 1);
                next.push_back(2*idx + 2);
            }
        }
        frontier = std::move(next);
    }
    return flagged;
}

static std::string checkWord(bool ok) { return ok ? "OK" : "MISMATCH"; }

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
    std::string              srcConn;       // source_connection: S is read here
    std::string              tgtConn;       // target_connection: the work table lives here
    std::string              targetTable;   // injected table; never modified
    std::vector<std::string> keyCols;

    KeyCounts srcCounts;          // ground truth, source side
    KeyCounts tgtCounts;          // ground truth, injected target
    long      before = 0;         // |S Δ T| before repair
    bool      srcHasDuplicates = false;
};

static void runMode(const RepairDataset& rd, const Mode& mode, const std::string& work) {
    const std::string& conn = rd.tgtConn;   // every repair writes through the target connection

    if (mode.kind == RepairKind::Diff && rd.srcHasDuplicates)
        throw std::runtime_error("source has duplicate rows; applyDiff decides the side of a "
                                 "reported row by its presence at T, which needs a duplicate-free S");

    // ── 1. Setup (untimed) ────────────────────────────────────────────────
    PgConn setup(conn);
    prepareWorkTable(setup, work, rd.targetTable, rd.keyCols);
    TableSchema schema = loadSchema(setup, work, rd.keyCols);

    // Same DbConfig bench builds for the verifier role (same pkCols), with the
    // work table as the query.
    DatasetConfig dsw = rd.ds;
    const DbConfig workCfg{conn, "SELECT * FROM " + work, false, SourceKind::Postgres,
                           rd.ds.source.pkCols};
    dsw.verifier            = workCfg;
    dsw.groundTruthVerifier = workCfg;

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
        // The agents' trees are private, so rebuild both sides' trees here
        // (untimed) with mbt_rlh's MerkleBucketTree and bucketing, and take
        // the buckets its descent flags.  The detection agents are freed
        // first: each holds a tree with every row key of its side.
        a = Agents{};
        std::vector<uint32_t> flagged;
        KeyCounts sRows, tRows;
        KeyCounts merged;        // what the verifier's sorted merge reports
        size_t   sKeyBytes = 0;  // Σ (4 + |key|) over S rows in flagged buckets
        uint32_t depth     = 0;  // tree levels below the root
        {
            MerkleBucketTree sTree(kMbtBuckets), tTree(kMbtBuckets);
            buildMbtTree(sTree, dsw.source);
            buildMbtTree(tTree, dsw.verifier);
            while ((1u << depth) < sTree.cap()) depth++;
            flagged = flaggedBuckets(sTree, tTree);
            for (uint32_t j : flagged) {
                const auto& sb = sTree.buckets()[j];   // both sorted by build()
                const auto& tb = tTree.buckets()[j];
                for (const auto& k : sb) { sRows[k]++; sKeyBytes += 4 + k.size(); }
                for (const auto& k : tb) tRows[k]++;
                std::vector<std::string> d;
                std::set_symmetric_difference(sb.begin(), sb.end(), tb.begin(), tb.end(),
                                              std::back_inserter(d));
                for (const auto& k : d) merged[k]++;
            }
        }
        long sRowCount = 0, tRowCount = 0;
        for (const auto& [k, n] : sRows) sRowCount += n;
        for (const auto& [k, n] : tRows) tRowCount += n;

        // Cross-check the rebuild against the detection run (wire format in
        // mbt_rlh_source.cpp).  With F > 0 flagged buckets MBT takes depth + 2
        // rounds: one per tree level from the root to the leaves, the last of
        // which the verifier answers with the key request [1B type][4B F][4B idx]*F,
        // then one in which S ships those buckets' rows,
        // [1B type][4B F] + per bucket [4B idx][4B count] + per row [4B len][key].
        const size_t F  = flagged.size();
        const size_t nr = r.rounds.size();
        size_t expRounds  = F ? depth + 2 : 1;
        size_t expRequest = F ? 5 + 4 * F : 0;
        size_t expKeys    = F ? 5 + 8 * F + sKeyBytes : 0;
        size_t gotRequest = (F && nr >= 2) ? r.rounds[nr - 2].verToSrcBytes : 0;
        size_t gotKeys    = (F && nr >= 1) ? r.rounds[nr - 1].srcToVerBytes : 0;
        bool roundsOk  = nr == expRounds;
        bool requestOk = gotRequest == expRequest;
        bool keysOk    = gotKeys == expKeys;
        bool reportOk  = merged == repCounts;

        std::string pkList;
        for (const auto& c : dsw.source.pkCols) pkList += (pkList.empty() ? "" : ",") + c;
        notes.push_back("Bucketing                : " +
                        (pkList.empty() ? std::string("hash of rowKey")
                                        : "primary-key position (pk=" + pkList + ")") +
                        ", b=" + std::to_string(kMbtBuckets));
        notes.push_back("Flagged buckets          : " + std::to_string(F) + " (detection rounds " +
                        std::to_string(nr) + ", expected " + std::to_string(expRounds) + ": " +
                        checkWord(roundsOk) + ")");
        notes.push_back("Key request ver→src      : " + std::to_string(gotRequest) + " B, expected " +
                        std::to_string(expRequest) + " B: " + checkWord(requestOk));
        notes.push_back("S rows in flagged buckets: " + std::to_string(sRowCount) +
                        " (last round src→ver " + std::to_string(gotKeys) + " B, expected " +
                        std::to_string(expKeys) + " B: " + checkWord(keysOk) + ")");
        notes.push_back("T rows in flagged buckets: " + std::to_string(tRowCount));
        notes.push_back("Reported keys = S Δ T within flagged buckets: " + checkWord(reportOk));

        // A mismatch means the rebuilt buckets are not the ones MBT flagged, so
        // the replacement would not be the T2a repair of this detection run.
        if (!(roundsOk && requestOk && keysOk && reportOk)) {
            std::string all;
            for (const auto& n : notes) all += "\n    " + n;
            throw std::runtime_error("t2a: rebuilt MBT trees do not match the detection run; "
                                     "nothing applied" + all);
        }

        if (F > 0) {
            MeasureScope m;
            {
                auto w0 = std::chrono::steady_clock::now();
                PgConn tc(conn);
                st = applyReplace(tc, schema, tRows, sRows);
                wallVerMs = msSince(w0);
            }
            repairVer.record(m.stop());
            applied = true;
            notes.push_back("Rows deleted/inserted = T/S rows in flagged buckets: " +
                            checkWord(st.rowsDeleted == tRowCount && st.rowsInserted == sRowCount));
        }
        break;
    }
    }

    // ── 5. Residual (untimed) ─────────────────────────────────────────────
    long residual = symmetricDifference(rd.srcCounts, loadKeyCounts(dsw.groundTruthVerifier));
    // EXCEPT ALL runs one SQL statement over S and T, so it needs both in one database.
    std::optional<long> exceptAll;
    if (rd.srcConn == rd.tgtConn)
        exceptAll = exceptAllCount(setup, rd.ds.groundTruthSource.query, work);
    const std::string exceptAllStr = exceptAll ? std::to_string(*exceptAll) : "NA";

    // ── Log ───────────────────────────────────────────────────────────────
    std::string detectorInfo = mode.detector;
    if (mode.detector == "mbt_rlh") detectorInfo += " b=" + std::to_string(kMbtBuckets);
    if (!rd.ds.source.pkCols.empty()) {
        detectorInfo += " pk=";
        for (size_t i = 0; i < rd.ds.source.pkCols.size(); i++)
            detectorInfo += (i ? "," : "") + rd.ds.source.pkCols[i];
    }
    Logger logger(rd.ds.name + "_repair_" + mode.name, "repair_" + mode.name);
    logger.log("Dataset: " + rd.ds.name + " [" + mode.label + "; detector=" + detectorInfo +
               "; target=" + rd.targetTable + "; work=" + work + "]");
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
        << "  |S Δ T| after repair (EXCEPT ALL) : "
        << (exceptAll ? exceptAllStr : "NA (source and target are different connections)") << "\n";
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
        << residual << ',' << exceptAllStr << '\n';

    std::cout << std::fixed << std::setprecision(1)
              << "  [" << mode.name << "] TP=" << r.truePositives << " FP=" << r.falsePositives
              << " FN=" << r.falseNegatives
              << "  detect CPU src+ver=" << r.source.cpuNs / 1e6 << "+" << r.verifier.cpuNs / 1e6
              << "ms (" << r.rounds.size() << " rounds, " << r.totalBytesTransferred() << " B)"
              << "  repair CPU src+ver=" << repairSrc.cpuNs / 1e6 << "+" << repairVer.cpuNs / 1e6
              << "ms (" << repairBytes << " B)  residual=" << residual
              << " (EXCEPT ALL " << exceptAllStr << ")\n";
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

    // ── Config (same file and format as bench, core_code/main.cpp) ─────────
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

    // "source_connection" / "target_connection", built into connection strings
    // as bench's buildConn does.  Only Postgres: the repair runs SQL through libpq.
    auto pgConn = [&](const char* key) -> std::string {
        const auto& c = cfg.at(key);
        std::string type = c.value("type", std::string("postgres"));
        if (type != "postgres")
            throw std::runtime_error(std::string(key) + ": repair_bench needs a Postgres "
                                     "connection, got type '" + type + "'");
        return "host="      + c.at("host").get<std::string>() +
               " dbname="   + c.at("dbname").get<std::string>() +
               " user="     + c.at("user").get<std::string>() +
               " password=" + c.at("password").get<std::string>() +
               " port="     + c.at("port").get<std::string>();
    };

    std::vector<RepairDataset> datasets;
    try {
        const std::string srcConn = pgConn("source_connection");
        const std::string tgtConn = pgConn("target_connection");
        for (const auto& ds : cfg.at("datasets")) {
            if (!ds.contains("repair_target_table")) continue;
            auto pkCols = ds.value("pk", std::vector<std::string>{});
            auto pgRole = [&](const std::string& conn, const std::string& query) {
                return DbConfig{conn, query, false, SourceKind::Postgres, pkCols};
            };
            RepairDataset rd;
            rd.ds = {
                .name                = ds.at("name").get<std::string>(),
                .source              = pgRole(srcConn, ds.at("source_query").get<std::string>()),
                .verifier            = pgRole(tgtConn, ""),   // set per mode to the work table
                .d                   = ds.at("d").get<int>(),
                .groundTruthSource   = pgRole(srcConn, ds.at("ground_truth_source_query").get<std::string>()),
                .groundTruthVerifier = pgRole(tgtConn, ""),
            };
            rd.srcConn     = srcConn;
            rd.tgtConn     = tgtConn;
            rd.targetTable = ds.at("repair_target_table").get<std::string>();
            rd.keyCols     = ds.value("repair_key_columns", pkCols);
            if (rd.keyCols.empty())
                throw std::runtime_error("dataset " + rd.ds.name + ": set \"repair_key_columns\" "
                                         "(or \"pk\") to the column(s) to index the work table on");
            if (dataset.empty() || rd.ds.name == dataset) datasets.push_back(std::move(rd));
        }
    } catch (const std::exception& e) {
        std::cerr << "Error reading " << configPath << ": " << e.what() << "\n";
        return 1;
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
            rd.tgtCounts = loadKeyCounts(DbConfig{rd.tgtConn, "SELECT * FROM " + rd.targetTable,
                                                  false, SourceKind::Postgres, {}});
            rd.before    = symmetricDifference(rd.srcCounts, rd.tgtCounts);
            rd.srcHasDuplicates = std::any_of(rd.srcCounts.begin(), rd.srcCounts.end(),
                                              [](const auto& kv) { return kv.second > 1; });

            PgConn tc(rd.tgtConn);
            TableSchema schema = loadSchema(tc, rd.targetTable, rd.keyCols);
            PgConn sc(rd.srcConn);
            checkInvertible(sc, rd.ds.source.query, schema.sortedCols);
            checkInvertible(tc, "SELECT * FROM " + rd.targetTable, schema.sortedCols);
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
