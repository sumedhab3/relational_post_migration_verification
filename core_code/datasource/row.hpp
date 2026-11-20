// datasource/row.hpp
#pragma once
#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

// A single database row: column name → value (as string).
// Using strings keeps things simple and type-agnostic across methods.
// If a method needs typed columns (int, float), it parses from string itself.
using Row = std::vector<std::pair<std::string, std::string>>;

// Which backend a DbConfig's connStr/query should be interpreted for.
// See makeRowStream() in datasource/make_row_stream.hpp.
enum class SourceKind { Postgres, MySQL, Csv };

// Every backend passes column names through this before storing them in a
// Row, so names compare equal across sources regardless of how each engine
// (or a CSV header) cases identifiers — e.g. Postgres folds unquoted names to
// lowercase while MySQL preserves the case written in the query/schema.
inline std::string lowercaseColumn(std::string name) {
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char ch){ return static_cast<char>(std::tolower(ch)); });
    return name;
}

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

// Like rowKey(), but restricted to the given columns (e.g. DbConfig::pkCols)
// instead of every column in the row. Used where a row needs to be
// identified or bucketed by its primary key alone, independent of the
// values of its other columns — the result is unaffected by non-key column
// changes, unlike rowKey().  Columns are looked up by name so the source and
// verifier queries can list columns in different orders and still agree.
// pkCols are lowercased before lookup to match the lowercased Row names.
inline std::string pkKey(const Row& row, const std::vector<std::string>& pkCols) {
    std::string key;
    for (const auto& pk : pkCols) {
        const std::string col = lowercaseColumn(pk);
        for (const auto& [c, val] : row) {
            if (c == col) { key += c + "=" + val + "|"; break; }
        }
    }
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
