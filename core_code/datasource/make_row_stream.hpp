// datasource/make_row_stream.hpp
#pragma once
#include <memory>
#include <stdexcept>
#include "row.hpp"
#include "row_stream.hpp"
#include "postgres_row_stream.hpp"
#include "mysql_row_stream.hpp"
#include "csv_row_stream.hpp"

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
