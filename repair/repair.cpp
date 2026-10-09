// repair/repair.cpp
#include "repair.hpp"
#include "datasource.hpp"
#include "wire_format.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <stdexcept>
#include <string_view>

// ── PgConn ────────────────────────────────────────────────────────────────

PgConn::PgConn(const std::string& connStr) : conn_(PQconnectdb(connStr.c_str())) {
    if (PQstatus(conn_) != CONNECTION_OK) {
        std::string err = PQerrorMessage(conn_);
        PQfinish(conn_);
        throw std::runtime_error("repair: " + err);
    }
}

PgConn::~PgConn() { PQfinish(conn_); }

// Runs one statement and returns its result; throws (with the SQL) on error.
static PGresult* run(PGconn* conn, const std::string& sql) {
    PGresult* res = PQexec(conn, sql.c_str());
    ExecStatusType st = PQresultStatus(res);
    if (st != PGRES_COMMAND_OK && st != PGRES_TUPLES_OK) {
        std::string err = PQresultErrorMessage(res);
        PQclear(res);
        throw std::runtime_error("repair: " + err + "  in: " + sql.substr(0, 300));
    }
    return res;
}

void PgConn::exec(const std::string& sql) { PQclear(run(conn_, sql)); }

long PgConn::execCount(const std::string& sql) {
    PGresult* res = run(conn_, sql);
    long n = std::atol(PQcmdTuples(res));
    PQclear(res);
    return n;
}

long PgConn::queryLong(const std::string& sql) {
    PGresult* res = run(conn_, sql);
    long n = (PQntuples(res) > 0) ? std::atol(PQgetvalue(res, 0, 0)) : 0;
    PQclear(res);
    return n;
}

// ── SQL helpers ───────────────────────────────────────────────────────────

static std::string quoteIdent(const std::string& name) {
    std::string q = "\"";
    for (char ch : name) q += (ch == '"') ? std::string("\"\"") : std::string(1, ch);
    return q + "\"";
}

// "p.c1, p.c2, ..." over the given columns.
static std::string colList(const std::vector<std::string>& cols, const std::string& prefix = "") {
    std::string out;
    for (size_t i = 0; i < cols.size(); i++) {
        if (i) out += ", ";
        out += prefix + quoteIdent(cols[i]);
    }
    return out;
}

// FROM clause pairing each staged row s with the ctids (m.tid) of its copies
// at T: equality on the indexed key column(s), then full-row equality to pick
// out the exact row version.  LATERAL keeps this one index probe per staged
// row whatever the key distribution; a plain join can turn into a merge join
// over the whole index when the staged keys are clustered.
static std::string stageMatches(const TableSchema& s, const std::string& stage) {
    std::string cond;
    for (const auto& k : s.keyCols) {
        if (!cond.empty()) cond += " AND ";
        cond += "w." + quoteIdent(k) + " = s." + quoteIdent(k);
    }
    cond += " AND (" + colList(s.sortedCols, "w.") + ") IS NOT DISTINCT FROM ("
          + colList(s.sortedCols, "s.") + ")";
    return " FROM " + stage + " s CROSS JOIN LATERAL (SELECT w.ctid AS tid FROM " + s.table +
           " w WHERE " + cond + ") m";
}

static std::string trimQuery(std::string q) {
    while (!q.empty() && (q.back() == ';' || std::isspace(static_cast<unsigned char>(q.back()))))
        q.pop_back();
    return q;
}

// ── rowKey() → column values ──────────────────────────────────────────────

// Inverse of rowKey() for the target's columns.  checkInvertible() has ruled
// out '|' inside values, so the next '|' always ends the current value.
static void splitRowKey(std::string_view key, const std::vector<std::string>& cols,
                        std::vector<std::string_view>& vals) {
    vals.clear();
    size_t pos = 0;
    for (const auto& c : cols) {
        size_t eq = pos + c.size();
        if (eq >= key.size() || key.compare(pos, c.size(), c) != 0 || key[eq] != '=')
            throw std::runtime_error("repair: reported key does not match target columns: "
                                     + std::string(key.substr(0, 200)));
        size_t bar = key.find('|', eq + 1);
        if (bar == std::string_view::npos)
            throw std::runtime_error("repair: truncated rowKey: " + std::string(key.substr(0, 200)));
        vals.push_back(key.substr(eq + 1, bar - eq - 1));
        pos = bar + 1;
    }
    if (pos != key.size())
        throw std::runtime_error("repair: rowKey has extra columns: " + std::string(key.substr(0, 200)));
}

// ── COPY FROM STDIN (text format) ─────────────────────────────────────────

class CopyWriter {
public:
    CopyWriter(PgConn& c, const std::string& copySql) : conn_(c.get()) {
        PGresult* res = PQexec(conn_, copySql.c_str());
        bool ok = PQresultStatus(res) == PGRES_COPY_IN;
        std::string err = PQresultErrorMessage(res);
        PQclear(res);
        if (!ok) throw std::runtime_error("repair: COPY failed to start: " + err);
    }

    // One row: the column values, then any trailing integer columns.
    void row(const std::vector<std::string_view>& vals, std::initializer_list<long> extra = {}) {
        bool first = true;
        for (auto v : vals) {
            if (!first) buf_ += '\t';
            first = false;
            for (char ch : v) {
                switch (ch) {
                    case '\\': buf_ += "\\\\"; break;
                    case '\t': buf_ += "\\t";  break;
                    case '\n': buf_ += "\\n";  break;
                    case '\r': buf_ += "\\r";  break;
                    default:   buf_ += ch;
                }
            }
        }
        for (long x : extra) { buf_ += '\t'; buf_ += std::to_string(x); }
        buf_ += '\n';
        if (buf_.size() >= (1u << 20)) flush();
    }

    // Ends the COPY and returns the number of rows loaded.
    long finish() {
        flush();
        if (PQputCopyEnd(conn_, nullptr) != 1)
            throw std::runtime_error(std::string("repair: COPY end: ") + PQerrorMessage(conn_));
        PGresult* res = PQgetResult(conn_);
        bool ok = PQresultStatus(res) == PGRES_COMMAND_OK;
        std::string err = PQresultErrorMessage(res);
        long n = std::atol(PQcmdTuples(res));
        PQclear(res);
        while (PGresult* r = PQgetResult(conn_)) PQclear(r);
        if (!ok) throw std::runtime_error("repair: COPY failed: " + err);
        return n;
    }

private:
    PGconn*     conn_;
    std::string buf_;

    void flush() {
        if (buf_.empty()) return;
        if (PQputCopyData(conn_, buf_.data(), static_cast<int>(buf_.size())) != 1)
            throw std::runtime_error(std::string("repair: COPY data: ") + PQerrorMessage(conn_));
        buf_.clear();
    }
};

// Temp table shaped like the target plus pmdiv_id / pmdiv_r (row multiplicity),
// filled with the given rows.  Dropped at COMMIT.
static void createStage(PgConn& c, const TableSchema& s, const std::string& stage,
                        const KeyCounts& rows) {
    c.exec("CREATE TEMP TABLE " + stage + " ON COMMIT DROP AS SELECT w.*, "
           "0::int AS pmdiv_id, 0::int AS pmdiv_r FROM " + s.table + " w LIMIT 0");
    CopyWriter cw(c, "COPY " + stage + " (" + colList(s.sortedCols) + ", pmdiv_id, pmdiv_r) FROM STDIN");
    std::vector<std::string_view> vals;
    long id = 0;
    for (const auto& [key, r] : rows) {
        splitRowKey(key, s.sortedCols, vals);
        cw.row(vals, {id++, r});
    }
    cw.finish();
    c.exec("ANALYZE " + stage);
}

// ── Schema and invertibility ──────────────────────────────────────────────

TableSchema loadSchema(PgConn& c, const std::string& table,
                       const std::vector<std::string>& keyCols) {
    TableSchema s;
    s.table   = table;
    s.keyCols = keyCols;
    PGresult* res = run(c.get(), "SELECT * FROM " + table + " LIMIT 0");
    for (int i = 0; i < PQnfields(res); i++) s.sortedCols.emplace_back(PQfname(res, i));
    PQclear(res);
    std::sort(s.sortedCols.begin(), s.sortedCols.end());   // rowKey() sorts the same way
    for (const auto& k : keyCols)
        if (!std::binary_search(s.sortedCols.begin(), s.sortedCols.end(), k))
            throw std::runtime_error("repair: key column '" + k + "' not in " + table);
    return s;
}

void prepareWorkTable(PgConn& c, const std::string& work, const std::string& target,
                      const std::vector<std::string>& keyCols) {
    c.exec("DROP TABLE IF EXISTS " + work);
    c.exec("CREATE TABLE " + work + " AS SELECT * FROM " + target);
    c.exec("CREATE INDEX ON " + work + " (" + colList(keyCols) + ")");
    c.exec("ANALYZE " + work);
}

void checkInvertible(PgConn& c, const std::string& relationSql,
                     const std::vector<std::string>& sortedCols) {
    std::string cond;
    for (const auto& col : sortedCols) {
        if (!cond.empty()) cond += " OR ";
        std::string q = "q." + quoteIdent(col);
        cond += q + " IS NULL OR strpos(" + q + "::text, '|') > 0";
    }
    long bad = c.queryLong("SELECT count(*) FROM (" + trimQuery(relationSql) + ") q WHERE " + cond);
    if (bad > 0)
        throw std::runtime_error("repair: " + std::to_string(bad) + " rows of [" + relationSql +
                                 "] have a NULL or a '|' in some column; their rowKey() "
                                 "cannot be turned back into a row");
}

// ── Applying a repair ─────────────────────────────────────────────────────

RepairStats applyDiff(PgConn& c, const TableSchema& s, const KeyCounts& reported) {
    RepairStats st;
    c.exec("BEGIN");
    createStage(c, s, "pmdiv_stage", reported);

    // Copies of each reported row at T, numbered so at most r_k are deleted.
    c.exec("CREATE TEMP TABLE pmdiv_match ON COMMIT DROP AS "
           "SELECT m.tid, s.pmdiv_id AS sid, s.pmdiv_r AS r, "
           "row_number() OVER (PARTITION BY s.pmdiv_id ORDER BY m.tid) AS rn" +
           stageMatches(s, "pmdiv_stage"));

    st.rowsDeleted = c.execCount(
        "DELETE FROM " + s.table +
        " WHERE ctid = ANY(ARRAY(SELECT tid FROM pmdiv_match WHERE rn <= r))");

    // Reported rows with no copy at T are S-only: insert r_k copies.
    st.rowsInserted = c.execCount(
        "INSERT INTO " + s.table + " (" + colList(s.sortedCols) + ") "
        "SELECT " + colList(s.sortedCols, "s.") + " FROM pmdiv_stage s "
        "CROSS JOIN LATERAL generate_series(1, s.pmdiv_r) "
        "WHERE NOT EXISTS (SELECT 1 FROM pmdiv_match m WHERE m.sid = s.pmdiv_id)");

    c.exec("COMMIT");
    return st;
}

RepairStats applyReplace(PgConn& c, const TableSchema& s,
                         const KeyCounts& targetRows, const KeyCounts& sourceRows) {
    RepairStats st;
    c.exec("BEGIN");
    createStage(c, s, "pmdiv_del", targetRows);
    createStage(c, s, "pmdiv_ins", sourceRows);

    // Copies of each given T row, numbered so exactly r_k of them are deleted.
    // With hash bucketing r_k is every copy at T (all copies share a bucket);
    // with primary-key position bucketing, copies of one row can straddle a
    // flagged and an unflagged bucket, and only the flagged ones may go.
    c.exec("CREATE TEMP TABLE pmdiv_match ON COMMIT DROP AS "
           "SELECT m.tid, s.pmdiv_r AS r, "
           "row_number() OVER (PARTITION BY s.pmdiv_id ORDER BY m.tid) AS rn" +
           stageMatches(s, "pmdiv_del"));
    st.rowsDeleted = c.execCount(
        "DELETE FROM " + s.table +
        " WHERE ctid = ANY(ARRAY(SELECT tid FROM pmdiv_match WHERE rn <= r))");
    st.rowsInserted = c.execCount(
        "INSERT INTO " + s.table + " (" + colList(s.sortedCols) + ") "
        "SELECT " + colList(s.sortedCols, "s.") + " FROM pmdiv_ins s "
        "CROSS JOIN LATERAL generate_series(1, s.pmdiv_r)");

    c.exec("COMMIT");
    return st;
}

RepairStats applyReload(PgConn& c, const TableSchema& s, const Message& rows) {
    RepairStats st;
    c.exec("BEGIN");
    st.rowsDeleted = c.queryLong("SELECT count(*) FROM " + s.table);   // rows TRUNCATE removes
    c.exec("TRUNCATE " + s.table);

    CopyWriter cw(c, "COPY " + s.table + " (" + colList(s.sortedCols) + ") FROM STDIN");
    std::vector<std::string_view> vals;
    size_t pos = 0;
    uint32_t n = r32(rows, pos);
    const char* base = reinterpret_cast<const char*>(rows.data());
    for (uint32_t i = 0; i < n; i++) {
        uint32_t len = r32(rows, pos);
        splitRowKey(std::string_view(base + pos, len), s.sortedCols, vals);
        cw.row(vals);
        pos += len;
    }
    st.rowsInserted = cw.finish();

    c.exec("COMMIT");
    return st;
}

Message buildResendMessage(const DbConfig& source) {
    Message buf;
    w32(buf, 0);   // row count, patched below
    uint32_t n = 0;
    auto stream = makeRowStream(source);
    stream->forEach([&](const Row& row) {
        std::string key = rowKey(row);
        w32(buf, static_cast<uint32_t>(key.size()));
        const auto* kp = reinterpret_cast<const std::byte*>(key.data());
        buf.insert(buf.end(), kp, kp + key.size());
        n++;
    });
    for (int i = 0; i < 4; ++i) buf[i] = std::byte((n >> (8*i)) & 0xFF);
    return buf;
}

// ── Ground truth ──────────────────────────────────────────────────────────

KeyCounts loadKeyCounts(const DbConfig& cfg) {
    // Same stream as Harness::loadKeyCounts: makeRowStream(cfg).
    KeyCounts counts;
    auto stream = makeRowStream(cfg);
    stream->forEach([&](const Row& row) { counts[rowKey(row)]++; });
    return counts;
}

long symmetricDifference(const KeyCounts& src, const KeyCounts& tgt) {
    long n = 0;
    for (const auto& [k, cs] : src) {
        auto it = tgt.find(k);
        n += std::abs(cs - (it == tgt.end() ? 0 : it->second));
    }
    for (const auto& [k, ct] : tgt)
        if (!src.count(k)) n += ct;
    return n;
}

long exceptAllCount(PgConn& c, const std::string& sourceQuery, const std::string& table) {
    std::string s = "(" + trimQuery(sourceQuery) + ")";
    std::string t = "(SELECT * FROM " + table + ")";
    return c.queryLong("SELECT count(*) FROM ((" + s + " EXCEPT ALL " + t + ") UNION ALL ("
                       + t + " EXCEPT ALL " + s + ")) d");
}

Correctness scoreReported(const KeyCounts& src, const KeyCounts& tgt,
                          const std::vector<std::string>& reported) {
    // Mirrors harness.cpp Phase 3 exactly.
    KeyCounts gtCounts;
    for (const auto& [k, srcCnt] : src) {
        int verCnt = tgt.count(k) ? tgt.at(k) : 0;
        int diff = std::abs(srcCnt - verCnt);
        if (diff > 0) gtCounts[k] = diff;
    }
    for (const auto& [k, verCnt] : tgt)
        if (!src.count(k)) gtCounts[k] = verCnt;

    KeyCounts repCounts;
    for (const auto& k : reported) repCounts[k]++;

    Correctness c;
    for (const auto& [k, gtCnt] : gtCounts) {
        int repCnt = repCounts.count(k) ? repCounts.at(k) : 0;
        int matched = std::min(gtCnt, repCnt);
        c.truePositives  += matched;
        c.falseNegatives += gtCnt - matched;
    }
    for (const auto& [k, repCnt] : repCounts) {
        int gtCnt = gtCounts.count(k) ? gtCounts.at(k) : 0;
        if (repCnt > gtCnt) c.falsePositives += repCnt - gtCnt;
    }
    return c;
}
