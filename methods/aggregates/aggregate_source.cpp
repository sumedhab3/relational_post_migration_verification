// methods/aggregates/aggregate_source.cpp
#include "agent.hpp"
#include "datasource.hpp"
#include "aggregate_agents.hpp"
#include <map>
#include <sstream>
#include <cmath>
#include <limits>
#include <algorithm>

// ── Internal types ────────────────────────────────────────────────────────

struct ColStats {
    int64_t     nullCount = 0;
    std::string minVal;
    std::string maxVal;
    double      sum       = 0.0;
    double      kComp     = 0.0;  // Kahan compensation
    bool        isNumeric = true;
    bool        first     = true;
};

struct TableAgg {
    int64_t                       rowCount = 0;
    std::map<std::string, ColStats> cols;   // sorted by column name for stable serialization
};

// ── Helpers ───────────────────────────────────────────────────────────────

static void kahanAdd(double& sum, double& comp, double val) {
    double y = val - comp;
    double t = sum + y;
    comp = (t - sum) - y;
    sum  = t;
}

static TableAgg computeAgg(const DbConfig& cfg) {
    TableAgg agg;
    RowStream stream(cfg.connStr, cfg.query, cfg.bad);
    stream.forEach([&](const Row& row) {
        ++agg.rowCount;
        for (const auto& [colName, val] : row) {
            ColStats& cs = agg.cols[colName];
            if (val.empty()) {
                ++cs.nullCount;
                continue;
            }
            if (cs.first) {
                cs.minVal = val;
                cs.maxVal = val;
                cs.first  = false;
            } else {
                if (val < cs.minVal) cs.minVal = val;
                if (val > cs.maxVal) cs.maxVal = val;
            }
            if (cs.isNumeric) {
                try {
                    double d = std::stod(val);
                    kahanAdd(cs.sum, cs.kComp, d);
                } catch (...) {
                    cs.isNumeric = false;
                    cs.sum  = 0.0;
                    cs.kComp = 0.0;
                }
            }
        }
    });
    return agg;
}

// Line-based text serialization: human-readable and easy to parse.
// Format per column:
//   COL <name>
//   NULLS <n>
//   MIN <val>
//   MAX <val>
//   SUM <val>       (0 if not numeric)
//   NUMERIC <0|1>
static Message serializeAgg(const TableAgg& agg) {
    std::ostringstream ss;
    ss << "ROWS " << agg.rowCount << "\n";
    for (const auto& [name, cs] : agg.cols) {
        ss << "COL "     << name           << "\n";
        ss << "NULLS "   << cs.nullCount   << "\n";
        ss << "MIN "     << cs.minVal      << "\n";
        ss << "MAX "     << cs.maxVal      << "\n";
        ss << "SUM "     << std::to_string(cs.sum) << "\n";
        ss << "NUMERIC " << (cs.isNumeric ? 1 : 0) << "\n";
    }
    const std::string s = ss.str();
    Message msg(s.size());
    for (size_t i = 0; i < s.size(); i++)
        msg[i] = std::byte(s[i]);
    return msg;
}

static TableAgg deserializeAgg(const Message& msg) {
    std::string s(msg.size(), '\0');
    for (size_t i = 0; i < msg.size(); i++)
        s[i] = static_cast<char>(msg[i]);

    TableAgg agg;
    std::istringstream ss(s);
    std::string line;
    ColStats* cur = nullptr;

    while (std::getline(ss, line)) {
        if (line.empty()) continue;
        auto sp = line.find(' ');
        const std::string tag = (sp != std::string::npos) ? line.substr(0, sp) : line;
        const std::string val = (sp != std::string::npos) ? line.substr(sp + 1) : "";

        if (tag == "ROWS") {
            agg.rowCount = std::stoll(val);
        } else if (tag == "COL") {
            cur = &agg.cols[val];
        } else if (cur) {
            if (tag == "NULLS")   cur->nullCount = std::stoll(val);
            else if (tag == "MIN")     cur->minVal    = val;
            else if (tag == "MAX")     cur->maxVal    = val;
            else if (tag == "SUM")     cur->sum       = std::stod(val);
            else if (tag == "NUMERIC") cur->isNumeric = (val == "1");
        }
    }
    return agg;
}

static std::vector<std::string> compareAgg(const TableAgg& a, const TableAgg& b) {
    std::vector<std::string> mismatches;

    if (a.rowCount != b.rowCount)
        mismatches.push_back("ROW_COUNT");

    for (const auto& [name, ca] : a.cols) {
        auto it = b.cols.find(name);
        if (it == b.cols.end()) {
            mismatches.push_back("COL_MISSING:" + name);
            continue;
        }
        const ColStats& cb = it->second;

        if (ca.nullCount != cb.nullCount) mismatches.push_back("COL:" + name + ":NULLS");
        if (ca.minVal    != cb.minVal)    mismatches.push_back("COL:" + name + ":MIN");
        if (ca.maxVal    != cb.maxVal)    mismatches.push_back("COL:" + name + ":MAX");
        if (ca.isNumeric != cb.isNumeric) mismatches.push_back("COL:" + name + ":NUMERIC");

        if (ca.isNumeric && cb.isNumeric) {
            // Relative epsilon to tolerate floating-point accumulation order differences.
            double eps = 1e-6 * std::max({std::abs(ca.sum), std::abs(cb.sum), 1.0});
            if (std::abs(ca.sum - cb.sum) > eps) mismatches.push_back("COL:" + name + ":SUM");
        }
    }

    for (const auto& [name, _] : b.cols) {
        if (a.cols.find(name) == a.cols.end())
            mismatches.push_back("COL_EXTRA:" + name);
    }

    return mismatches;
}

// ── Source ────────────────────────────────────────────────────────────────

void AggregateSource::init(const DbConfig& cfg) {
    msg_ = serializeAgg(computeAgg(cfg));
}

Message AggregateSource::nextMessage() {
    done_ = true;
    return msg_;
}

bool AggregateSource::done() const { return done_; }

// ── Verifier ──────────────────────────────────────────────────────────────

void AggregateVerifier::init(const DbConfig& cfg) {
    localMsg_ = serializeAgg(computeAgg(cfg));
}

std::optional<Message> AggregateVerifier::process(const Message& msg) {
    mismatches_ = compareAgg(deserializeAgg(localMsg_), deserializeAgg(msg));
    done_       = true;
    return std::nullopt;
}

bool AggregateVerifier::done() const { return done_; }

ReconciliationResult AggregateVerifier::result() const {
    return {mismatches_};
}
