// datasource.hpp
#pragma once
#include <algorithm>
#include <ctime>
#include <string>
#include <vector>
#include <functional>
#include <stdexcept>
#include <libpq-fe.h>   // PostgreSQL C client library

// A single database row: column name → value (as string).
// Using strings keeps things simple and type-agnostic across methods.
// If a method needs typed columns (int, float), it parses from string itself.
using Row = std::vector<std::pair<std::string, std::string>>;

// A canonical string key for a row — used for hashing and comparison.
// Concatenates all column values in a deterministic order.
// This is essentially your κ (canonicalization function) from the paper.
// Sorts columns by name before concatenating so the key is independent of
// the order columns appear in the SELECT clause.  This means a source query
// with "SELECT a, b" and a verifier query with "SELECT b, a" still produce
// matching keys for identical rows.
inline std::string corruptVal(const std::string& val) {
    try {
        size_t pos;
        long long i = std::stoll(val, &pos);
        if (pos == val.size())
            return std::to_string(static_cast<int>(i));
    } catch (...) {}

    try {
        size_t pos;
        double d = std::stod(val, &pos);
        if (pos == val.size())
            return std::to_string(static_cast<float>(d));
    } catch (...) {}

    return val;
}

inline std::string rowKey(const Row& row) {
    auto sorted = row;
    std::sort(sorted.begin(), sorted.end(),
              [](const auto& x, const auto& y){ return x.first < y.first; });
    std::string key;
    for (auto& [col, val] : sorted)
        key += col + "=" + val + "|";
    return key;
}

// ── RowStream ─────────────────────────────────────────────────────────────
// A lazy, forward-only iterator over rows from a PostgreSQL query.
// Uses libpq's single-row mode: fetches one row at a time, never
// loads the full result into memory. This is the streaming object you wanted.
class RowStream {
public:
    // conn_str: PostgreSQL connection string
    //   e.g. "host=localhost dbname=mydb user=postgres password=secret"
    // query: SQL to execute
    //   e.g. "SELECT * FROM source_table ORDER BY id"
    //
    // ORDER BY is important: both sides should stream rows in the same
    // deterministic order for methods that depend on ordering.
    RowStream(const std::string& conn_str, const std::string& query, bool bad = false)
        : conn_(PQconnectdb(conn_str.c_str())), bad_(bad)
    {
        if (PQstatus(conn_) != CONNECTION_OK)
            throw std::runtime_error(PQerrorMessage(conn_));

        // Send query without waiting for result (async send).
        // PQsetSingleRowMode MUST be called after PQsendQuery and before
        // the first PQgetResult — calling it before PQsendQuery is a no-op.
        if (!PQsendQuery(conn_, query.c_str()))
            throw std::runtime_error(PQerrorMessage(conn_));

        // Single-row mode: libpq returns one row at a time from the server.
        // Without this, libpq buffers the entire result in memory first —
        // which defeats the purpose of streaming.
        if (!PQsetSingleRowMode(conn_))
            throw std::runtime_error(
                std::string("PQsetSingleRowMode failed: ") + PQerrorMessage(conn_));

        advance(); // prime: fetch the first row so we're ready
    }

    ~RowStream() {
        // Drain any remaining results to leave the connection in a clean state
        while (PGresult* r = PQgetResult(conn_)) PQclear(r);
        PQfinish(conn_);
    }

    // Is there a current row ready to read?
    bool valid() const { return current_ != nullptr; }

    // Get the current row.
    const Row& current() const { return row_; }

    // Move to the next row.
    void next() { advance(); }

    // Convenience: iterate with a callback. Cleaner than manual valid()/next().
    // Usage: stream.forEach([&](const Row& row) { ... });
    void forEach(std::function<void(const Row&)> fn) {
        while (valid()) {
            fn(current());
            next();
        }
    }

private:
    PGconn*   conn_    = nullptr;
    PGresult* current_ = nullptr;
    Row       row_;
    bool      bad_     = false;

    void advance() {
        if (current_) { PQclear(current_); current_ = nullptr; }

        PGresult* res = PQgetResult(conn_);
        if (!res) return; // no more results

        ExecStatusType status = PQresultStatus(res);

        if (status == PGRES_SINGLE_TUPLE) {
            // Parse this row into our Row type
            row_.clear();
            int ncols = PQnfields(res);
            for (int c = 0; c < ncols; c++) {
                row_.emplace_back(
                    PQfname(res, c),         // column name
                    PQgetvalue(res, 0, c)    // value as string (row 0, col c)
                );
            }
            if (bad_) {
                for (auto& [col, val] : row_) {
                    std::string c = corruptVal(val);
                    if (c != val) { val = c; break; }
                }
            }
            current_ = res; // keep alive until next advance()

        } else if (status == PGRES_TUPLES_OK) {
            // Final empty result after all single-row results — we're done
            PQclear(res);

        } else {
            PQclear(res);
            throw std::runtime_error(PQerrorMessage(conn_));
        }
    }

    // Non-copyable: each stream owns a live database connection
    RowStream(const RowStream&) = delete;
    RowStream& operator=(const RowStream&) = delete;
}; 