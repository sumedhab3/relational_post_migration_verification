// methods/certainsync/certainsync_source.cpp
//
// CertainSync OLS set-reconciliation — multi-round rateless IBF protocol.
//
// Each round the source sends `order` new IBF cells (one OLS iteration delta).
// The verifier accumulates diff cells (src - ver per iteration) and peels after
// each round.  On success a second phase resolves source-only symbols to their
// original row-key strings.  See certainsync_agents.hpp for the full protocol.

#include "agent.hpp"
#include "datasource.hpp"
#include "certainsync_agents.hpp"
#include "../../include/certainsync/certainsync.hpp"

#include "xxhash.h"

#include <cassert>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

// ── Symbol mapping ─────────────────────────────────────────────────────────
//
// Each row key is hashed to a 64-bit integer and reduced to [1, order²-1].
// That value is stored in a uint256_t (lo[0] only) and passed to OLSMapping.
// Two distinct keys that produce the same symbol are a "collision"; expected
// collision pairs among d differing rows ≈ d²/(2·order²).

static uint256_t keyToSymbol(const std::string& key, uint64_t order) {
    uint64_t h   = XXH64(key.data(), key.size(), 0);
    uint64_t sym = (h % (order * order - 1)) + 1; // in [1, order²-1]
    return uint256_t::from_u64(sym);
}

// ── Wire format ────────────────────────────────────────────────────────────
//
// Source → Verifier  (EXPANSION phase):
//   [1B: 0x00 phase tag]
//   [4B: iteration number (uint32_t LE)]
//   [4B: order (uint32_t LE)]
//   [order × 24B: cells]
//     each cell: [8B count (int64_t LE)][8B xor_sum.lo[0] (uint64_t LE)]
//                [8B hash_sum.lo[0] (uint64_t LE)]
//
// Source → Verifier  (KEY_RESOLUTION phase):
//   [1B: 0x10 phase tag]
//   [4B: num_keys (uint32_t LE)]
//   for each key: [4B: key_len (uint32_t LE)][key_len bytes]
//
// Verifier → Source  (need more):     [1B: 0x01]
// Verifier → Source  (query symbols): [1B: 0x02]
//   [4B: num_symbols (uint32_t LE)]
//   for each symbol: [8B: symbol value (uint64_t LE)]

static constexpr uint8_t TAG_EXPANSION      = 0x00;
static constexpr uint8_t TAG_KEY_RESOLUTION = 0x10;
static constexpr uint8_t FB_NEED_MORE       = 0x01;
static constexpr uint8_t FB_QUERY_SYMBOLS   = 0x02;

// ── Serialization helpers ──────────────────────────────────────────────────

static void writeU8(Message& buf, uint8_t v) {
    buf.push_back(std::byte(v));
}

static void writeU32(Message& buf, uint32_t v) {
    for (int i = 0; i < 4; i++)
        buf.push_back(std::byte((v >> (8 * i)) & 0xFF));
}

static void writeI64(Message& buf, int64_t v) {
    uint64_t u = static_cast<uint64_t>(v);
    for (int i = 0; i < 8; i++)
        buf.push_back(std::byte((u >> (8 * i)) & 0xFF));
}

static void writeU64(Message& buf, uint64_t v) {
    for (int i = 0; i < 8; i++)
        buf.push_back(std::byte((v >> (8 * i)) & 0xFF));
}

static uint32_t readU32(const Message& buf, size_t& pos) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++)
        v |= static_cast<uint32_t>(buf[pos++]) << (8 * i);
    return v;
}

static int64_t readI64(const Message& buf, size_t& pos) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++)
        v |= static_cast<uint64_t>(buf[pos++]) << (8 * i);
    return static_cast<int64_t>(v);
}

static uint64_t readU64(const Message& buf, size_t& pos) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++)
        v |= static_cast<uint64_t>(buf[pos++]) << (8 * i);
    return v;
}

// ── Peeling (custom, outside InvertibleBloomFilter) ────────────────────────
//
// Mirrors InvertibleBloomFilter::decode() but operates on a plain
// vector<IBFCell> with externally-supplied hasher and OLS mapping.

struct PeelResult {
    std::vector<uint256_t> b_without_a; // src-only symbols (count > 0)
    std::vector<uint256_t> a_without_b; // ver-only symbols (count < 0)
    bool ok = false;
};

static PeelResult peel(
    std::vector<IBFCell>  cells, // by value — modified in place
    uint64_t              total_iterations,
    uint64_t              order,
    const OLSMapping&     mapping,
    const XXHash64Hash&   hasher)
{
    PeelResult result;
    std::vector<uint64_t> pure_list;

    for (;;) {
        if (pure_list.empty()) {
            for (uint64_t j = 0; j < cells.size(); ++j)
                if (cells[j].is_pure(hasher))
                    pure_list.push_back(j);
            if (pure_list.empty()) break;
            continue;
        }

        uint64_t j = pure_list.back();
        pure_list.pop_back();
        if (!cells[j].is_pure(hasher)) continue;

        uint256_t sym = cells[j].get_xor_sum();
        if (cells[j].count > 0)
            result.b_without_a.push_back(sym);
        else
            result.a_without_b.push_back(sym);

        uint64_t offset = 0;
        for (uint64_t i = 1; i <= total_iterations; ++i) {
            uint64_t ci = offset + mapping.map_symbol(sym, i);
            if (ci != j)
                cells[ci].subtract(cells[j]);
            offset += order;
        }
        cells[j].subtract(cells[j]); // clear self
    }

    for (const auto& c : cells)
        if (!c.is_zero()) { result.ok = false; return result; }
    result.ok = true;
    return result;
}

// ── Source ─────────────────────────────────────────────────────────────────

CertainSyncOLSSource::CertainSyncOLSSource(uint64_t order, uint64_t maxIter)
    : order_(order),
      maxIter_(maxIter),
      ibf_(uint256_t::from_u64(order * order),
           std::make_shared<OLSMapping>(order)) {}

void CertainSyncOLSSource::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        std::string key = rowKey(row);
        uint256_t   sym = keyToSymbol(key, order_);
        uint64_t    sv  = sym.to_uint64();
        symbols_.push_back(sym);
        symToKey_.emplace(sv, std::move(key));
    });
    // Prime the IBF for the first round.
    ibf_.add_symbols(symbols_);
    iteration_ = 1;
}

Message CertainSyncOLSSource::nextMessage() {
    if (phase_ == CSPhase::KEY_RESOLUTION) {
        done_ = true;
        return keyReply_;
    }

    // Serialize the cells for the current iteration (last `order_` cells).
    const auto& cells  = ibf_.get_cells();
    uint64_t    size   = ibf_.get_size();
    uint64_t    offset = size - order_; // start of current iteration's cells

    Message msg;
    writeU8(msg,  TAG_EXPANSION);
    writeU32(msg, static_cast<uint32_t>(iteration_));
    writeU32(msg, static_cast<uint32_t>(order_));
    for (uint64_t j = 0; j < order_; ++j) {
        const IBFCell& c = cells[offset + j];
        writeI64(msg, c.count);
        writeU64(msg, c.xor_sum.lo[0]);
        writeU64(msg, c.hash_sum.lo[0]);
    }
    return msg;
}

void CertainSyncOLSSource::handleResponse(const Message& feedback) {
    if (feedback.empty()) return;

    uint8_t tag = static_cast<uint8_t>(feedback[0]);

    if (tag == FB_NEED_MORE) {
        if (iteration_ >= maxIter_) {
            done_ = true;
            return;
        }
        ibf_.add_symbols(symbols_);
        ++iteration_;
        return;
    }

    if (tag == FB_QUERY_SYMBOLS) {
        // Verifier decoded the IBF and needs key strings for source-only symbols.
        size_t pos = 1;
        uint32_t n = readU32(feedback, pos);

        keyReply_.clear();
        writeU8(keyReply_,  TAG_KEY_RESOLUTION);
        writeU32(keyReply_, n);
        for (uint32_t i = 0; i < n; ++i) {
            uint64_t sv  = readU64(feedback, pos);
            auto     it  = symToKey_.find(sv);
            std::string key = (it != symToKey_.end()) ? it->second : "";
            writeU32(keyReply_, static_cast<uint32_t>(key.size()));
            for (char c : key)
                keyReply_.push_back(std::byte(static_cast<uint8_t>(c)));
        }
        phase_ = CSPhase::KEY_RESOLUTION;
        // done_ is set after nextMessage() sends keyReply_
    }
}

bool CertainSyncOLSSource::done() const { return done_; }

// ── Verifier ────────────────────────────────────────────────────────────────

CertainSyncOLSVerifier::CertainSyncOLSVerifier(uint64_t order, uint64_t maxIter)
    : order_(order), maxIter_(maxIter), mapping_(order) {}

void CertainSyncOLSVerifier::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        std::string key = rowKey(row);
        uint256_t   sym = keyToSymbol(key, order_);
        uint64_t    sv  = sym.to_uint64();
        symbols_.push_back(sym);
        symToKey_.emplace(sv, std::move(key));
    });
}

std::optional<Message> CertainSyncOLSVerifier::process(const Message& msg) {
    if (msg.empty()) return std::nullopt;
    uint8_t tag = static_cast<uint8_t>(msg[0]);

    // ── Phase 2: receive key strings from source ───────────────────────────
    if (tag == TAG_KEY_RESOLUTION) {
        size_t pos = 1;
        uint32_t n = readU32(msg, pos);
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t klen = readU32(msg, pos);
            std::string key(reinterpret_cast<const char*>(&msg[pos]), klen);
            pos += klen;
            if (!key.empty())
                differences_.push_back(std::move(key));
        }
        done_ = true;
        return std::nullopt;
    }

    // ── Phase 1: receive IBF delta from source ─────────────────────────────
    if (tag != TAG_EXPANSION)
        throw std::runtime_error("CertainSyncOLS: unexpected message tag");

    size_t pos = 1;
    uint32_t iter  = readU32(msg, pos);
    uint32_t order = readU32(msg, pos);
    if (order != static_cast<uint32_t>(order_))
        throw std::runtime_error("CertainSyncOLS: order mismatch");
    iteration_ = iter;

    // Deserialize source delta into the end of diffCells_.
    uint64_t base = diffCells_.size();
    diffCells_.resize(base + order_);
    for (uint64_t j = 0; j < order_; ++j) {
        IBFCell& c  = diffCells_[base + j];
        c.count     = readI64(msg, pos);
        c.xor_sum   = uint256_t::from_u64(readU64(msg, pos));
        c.hash_sum  = uint256_t::from_u64(readU64(msg, pos));
    }

    // Build verifier's delta for this iteration and subtract it.
    std::vector<IBFCell> verDelta(order_);
    for (const auto& sym : symbols_) {
        uint64_t ci = mapping_.map_symbol(sym, iteration_);
        verDelta[ci].insert(sym, hasher_);
    }
    for (uint64_t j = 0; j < order_; ++j)
        diffCells_[base + j].subtract(verDelta[j]);

    // Attempt to peel the accumulated diff (on a copy).
    PeelResult pr = peel(diffCells_, iteration_, order_, mapping_, hasher_);

    if (pr.ok) {
        // Collect verifier-only keys (a_without_b) from local map.
        for (const auto& sym : pr.a_without_b) {
            uint64_t sv = sym.to_uint64();
            auto     it = symToKey_.find(sv);
            if (it != symToKey_.end())
                differences_.push_back(it->second);
        }

        if (pr.b_without_a.empty()) {
            // No source-only keys to resolve — we are done.
            done_ = true;
            return std::nullopt;
        }

        // Ask source to resolve the source-only symbols.
        phase_ = CSPhase::KEY_RESOLUTION;
        Message query;
        writeU8(query,  FB_QUERY_SYMBOLS);
        writeU32(query, static_cast<uint32_t>(pr.b_without_a.size()));
        for (const auto& sym : pr.b_without_a)
            writeU64(query, sym.to_uint64());
        return query;
    }

    if (iteration_ >= maxIter_) {
        std::cerr << "[CertainSync-OLS] Peeling failed after " << iteration_
                  << " iterations. Decoded " << differences_.size()
                  << " of the differing keys so far.\n";
        differences_.emplace_back("__CS_OLS_PEELING_FAILED__");
        done_ = true;
        return std::nullopt;
    }

    // Request the next iteration.
    return Message{std::byte(FB_NEED_MORE)};
}

bool CertainSyncOLSVerifier::done() const { return done_; }

ReconciliationResult CertainSyncOLSVerifier::result() const {
    return {differences_};
}
