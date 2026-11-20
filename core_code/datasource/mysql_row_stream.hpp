// datasource/mysql_row_stream.hpp
#pragma once
#ifdef PMDIV_HAVE_MYSQL
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <mysql.h>   // MySQL C client library (path added via MYSQL_INCLUDE_DIR in CMakeLists.txt)
#include "row.hpp"
#include "row_stream.hpp"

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
        for (unsigned int i = 0; i < nfields; i++) columns_.emplace_back(lowercaseColumn(fields[i].name));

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
