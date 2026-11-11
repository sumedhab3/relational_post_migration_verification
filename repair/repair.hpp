// repair/repair.hpp
//
// External detect-and-repair step (revision experiment).
//
// Runs after a method's protocol has finished, through the unchanged Harness.
// It never touches agent internals: its only input from a method is
// ReconciliationResult::reportedKeys, which are full rowKey() strings.  Every
// change is applied to a scratch copy of the target table, never to the
// injected table itself and never to the source.
//
// Three ways to apply a repair:
//   applyDiff     T2b — for each reported key k (reported r_k times): if k is
//                 present at T, delete up to r_k copies; otherwise insert r_k
//                 copies (an S-only row).  Sends no messages: every S-only
//                 row already reached T as a rowKey string during detection.
//                 Requires S to hold no duplicate rows (checked by the driver).
//   applyReplace  T2a — delete the given T rows and insert the given S rows,
//                 each with its multiplicity.
//   applyReload   T1  — TRUNCATE T and load every row of a resend message.
//
// rowKey() strings are turned back into column values by splitting on '|'.
// That is exact only when no value is NULL (rowKey writes NULL as "") and no
// value contains '|'; checkInvertible() verifies this before any run.
#pragma once
#include <string>
#include <unordered_map>
#include <vector>
#include <libpq-fe.h>
#include "agent.hpp"

using KeyCounts = std::unordered_map<std::string, int>;

// ── libpq connection ──────────────────────────────────────────────────────

class PgConn {
public:
    explicit PgConn(const std::string& connStr);
    ~PgConn();

    PGconn* get() const { return conn_; }

    void exec(const std::string& sql);          // throws on error
    long execCount(const std::string& sql);     // rows affected (PQcmdTuples)
    long queryLong(const std::string& sql);     // first column of the first row

private:
    PGconn* conn_ = nullptr;

    PgConn(const PgConn&) = delete;
    PgConn& operator=(const PgConn&) = delete;
};

// ── Target table ──────────────────────────────────────────────────────────

struct TableSchema {
    std::string              table;       // table the repair writes to
    std::vector<std::string> sortedCols;  // column names, in rowKey() order
    std::vector<std::string> keyCols;     // indexed key column(s)
};

/// Drops `work`, recreates it as a copy of `target` (CREATE TABLE AS, like the
/// injection scripts), and builds a non-unique index on the key column(s).
void prepareWorkTable(PgConn& c, const std::string& work, const std::string& target,
                      const std::vector<std::string>& keyCols);

/// Reads the column names of `table` exactly as the Postgres row stream reports them.
TableSchema loadSchema(PgConn& c, const std::string& table,
                       const std::vector<std::string>& keyCols);

/// Throws unless every row of `relationSql` (a SELECT) can be rebuilt from its
/// rowKey(): no NULL values and no '|' inside any value.
void checkInvertible(PgConn& c, const std::string& relationSql,
                     const std::vector<std::string>& sortedCols);

// ── Applying a repair ─────────────────────────────────────────────────────

struct RepairStats {
    long rowsDeleted  = 0;   // for applyReload: rows in T just before TRUNCATE
    long rowsInserted = 0;
};

RepairStats applyDiff(PgConn& c, const TableSchema& s, const KeyCounts& reported);

RepairStats applyReplace(PgConn& c, const TableSchema& s,
                         const KeyCounts& targetRows, const KeyCounts& sourceRows);

RepairStats applyReload(PgConn& c, const TableSchema& s, const Message& rows);

/// Source side of T1: every row of the source as one row-list message,
/// [4B count][4B len][rowKey bytes]..., the same framing RLH uses for rows.
Message buildResendMessage(const DbConfig& source);

// ── Ground truth ──────────────────────────────────────────────────────────

/// Multiset of rowKey()s for a query — same as Harness::loadKeyCounts.
KeyCounts loadKeyCounts(const DbConfig& cfg);

/// |S Δ T| as a multiset: sum over keys of |count_S(k) - count_T(k)|.
long symmetricDifference(const KeyCounts& src, const KeyCounts& tgt);

/// SQL cross-check of symmetricDifference() using EXCEPT ALL.  Needs the source
/// query and `table` in one database (the driver skips it otherwise).
long exceptAllCount(PgConn& c, const std::string& sourceQuery, const std::string& table);

struct Correctness {
    int truePositives  = 0;
    int falsePositives = 0;
    int falseNegatives = 0;
};

/// TP/FP/FN for a reported key list — same accounting as Harness::run.
Correctness scoreReported(const KeyCounts& src, const KeyCounts& tgt,
                          const std::vector<std::string>& reported);

/// Failure markers that methods append to reportedKeys (e.g. "__RIBLT_PEELING_FAILED__").
inline bool isSentinel(const std::string& key) { return key.rfind("__", 0) == 0; }
