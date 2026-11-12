// test_iblt/test_iblt_main.cpp
//
// Standalone peeling test for the IBLT in methods/iblt/iblt.hpp.
//
// Two lists of integers (a "source" list and a "verifier" list) are each
// inserted (as decimal strings) into their own IBLT; the verifier IBLT is
// subtracted from the source IBLT and the result is peeled.  The program
// reports whether peeling finished (every cell drained to zero) or failed.
//
// The integer lists come from one of two places:
//   1. Files  — whitespace-separated unsigned integers (one per line is the
//               format this program writes).  Lines starting with '#' are
//               ignored.
//   2. A database — rows are fetched exactly as core_code/main.cpp does
//               (config.json source/target connections + a named dataset) and
//               each row becomes XXH64(rowKey(row), 0), the same row hash the
//               rlh / hashtable / merkle methods use.  The fetched hashes can
//               be written out to files and re-used later with mode 1.
//
// Build (from test_iblt/):
//   cmake -S . -B build && cmake --build build
//
// Usage:
//   iblt_peel_test --source-file A.txt --verifier-file B.txt [options]
//   iblt_peel_test --dataset NAME [--config cfg.json] [--bad-kappa]
//             [--write-source-file A.txt] [--write-verifier-file B.txt]
//             [--generate-only] [options]
//
// Options:
//   --cells N      number of IBLT cells (required with files; with --dataset
//                  it defaults to 2*d from the config, as in core_code/main.cpp)
//   --hashes K     cell-index hash functions per key, 1..8 (default 3)
//   --cell-seeds S0,S1,...
//                  seeds of the cell-index hashes (CellSeeds in
//                  methods/iblt/iblt.hpp), decimal or 0x-hex, up to 8;
//                  entries not given keep their CELL_SEEDS defaults
//   --cell-seeds-file PATH
//                  same as --cell-seeds, but read from a file in the integer
//                  file format (whitespace-separated, '#' comment lines)
//   --trials T     repeat T times; trial t > 0 derives fresh cell seeds by
//                  SplitMix64-mixing each given seed with t and its hash
//                  index; trial 0 uses exactly the given seeds (default 1).
//                  Only the first 100 trials are listed individually; the
//                  success count and percentage always cover all T trials.
//
// Every run writes a log of the per-trial results and the overall success
// count and percentage to logs/iblt_peel_test/<label>/<label>_<timestamp>.log
// (under the current directory), where <label> is the dataset name or
// "<source file stem>_vs_<verifier file stem>".
//
// Exit status: 0 if every trial peeled completely,
//              2 if any trial failed to peel,
//              1 on usage / input errors.

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include <json.hpp>
#include <xxhash.h>

#include "agent.hpp"
#include "datasource.hpp"
#include "logger.hpp"
#include "../methods/iblt/iblt.hpp"

// ── Integer list I/O ──────────────────────────────────────────────────────

static std::vector<uint64_t> readIntegers(const std::string& path) {
    std::ifstream in(path);
    if (!in.is_open()) throw std::runtime_error("could not open " + path);

    std::vector<uint64_t> out;
    std::string line;
    size_t lineNo = 0;
    while (std::getline(in, line)) {
        ++lineNo;
        if (!line.empty() && line[0] == '#') continue;
        std::istringstream ss(line);
        std::string tok;
        while (ss >> tok) {
            char* end = nullptr;
            errno = 0;
            uint64_t v = std::strtoull(tok.c_str(), &end, 0);
            if (errno != 0 || *end != '\0')
                throw std::runtime_error(path + ":" + std::to_string(lineNo) +
                                         ": not an integer: '" + tok + "'");
            out.push_back(v);
        }
    }
    return out;
}

static void writeIntegers(const std::string& path, const std::vector<uint64_t>& vals) {
    std::ofstream out(path);
    if (!out.is_open()) throw std::runtime_error("could not open " + path + " for writing");
    for (uint64_t v : vals) out << v << '\n';
}

// One integer per row: XXH64(rowKey(row), 0), as in the rlh / hashtable methods.
static std::vector<uint64_t> fetchRowHashes(const DbConfig& cfg) {
    std::vector<uint64_t> out;
    auto stream = makeRowStream(cfg);
    stream->forEach([&](const Row& row) {
        std::string key = rowKey(row);
        out.push_back(XXH64(key.data(), key.size(), 0));
    });
    return out;
}

// ── Config loading (mirrors core_code/main.cpp) ───────────────────────────

struct FetchedDataset {
    DbConfig source, verifier;
    int d = 0;
};

static FetchedDataset loadDataset(const std::string& configPath,
                                  const std::string& name, bool badKappa) {
    std::ifstream configFile(configPath);
    if (!configFile.is_open())
        throw std::runtime_error("could not open config file: " + configPath);
    nlohmann::json cfg;
    configFile >> cfg;

    struct ConnInfo { std::string connStr; SourceKind kind; };
    auto buildConn = [](const nlohmann::json& c, const std::string& label) -> ConnInfo {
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
        if (type == "csv")
            return { c.at("path").get<std::string>(), SourceKind::Csv };
        throw std::runtime_error(label + ": unsupported type '" + type +
            "' (use \"postgres\", \"mysql\", or \"csv\")");
    };

    ConnInfo sourceConn = buildConn(cfg.at("source_connection"), "source_connection");
    ConnInfo targetConn = buildConn(cfg.at("target_connection"), "target_connection");

    auto resolveRole = [](const nlohmann::json& ds, const ConnInfo& conn,
                          const std::string& queryKey, bool bad) -> DbConfig {
        if (conn.kind == SourceKind::Csv)
            return DbConfig{ conn.connStr, "", bad, SourceKind::Csv, {} };
        return DbConfig{ conn.connStr, ds.at(queryKey).get<std::string>(), bad, conn.kind, {} };
    };

    std::string available;
    for (const auto& ds : cfg.at("datasets")) {
        const std::string dsName = ds.at("name").get<std::string>();
        if (dsName == name) {
            return {
                resolveRole(ds, sourceConn, "source_query",   false),
                resolveRole(ds, targetConn, "verifier_query", badKappa),
                ds.value("d", 0),
            };
        }
        available += " " + dsName;
    }
    throw std::runtime_error("unknown dataset: " + name + "\nAvailable datasets:" + available);
}

// Parses "S0,S1,..." into the leading entries of a copy of CELL_SEEDS.
static CellSeeds parseCellSeeds(const std::string& list) {
    CellSeeds seeds = CELL_SEEDS;
    std::istringstream ss(list);
    std::string tok;
    size_t i = 0;
    while (std::getline(ss, tok, ',')) {
        if (i >= seeds.size())
            throw std::runtime_error("--cell-seeds takes at most " + std::to_string(seeds.size()) + " seeds");
        char* end = nullptr;
        errno = 0;
        seeds[i++] = std::strtoull(tok.c_str(), &end, 0);
        if (tok.empty() || errno != 0 || *end != '\0')
            throw std::runtime_error("--cell-seeds: not an integer: '" + tok + "'");
    }
    return seeds;
}

// SplitMix64 finalizer: a bijective 64-bit mixer whose outputs look
// unrelated even for inputs that differ in a single bit.
static uint64_t splitmix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

// Seeds for trial t.  Trial 0 uses the given seeds unchanged; later trials
// mix each base seed with the trial number and its hash index, so seeds are
// uncorrelated across trials and across hash functions, yet reproducible.
static CellSeeds trialCellSeeds(const CellSeeds& base, int t) {
    if (t == 0) return base;
    CellSeeds seeds = base;
    for (size_t h = 0; h < seeds.size(); ++h)
        seeds[h] = splitmix64(splitmix64(base[h] ^ splitmix64(static_cast<uint64_t>(t))) + h);
    return seeds;
}

// Reads up to 8 seeds from a file (same format as the integer lists) into
// the leading entries of a copy of CELL_SEEDS.
static CellSeeds readCellSeeds(const std::string& path) {
    CellSeeds seeds = CELL_SEEDS;
    std::vector<uint64_t> vals = readIntegers(path);
    if (vals.size() > seeds.size())
        throw std::runtime_error(path + ": at most " + std::to_string(seeds.size()) +
                                 " seeds allowed, found " + std::to_string(vals.size()));
    std::copy(vals.begin(), vals.end(), seeds.begin());
    return seeds;
}

// ── main ──────────────────────────────────────────────────────────────────

static void usage(const char* argv0) {
    std::cerr << "Usage:\n"
              << "  " << argv0 << " --source-file A --verifier-file B [options]\n"
              << "  " << argv0 << " --dataset NAME [--config cfg.json] [--bad-kappa]\n"
              << "      [--write-source-file A] [--write-verifier-file B] [--generate-only] [options]\n"
              << "Options: [--cells N] [--hashes K] [--cell-seeds S0,S1,... | --cell-seeds-file PATH] [--trials T]\n";
}

int main(int argc, char* argv[]) {
    std::string configPath = "config.json";
    std::string dataset;
    std::string sourceFile, verifierFile;
    std::string writeSourceFile, writeVerifierFile;
    bool   badKappa     = false;
    bool   generateOnly = false;
    size_t numCells     = 0;   // 0 = choose a default
    int    numHashes    = 3;
    CellSeeds cellSeeds = CELL_SEEDS;
    bool   seedsGiven   = false;
    int    trials       = 1;

    try {
        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i];
            auto next = [&]() -> std::string {
                if (i + 1 >= argc) throw std::runtime_error(arg + " needs a value");
                return argv[++i];
            };
            if      (arg == "--config" || arg == "-c")  configPath        = next();
            else if (arg == "--dataset" || arg == "-d") dataset           = next();
            else if (arg == "--source-file")            sourceFile        = next();
            else if (arg == "--verifier-file")          verifierFile      = next();
            else if (arg == "--write-source-file")      writeSourceFile   = next();
            else if (arg == "--write-verifier-file")    writeVerifierFile = next();
            else if (arg == "--generate-only")          generateOnly      = true;
            else if (arg == "--bad-kappa" || arg == "-b") badKappa        = true;
            else if (arg == "--cells")                  numCells  = std::stoull(next());
            else if (arg == "--hashes")                 numHashes = std::stoi(next());
            else if (arg == "--cell-seeds" || arg == "--cell-seeds-file") {
                if (seedsGiven)
                    throw std::runtime_error("give --cell-seeds or --cell-seeds-file, not both");
                cellSeeds  = arg == "--cell-seeds" ? parseCellSeeds(next()) : readCellSeeds(next());
                seedsGiven = true;
            }
            else if (arg == "--trials")                 trials    = std::stoi(next());
            else { usage(argv[0]); return 1; }
        }
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        usage(argv[0]);
        return 1;
    }
    if (configPath == "config.json") {
        if (const char* env = std::getenv("PMDIV_CONFIG")) configPath = env;
    }

    const bool fromFiles = !sourceFile.empty() || !verifierFile.empty();
    if (fromFiles == !dataset.empty()) {
        std::cerr << "Error: give either --source-file/--verifier-file or --dataset (not both)\n";
        usage(argv[0]);
        return 1;
    }
    if (fromFiles && (sourceFile.empty() || verifierFile.empty())) {
        std::cerr << "Error: --source-file and --verifier-file must be given together\n";
        return 1;
    }
    if (generateOnly && (writeSourceFile.empty() || writeVerifierFile.empty())) {
        std::cerr << "Error: --generate-only needs --write-source-file and --write-verifier-file\n";
        return 1;
    }
    if (numHashes < 1 || numHashes > 8 || trials < 1) {
        std::cerr << "Error: --hashes must be 1..8 and --trials >= 1\n";
        return 1;
    }

    // ── Load the two integer lists ────────────────────────────────────────
    std::vector<uint64_t> src, ver;
    int configD = 0;
    try {
        if (fromFiles) {
            src = readIntegers(sourceFile);
            ver = readIntegers(verifierFile);
        } else {
            FetchedDataset ds = loadDataset(configPath, dataset, badKappa);
            configD = ds.d;
            std::cout << "Fetching source rows for dataset " << dataset << " ...\n";
            src = fetchRowHashes(ds.source);
            std::cout << "Fetching verifier rows for dataset " << dataset << " ...\n";
            ver = fetchRowHashes(ds.verifier);
        }
        if (!writeSourceFile.empty()) {
            writeIntegers(writeSourceFile, src);
            std::cout << "Wrote " << src.size() << " source integers to " << writeSourceFile << "\n";
        }
        if (!writeVerifierFile.empty()) {
            writeIntegers(writeVerifierFile, ver);
            std::cout << "Wrote " << ver.size() << " verifier integers to " << writeVerifierFile << "\n";
        }
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }
    if (generateOnly) return 0;

    // Same sizing rule as the iblt runs in core_code/main.cpp (2 * d).
    if (numCells == 0) numCells = 2 * static_cast<size_t>(std::max(configD, 0));
    if (numCells == 0) {
        std::cerr << "Error: --cells is required (no positive d in the config to default from)\n";
        return 1;
    }

    // ── Log file ──────────────────────────────────────────────────────────
    // Named after the dataset, or "<source>_vs_<verifier>" for file input;
    // written to logs/iblt_peel_test/<label>/ under the current directory.
    const std::string label = fromFiles
        ? std::filesystem::path(sourceFile).stem().string() + "_vs_" +
          std::filesystem::path(verifierFile).stem().string()
        : dataset;
    std::unique_ptr<Logger> logger;
    try {
        logger = std::make_unique<Logger>(label, "iblt_peel_test");
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }

    // Writes a line to both stdout and the log file.
    auto report = [&](const std::string& line) {
        std::cout << line << "\n";
        logger->log(line);
    };

    report(fromFiles ? "Source file:       " + sourceFile + "\n" +
                       "Verifier file:     " + verifierFile
                     : "Dataset:           " + dataset + " (config " + configPath + ")");
    report("Source integers:   " + std::to_string(src.size()));
    report("Verifier integers: " + std::to_string(ver.size()));
    report("IBLT:              cells=" + std::to_string(numCells) +
           " hashes=" + std::to_string(numHashes));

    // ── Run trials ────────────────────────────────────────────────────────
    // Only the first MAX_LOGGED_TRIALS trials get a per-trial line; the
    // summary below still counts every trial.
    constexpr int MAX_LOGGED_TRIALS = 100;
    int peeled = 0;
    for (int t = 0; t < trials; ++t) {
        CellSeeds trialSeeds = trialCellSeeds(cellSeeds, t);

        IBLT a(numCells, numHashes, trialSeeds);
        IBLT b(numCells, numHashes, trialSeeds);
        for (uint64_t v : src) a.insert(v);
        for (uint64_t v : ver) b.insert(v);

        a.subtract(b);
        bool complete = a.list().complete;
        if (complete) peeled++;

        if (t >= MAX_LOGGED_TRIALS) continue;
        std::ostringstream line;
        line << "  Trial " << t << " (seeds=";
        for (int h = 0; h < numHashes; ++h)
            line << (h ? "," : "") << "0x" << std::hex << trialSeeds[h] << std::dec;
        line << "): " << (complete ? "PEELED" : "FAILED");
        report(line.str());
    }
    if (trials > MAX_LOGGED_TRIALS)
        report("  ... " + std::to_string(trials - MAX_LOGGED_TRIALS) +
               " further trial(s) not shown (only the first " +
               std::to_string(MAX_LOGGED_TRIALS) + " are logged)");

    std::ostringstream summary;
    summary << "Peeling succeeded in " << peeled << "/" << trials << " trial(s) ("
            << std::fixed << std::setprecision(2) << 100.0 * peeled / trials << "%)";
    report(summary.str());
    std::cout << "Log written to logs/iblt_peel_test/" << label << "/\n";

    return peeled == trials ? 0 : 2;
}
