// methods/iblt/iblt_source.cpp
//
// Invertible Bloom Lookup Table (IBLT) set-reconciliation method.
// Based on: Eppstein, Goodrich, Uyeda & Varghese, "What's the Difference?
// Efficient Set Reconciliation without Prior Context", SIGCOMM 2011.
//
// Protocol (one-shot):
//   1. Source builds an IBLT over its row keys and sends it.
//   2. Verifier builds its own IBLT, subtracts (source − verifier), then
//      peels until either the whole difference is decoded or no more pure
//      cells remain (failure).  On failure the sentinel string
//      "__IBLT_PEELING_FAILED__" is appended to the reported keys.

#include "agent.hpp"
#include "datasource.hpp"
#include "iblt_agents.hpp"

#include <array>
#include <cassert>
#include <cstring>
#include <iostream>
#include <queue>
#include <stdexcept>
#include <vector>

// ── Constants ─────────────────────────────────────────────────────────────

// Maximum byte length of a rowKey() string we can store in a cell.
// Increase if your schema produces very long row keys.
static constexpr size_t MAX_KEY_BYTES = 512;

// Seeds for up to 8 independent cell-index hash functions (CELL_SEEDS[i]).
static constexpr uint64_t CELL_SEEDS[8] = {
    0x9e3779b97f4a7c15ULL, 0x6c62272e07bb0142ULL,
    0x94d049bb133111ebULL, 0xbf58476d1ce4e5b9ULL,
    0x517cc1b727220a95ULL, 0x1b03738712fad5c9ULL,
    0xc4ceb9fe1a85ec53ULL, 0xff51afd7ed558ccdULL,
};

// Separate seed used only for the purity-verification hash stored in hashSum.
// Must differ from every entry in CELL_SEEDS so the two roles stay independent.
static constexpr uint64_t PURE_SEED = 0x6b43b8bf37424b8eULL;

// ── Hash function ─────────────────────────────────────────────────────────

// FNV-1a 64-bit with an explicit starting seed.
static uint64_t fnv1a64(const uint8_t* data, size_t len, uint64_t seed) {
    uint64_t h = seed ^ 14695981039346656037ULL;
    for (size_t i = 0; i < len; i++) {
        h ^= data[i];
        h *= 1099511628211ULL;
    }
    return h;
}

// ── IBLT internals ────────────────────────────────────────────────────────

using KeyArray = std::array<uint8_t, MAX_KEY_BYTES>;

struct Cell {
    int32_t  count   = 0;
    KeyArray keySum  = {};   // XOR of zero-padded keys mapped here
    uint64_t hashSum = 0;    // XOR of fnv1a64(zero-padded-key, PURE_SEED) for verification
};

// Zero-pad a string to MAX_KEY_BYTES.
static KeyArray toPadded(const std::string& s) {
    KeyArray a = {};
    std::memcpy(a.data(), s.data(), std::min(s.size(), MAX_KEY_BYTES));
    return a;
}

// Strip trailing zero bytes to recover the original string.
// Safe for rowKey() output because "col=val|..." strings never end with '\0'.
static std::string fromPadded(const KeyArray& a) {
    size_t len = MAX_KEY_BYTES;
    while (len > 0 && a[len - 1] == 0) --len;
    return {reinterpret_cast<const char*>(a.data()), len};
}

// A cell is pure iff it holds exactly one key (count = ±1) and the stored
// hashSum matches the hash of keySum, confirming keySum is a real key.
static bool isPure(const Cell& c) {
    if (c.count != 1 && c.count != -1) return false;
    return c.hashSum == fnv1a64(c.keySum.data(), MAX_KEY_BYTES, PURE_SEED);
}

// ── IBLT class ────────────────────────────────────────────────────────────

class IBLT {
public:
    struct ListResult {
        std::vector<std::string> onlyInFirst;   // count = +1: in source, not verifier
        std::vector<std::string> onlyInSecond;  // count = −1: in verifier, not source
        bool complete = false;                  // true iff all cells drained to zero
    };

    IBLT(size_t numCells, int numHashes)
        : n_(numCells), k_(numHashes), cells_(numCells) {
        assert(numHashes >= 1 && numHashes <= 8);
    }

    void insert(const std::string& key) { apply(toPadded(key), +1); }

    // Compute this = this − other  (cell-wise, as in §3.2 of the paper).
    void subtract(const IBLT& other) {
        assert(n_ == other.n_);
        for (size_t i = 0; i < n_; i++) {
            cells_[i].count   -= other.cells_[i].count;
            cells_[i].hashSum ^= other.cells_[i].hashSum;
            for (size_t b = 0; b < MAX_KEY_BYTES; b++)
                cells_[i].keySum[b] ^= other.cells_[i].keySum[b];
        }
    }

    // Peel the IBLT (modifies cells_ in place).
    ListResult list() {
        ListResult res;

        std::queue<size_t> q;
        for (size_t i = 0; i < n_; i++)
            if (isPure(cells_[i])) q.push(i);

        while (!q.empty()) {
            size_t idx = q.front(); q.pop();
            if (!isPure(cells_[idx])) continue;  // stale queue entry

            int32_t  cnt = cells_[idx].count;
            KeyArray pad = cells_[idx].keySum;
            std::string key = fromPadded(pad);

            if (cnt == 1) res.onlyInFirst.push_back(key);
            else          res.onlyInSecond.push_back(key);

            // Remove this key from every cell it hashes to.
            apply(pad, -cnt);

            // Newly exposed pure cells may now be peelable.
            for (size_t i : cellIndices(pad))
                if (isPure(cells_[i])) q.push(i);
        }

        res.complete = true;
        for (size_t i = 0; i < n_; i++)
            if (cells_[i].count != 0) { res.complete = false; break; }

        return res;
    }

    // ── Serialization ──────────────────────────────────────────────────
    //
    // Wire format (all integers little-endian):
    //   [4B numCells][4B numHashes]
    //   For each cell: [4B count][MAX_KEY_BYTES keySum][8B hashSum]

    std::vector<std::byte> serialize() const {
        std::vector<std::byte> buf;
        buf.reserve(8 + n_ * (4 + MAX_KEY_BYTES + 8));

        auto w32 = [&](uint32_t v) {
            for (int i = 0; i < 4; i++)
                buf.push_back(std::byte((v >> (8*i)) & 0xFF));
        };
        auto w64 = [&](uint64_t v) {
            for (int i = 0; i < 8; i++)
                buf.push_back(std::byte((v >> (8*i)) & 0xFF));
        };

        w32(static_cast<uint32_t>(n_));
        w32(static_cast<uint32_t>(k_));
        for (const auto& c : cells_) {
            w32(static_cast<uint32_t>(c.count));  // int32 reinterpreted as uint32
            for (uint8_t b : c.keySum) buf.push_back(std::byte(b));
            w64(c.hashSum);
        }
        return buf;
    }

    static IBLT deserialize(const std::vector<std::byte>& buf) {
        // Validate the header is present before reading n and k.
        if (buf.size() < 8)
            throw std::runtime_error("IBLT deserialize: message too short for header");

        size_t pos = 0;
        auto r32 = [&]() -> uint32_t {
            uint32_t v = 0;
            for (int i = 0; i < 4; i++)
                v |= (static_cast<uint32_t>(buf[pos++]) << (8*i));
            return v;
        };
        auto r64 = [&]() -> uint64_t {
            uint64_t v = 0;
            for (int i = 0; i < 8; i++)
                v |= (static_cast<uint64_t>(buf[pos++]) << (8*i));
            return v;
        };

        uint32_t n = r32(), k = r32();

        // Each cell occupies 4 (count) + MAX_KEY_BYTES (keySum) + 8 (hashSum) bytes.
        static constexpr size_t CELL_BYTES = 4 + MAX_KEY_BYTES + 8;
        size_t expected = 8 + static_cast<size_t>(n) * CELL_BYTES;
        if (buf.size() != expected)
            throw std::runtime_error(
                "IBLT deserialize: expected " + std::to_string(expected) +
                " bytes, got " + std::to_string(buf.size()));

        IBLT iblt(n, static_cast<int>(k));
        for (auto& c : iblt.cells_) {
            c.count = static_cast<int32_t>(r32());
            for (auto& b : c.keySum) b = static_cast<uint8_t>(buf[pos++]);
            c.hashSum = r64();
        }
        return iblt;
    }

private:
    size_t            n_;
    int               k_;
    std::vector<Cell> cells_;

    // Returns the (deduplicated) set of cell indices that key hashes to.
    // Deduplication prevents double-applying a key when two hash functions
    // collide on the same cell index.
    std::vector<size_t> cellIndices(const KeyArray& pad) const {
        std::vector<size_t> result;
        result.reserve(k_);
        for (int i = 0; i < k_; i++) {
            size_t idx = fnv1a64(pad.data(), MAX_KEY_BYTES, CELL_SEEDS[i]) % n_;
            bool dup = false;
            for (size_t e : result) if (e == idx) { dup = true; break; }
            if (!dup) result.push_back(idx);
        }
        return result;
    }

    // XOR-in (delta=+1) or XOR-out (delta=−1) a zero-padded key.
    void apply(const KeyArray& pad, int32_t delta) {
        uint64_t h = fnv1a64(pad.data(), MAX_KEY_BYTES, PURE_SEED);
        for (size_t idx : cellIndices(pad)) {
            cells_[idx].count   += delta;
            cells_[idx].hashSum ^= h;
            for (size_t b = 0; b < MAX_KEY_BYTES; b++)
                cells_[idx].keySum[b] ^= pad[b];
        }
    }
};

// ── Source ────────────────────────────────────────────────────────────────

IBLTSource::IBLTSource(size_t numCells, int numHashes)
    : numCells_(numCells), numHashes_(numHashes) {}

void IBLTSource::init(const DbConfig& cfg) {
    IBLT iblt(numCells_, numHashes_);
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) { iblt.insert(rowKey(row)); });
    msg_ = iblt.serialize();
}

Message IBLTSource::nextMessage() {
    done_ = true;
    return msg_;
}

bool IBLTSource::done() const { return done_; }

// ── Verifier ──────────────────────────────────────────────────────────────

IBLTVerifier::IBLTVerifier(size_t numCells, int numHashes)
    : numCells_(numCells), numHashes_(numHashes) {}

void IBLTVerifier::init(const DbConfig& cfg) {
    IBLT iblt(numCells_, numHashes_);
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) { iblt.insert(rowKey(row)); });
    localIBLT_ = iblt.serialize();
}

std::optional<Message> IBLTVerifier::process(const Message& msg) {
    IBLT srcIBLT = IBLT::deserialize(msg);
    IBLT verIBLT = IBLT::deserialize(localIBLT_);

    // src − ver: cells with count=+1 hold keys only in source;
    //            cells with count=−1 hold keys only in verifier.
    srcIBLT.subtract(verIBLT);
    auto lr = srcIBLT.list();

    for (auto& k : lr.onlyInFirst)  differences_.push_back(std::move(k));
    for (auto& k : lr.onlyInSecond) differences_.push_back(std::move(k));

    if (!lr.complete) {
        std::cerr << "[IBLT] Peeling failed: decoded " << differences_.size()
                  << " differing keys; some cells remain non-decodable.\n"
                  << "       Increase numCells (current=" << numCells_
                  << ") to handle a larger difference set.\n";
        differences_.emplace_back("__IBLT_PEELING_FAILED__");
    }

    done_ = true;
    return std::nullopt;
}

bool IBLTVerifier::done() const { return done_; }

ReconciliationResult IBLTVerifier::result() const { return {differences_}; }
