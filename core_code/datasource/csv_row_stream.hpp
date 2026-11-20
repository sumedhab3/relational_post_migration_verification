// datasource/csv_row_stream.hpp
#pragma once
#include <fstream>
#include <stdexcept>
#include "row.hpp"
#include "row_stream.hpp"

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
        for (auto& col : columns_) col = lowercaseColumn(col);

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
