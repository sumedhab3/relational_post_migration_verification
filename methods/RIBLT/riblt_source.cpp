// methods/RIBLT/riblt_source.cpp
//
// Rateless IBLT (RIBLT) set-reconciliation — multi-round streaming protocol.
//
// Each round the source sends chunkSize new coded symbols (delta).  The
// verifier expands its live difference RIBLT (which holds all local keys
// negated in its internal queue), XORs in the source delta, then peels in
// place.  Decoded symbols are re-enqueued negated for future rounds, so no
// copy of the table is needed.  Rounds continue until peeling succeeds or
// the total symbol count reaches maxSymbols.

#include "agent.hpp"
#include "datasource.hpp"
#include "riblt_agents.hpp"

#include <riblt/RIBLT.h>

#include <cstring>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

// ── Serialization ─────────────────────────────────────────────────────────
//
// Wire format (source → verifier, one delta per round):
//   [4B num_symbols]
//   For each CodedSymbol:
//     [8B hash.h][8B count (int64_t LE)][4B val_size][val_size bytes val]
//
// Verifier → source feedback: single byte 0x01 ("send more").

static void writeU32(Message& buf, uint32_t v) {
    for (int i = 0; i < 4; i++)
        buf.push_back(std::byte((v >> (8*i)) & 0xFF));
}

static void writeI64(Message& buf, int64_t v) {
    uint64_t u = static_cast<uint64_t>(v);
    for (int i = 0; i < 8; i++)
        buf.push_back(std::byte((u >> (8*i)) & 0xFF));
}

static uint32_t readU32(const Message& buf, size_t& pos) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++)
        v |= static_cast<uint32_t>(buf[pos++]) << (8*i);
    return v;
}

static int64_t readI64(const Message& buf, size_t& pos) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++)
        v |= static_cast<uint64_t>(buf[pos++]) << (8*i);
    return static_cast<int64_t>(v);
}

static Message serializeSymbols(const std::vector<riblet::CodedSymbol>& syms,
                                 size_t from, size_t to) {
    // Pre-compute exact wire size: 4B header + per symbol (8B hash + 8B count + 4B val_size + val bytes)
    size_t cap = 4;
    for (size_t i = from; i < to; i++) cap += 20 + syms[i].val.size();
    Message buf;
    buf.reserve(cap);
    writeU32(buf, static_cast<uint32_t>(to - from));
    for (size_t i = from; i < to; i++) {
        const auto& s = syms[i];
        const auto* hp = reinterpret_cast<const std::byte*>(s.hash.h);
        buf.insert(buf.end(), hp, hp + sizeof(s.hash.h));
        writeI64(buf, s.count);
        writeU32(buf, static_cast<uint32_t>(s.val.size()));
        const auto* vp = reinterpret_cast<const std::byte*>(s.val.data());
        buf.insert(buf.end(), vp, vp + s.val.size());
    }
    return buf;
}

static std::vector<riblet::CodedSymbol> deserializeSymbols(const Message& msg) {
    if (msg.size() < 4) throw std::runtime_error("RIBLT deserialize: message too short");
    size_t pos = 0;
    uint32_t n = readU32(msg, pos);
    std::vector<riblet::CodedSymbol> syms(n);
    for (auto& s : syms) {
        if (pos + 8 + 8 + 4 > msg.size())
            throw std::runtime_error("RIBLT deserialize: truncated symbol header");
        std::memcpy(s.hash.h, &msg[pos], sizeof(s.hash.h));
        pos += sizeof(s.hash.h);
        s.count = readI64(msg, pos);
        uint32_t vsz = readU32(msg, pos);
        if (pos + vsz > msg.size())
            throw std::runtime_error("RIBLT deserialize: truncated val");
        s.val.assign(reinterpret_cast<const char*>(&msg[pos]), vsz);
        pos += vsz;
    }
    return syms;
}

// ── Source ────────────────────────────────────────────────────────────────

RIBLTSource::RIBLTSource(size_t chunkSize, size_t maxSymbols)
    : chunkSize_(chunkSize), maxSymbols_(maxSymbols) {}

void RIBLTSource::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        riblt_.add(riblet::CodedSymbol(rowKey(row)));
    });
    // Expand for the first round; keep doneExpanding=false so we can grow later.
    size_t first = std::min(chunkSize_, maxSymbols_);
    riblt_.expand(first);
    totalExpanded_ = first;
}

Message RIBLTSource::nextMessage() {
    Message msg = serializeSymbols(riblt_.codedSymbols, symbolsSent_, totalExpanded_);
    symbolsSent_ = totalExpanded_;
    return msg;
}

void RIBLTSource::handleResponse(const Message& /*feedback*/) {
    // Feedback == "need more".  Expand by another chunk unless at the cap.
    if (symbolsSent_ >= maxSymbols_) {
        done_ = true;
        return;
    }
    size_t toExpand = std::min(chunkSize_, maxSymbols_ - symbolsSent_);
    riblt_.expand(toExpand);
    totalExpanded_ += toExpand;
}

bool RIBLTSource::done() const { return done_; }

// ── Verifier ──────────────────────────────────────────────────────────────

RIBLTVerifier::RIBLTVerifier(size_t maxSymbols)
    : maxSymbols_(maxSymbols) {}

void RIBLTVerifier::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        riblet::CodedSymbol sym(rowKey(row));
        sym.negate();
        diffRiblt_.add(std::move(sym));
    });
}

std::optional<Message> RIBLTVerifier::process(const Message& msg) {
    auto delta = deserializeSymbols(msg);
    size_t n = delta.size();

    // Expand the difference IBLT.  The internal priority queue applies all
    // parked local-key cancellations to the new positions in position order,
    // which is both correct and cache-friendly.
    diffRiblt_.expand(n);

    // XOR in the source's coded symbols for the new positions.
    for (size_t i = 0; i < n; i++)
        diffRiblt_.codedSymbols[symbolsSeen_ + i].add(delta[i]);
    symbolsSeen_ += n;

    // Peel in place.  When a symbol is decoded its negation is re-enqueued
    // (doneExpanding is false) so future expand() calls will cancel it from
    // incoming source symbols automatically — no copy of the table needed.
    bool balanced = diffRiblt_.peel([&](const riblet::CodedSymbol& sym) {
        differences_.push_back(sym.getVal());
    });

    if (balanced) {
        done_ = true;
        return std::nullopt;
    }

    if (symbolsSeen_ >= maxSymbols_) {
        std::cerr << "[RIBLT] Peeling failed after " << symbolsSeen_ << " symbols: decoded "
                  << differences_.size() << " differing keys; some remain non-decodable.\n";
        differences_.emplace_back("__RIBLT_PEELING_FAILED__");
        done_ = true;
        return std::nullopt;
    }

    return Message{std::byte(0x01)};
}

bool RIBLTVerifier::done() const { return done_; }

ReconciliationResult RIBLTVerifier::result() const { return {differences_}; }
