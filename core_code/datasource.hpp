// datasource.hpp
#pragma once
#include <algorithm>
#include <ctime>
#include <string>
#include <vector>
#include <functional>
#include <stdexcept>
#include <memory>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <libpq-fe.h>   // PostgreSQL C client library
#ifdef PMDIV_HAVE_MYSQL
#include <mysql.h>   // MySQL C client library (path added via MYSQL_INCLUDE_DIR in CMakeLists.txt)
#endif

// A single database row: column name → value (as string).
// Using strings keeps things simple and type-agnostic across methods.
// If a method needs typed columns (int, float), it parses from string itself.
using Row = std::vector<std::pair<std::string, std::string>>;

// Which backend a DbConfig's connStr/query should be interpreted for.
// See makeRowStream() at the bottom of this file.
enum class SourceKind { Postgres, MySQL, Csv };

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

// Applies the same "corrupt one column of this row" logic every backend
// uses to simulate migration errors when bad=true. Shared so PostgresRowStream,
// MySQLRowStream and CsvRowStream stay in sync.
inline void maybeCorrupt(Row& row, bool bad) {
    if (!bad) return;
    for (auto& [col, val] : row) {
        std::string c = corruptVal(val);
        if (c != val) { val = c; break; }
    }
}

// ── IRowStream ───────────────────────────────────────────────────────────
// Backend-agnostic, lazy, forward-only iterator over rows.
// Every concrete data source (Postgres, MySQL, CSV, ...) implements this
// interface so methods can consume rows without knowing where they came
// from — see makeRowStream() below for how a DbConfig picks a backend.
class IRowStream {
public:
    virtual ~IRowStream() = default;

    // Is there a current row ready to read?
    virtual bool valid() const = 0;

    // Get the current row.
    virtual const Row& current() const = 0;

    // Move to the next row.
    virtual void next() = 0;

    // Convenience: iterate with a callback. Cleaner than manual valid()/next().
    // Usage: stream->forEach([&](const Row& row) { ... });
    void forEach(const std::function<void(const Row&)>& fn) {
        while (valid()) {
            fn(current());
            next();
        }
    }

protected:
    IRowStream() = default;

private:
    // Non-copyable: each stream owns a live connection/file handle.
    IRowStream(const IRowStream&) = delete;
    IRowStream& operator=(const IRowStream&) = delete;
};

// ── PostgresRowStream ────────────────────────────────────────────────────
// Uses libpq's single-row mode: fetches one row at a time, never
// loads the full result into memory.
class PostgresRowStream : public IRowStream {
public:
    // conn_str: PostgreSQL connection string
    //   e.g. "host=localhost dbname=mydb user=postgres password=secret"
    // query: SQL to execute
    //   e.g. "SELECT * FROM source_table ORDER BY id"
    //
    // ORDER BY is important: both sides should stream rows in the same
    // deterministic order for methods that depend on ordering.
    PostgresRowStream(const std::string& conn_str, const std::string& query, bool bad = false)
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

    ~PostgresRowStream() override {
        // Drain any remaining results to leave the connection in a clean state
        while (PGresult* r = PQgetResult(conn_)) PQclear(r);
        PQfinish(conn_);
    }

    bool valid() const override { return current_ != nullptr; }
    const Row& current() const override { return row_; }
    void next() override { advance(); }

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
            maybeCorrupt(row_, bad_);
            current_ = res; // keep alive until next advance()

        } else if (status == PGRES_TUPLES_OK) {
            // Final empty result after all single-row results — we're done
            PQclear(res);

        } else {
            PQclear(res);
            throw std::runtime_error(PQerrorMessage(conn_));
        }
    }
};

#ifdef PMDIV_HAVE_MYSQL
// ── MySQLRowStream ───────────────────────────────────────────────────────
// Uses mysql_use_result(), which — like libpq's single-row mode — pulls
// one row at a time from the server instead of buffering the whole result
// set client-side (which is what mysql_store_result() would do).
class MySQLRowStream : public IRowStream {
public:
    // conn_str uses the same "key=value" convention as PostgresRowStream for
    // consistency, e.g. "host=localhost dbname=mydb user=root password=secret port=3306"
    // ("db=" is also accepted as a synonym for "dbname="). Values may not
    // contain whitespace — this is a minimal parser, not full libpq conninfo syntax.
    MySQLRowStream(const std::string& conn_str, const std::string& query, bool bad = false)
        : bad_(bad)
    {
        conn_ = mysql_init(nullptr);
        if (!conn_) throw std::runtime_error("MySQLRowStream: mysql_init failed");

        auto params = parseParams(conn_str);
        unsigned int port = params.count("port") ? std::stoul(params["port"]) : 0;
        const char* dbname = params.count("dbname") ? params["dbname"].c_str()
                           : params.count("db")     ? params["db"].c_str()
                                                     : nullptr;

        if (!mysql_real_connect(conn_,
                params.count("host")     ? params["host"].c_str()     : nullptr,
                params.count("user")     ? params["user"].c_str()     : nullptr,
                params.count("password") ? params["password"].c_str() : nullptr,
                dbname, port, nullptr, 0))
        {
            std::string err = mysql_error(conn_);
            mysql_close(conn_);
            throw std::runtime_error("MySQLRowStream: connect failed: " + err);
        }

        if (mysql_query(conn_, query.c_str()) != 0) {
            std::string err = mysql_error(conn_);
            mysql_close(conn_);
            throw std::runtime_error("MySQLRowStream: query failed: " + err);
        }

        result_ = mysql_use_result(conn_);
        if (!result_) {
            std::string err = mysql_error(conn_);
            mysql_close(conn_);
            throw std::runtime_error("MySQLRowStream: mysql_use_result failed: " + err);
        }

        unsigned int nfields = mysql_num_fields(result_);
        MYSQL_FIELD* fields = mysql_fetch_fields(result_);
        columns_.reserve(nfields);
        for (unsigned int i = 0; i < nfields; i++) columns_.emplace_back(fields[i].name);

        advance(); // prime: fetch the first row so we're ready
    }

    ~MySQLRowStream() override {
        if (result_) mysql_free_result(result_);
        if (conn_) mysql_close(conn_);
    }

    bool valid() const override { return valid_; }
    const Row& current() const override { return row_; }
    void next() override { advance(); }

private:
    MYSQL*      conn_   = nullptr;
    MYSQL_RES*  result_ = nullptr;
    std::vector<std::string> columns_;
    Row  row_;
    bool valid_ = false;
    bool bad_   = false;

    void advance() {
        MYSQL_ROW mrow = mysql_fetch_row(result_);
        if (!mrow) { valid_ = false; return; }

        unsigned long* lengths = mysql_fetch_lengths(result_);
        row_.clear();
        for (unsigned int i = 0; i < columns_.size(); i++) {
            // NULL columns become "", matching PostgresRowStream's PQgetvalue behavior.
            row_.emplace_back(columns_[i],
                mrow[i] ? std::string(mrow[i], lengths[i]) : std::string());
        }
        maybeCorrupt(row_, bad_);
        valid_ = true;
    }

    static std::unordered_map<std::string, std::string> parseParams(const std::string& s) {
        std::unordered_map<std::string, std::string> out;
        std::istringstream iss(s);
        std::string tok;
        while (iss >> tok) {
            auto eq = tok.find('=');
            if (eq == std::string::npos) continue;
            out[tok.substr(0, eq)] = tok.substr(eq + 1);
        }
        return out;
    }
};
#endif // PMDIV_HAVE_MYSQL

// ── CsvRowStream ─────────────────────────────────────────────────────────
// Streams rows from a flat CSV file, one line at a time. Column names come
// from the file's header row (first line). Query strings don't apply here —
// a CSV file has no query engine, so DbConfig::query is ignored for this kind.
class CsvRowStream : public IRowStream {
public:
    // path: filesystem path to a CSV file whose first line is a header row.
    explicit CsvRowStream(const std::string& path, bool bad = false)
        : bad_(bad)
    {
        file_.open(path);
        if (!file_.is_open())
            throw std::runtime_error("CsvRowStream: could not open file: " + path);

        std::string headerLine;
        if (!std::getline(file_, headerLine))
            throw std::runtime_error("CsvRowStream: file is empty: " + path);
        columns_ = splitLine(headerLine);

        advance(); // prime: fetch the first row so we're ready
    }

    bool valid() const override { return valid_; }
    const Row& current() const override { return row_; }
    void next() override { advance(); }

private:
    std::ifstream file_;
    std::vector<std::string> columns_;
    Row  row_;
    bool valid_ = false;
    bool bad_   = false;

    void advance() {
        std::string line;
        if (!std::getline(file_, line)) { valid_ = false; return; }

        auto values = splitLine(line);
        row_.clear();
        for (size_t i = 0; i < columns_.size(); i++)
            row_.emplace_back(columns_[i], i < values.size() ? values[i] : "");

        maybeCorrupt(row_, bad_);
        valid_ = true;
    }

    // Minimal RFC4180-style line splitter: handles double-quoted fields,
    // embedded commas inside quotes, and "" as an escaped quote.
    static std::vector<std::string> splitLine(const std::string& line) {
        std::vector<std::string> fields;
        std::string field;
        bool inQuotes = false;
        for (size_t i = 0; i < line.size(); i++) {
            char c = line[i];
            if (inQuotes) {
                if (c == '"') {
                    if (i + 1 < line.size() && line[i + 1] == '"') { field += '"'; i++; }
                    else inQuotes = false;
                } else {
                    field += c;
                }
            } else {
                if (c == '"') inQuotes = true;
                else if (c == ',') { fields.push_back(field); field.clear(); }
                else field += c;
            }
        }
        fields.push_back(field);
        return fields;
    }
};

// ── makeRowStream ────────────────────────────────────────────────────────
// Picks the concrete IRowStream implementation for a DbConfig based on its
// `kind`. This is the one place that needs to know about every backend —
// callers just get an IRowStream and never see Postgres/MySQL/Csv again.
inline std::unique_ptr<IRowStream> makeRowStream(
    const std::string& connStr, const std::string& query, bool bad, SourceKind kind)
{
    switch (kind) {
        case SourceKind::Postgres:
            return std::make_unique<PostgresRowStream>(connStr, query, bad);
        case SourceKind::Csv:
            return std::make_unique<CsvRowStream>(connStr, bad);
        case SourceKind::MySQL:
#ifdef PMDIV_HAVE_MYSQL
            return std::make_unique<MySQLRowStream>(connStr, query, bad);
#else
            throw std::runtime_error(
                "MySQL datasource requested but this build has no MySQL support "
                "(libmysqlclient not found at configure time — install "
                "libmysqlclient-dev and re-run cmake)");
#endif
    }
    throw std::runtime_error("makeRowStream: unknown SourceKind");
}
