// datasource/row_stream.hpp
#pragma once
#include <functional>
#include "row.hpp"

// ── IRowStream ───────────────────────────────────────────────────────────
// Backend-agnostic, lazy, forward-only iterator over rows.
// Every concrete data source (Postgres, MySQL, CSV, ...) implements this
// interface so methods can consume rows without knowing where they came
// from — see make_row_stream.hpp for how a DbConfig picks a backend.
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
