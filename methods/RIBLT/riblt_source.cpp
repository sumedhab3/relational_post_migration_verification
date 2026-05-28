// methods/RIBLT/riblt_source.cpp
//
// Rateless IBLT (RIBLT) set-reconciliation — multi-round streaming protocol.
//
// Each round the source sends chunkSize new coded symbols (delta).  The
// verifier accumulates them, subtracts its own keys via parked IndexGenerators
// (applied only to new positions each round), then peels a read-only copy of
// the accumulated difference IBLT.  Rounds continue until peeling succeeds or
// the total symbol count reaches maxSymbols.

#include "agent.hpp"
#include "datasource.hpp"
#include "riblt_agents.hpp"

#include <riblt/RIBLT.h>

#include <algorithm>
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
//     [16B hash.h][8B count (int64_t LE)][4B val_size][val_size bytes val]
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

static Message serializeSymbols(const std::vector<riblet::CodedSymbol>& syms) {
    Message buf;
    writeU32(buf, static_cast<uint32_t>(syms.size()));
    for (const auto& s : syms) {
        for (uint8_t b : s.hash.h) buf.push_back(std::byte(b));
        writeI64(buf, s.count);
        writeU32(buf, static_cast<uint32_t>(s.val.size()));
        for (char c : s.val) buf.push_back(std::byte(static_cast<uint8_t>(c)));
    }
    return buf;
}

static std::vector<riblet::CodedSymbol> deserializeSymbols(const Message& msg) {
    if (msg.size() < 4) throw std::runtime_error("RIBLT deserialize: message too short");
    size_t pos = 0;
    uint32_t n = readU32(msg, pos);
    std::vector<riblet::CodedSymbol> syms(n);
    for (auto& s : syms) {
        if (pos + 16 + 8 + 4 > msg.size())
            throw std::runtime_error("RIBLT deserialize: truncated symbol header");
        for (auto& b : s.hash.h) b = static_cast<uint8_t>(msg[pos++]);
        s.count = readI64(msg, pos);
        uint32_t vsz = readU32(msg, pos);
        if (pos + vsz > msg.size())
            throw std::runtime_error("RIBLT deserialize: truncated val");
        s.val.resize(vsz);
        for (char& c : s.val) c = static_cast<char>(static_cast<uint8_t>(msg[pos++]));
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
    // Serialize the delta: coded symbols in [symbolsSent_, totalExpanded_).
    std::vector<riblet::CodedSymbol> delta(
        riblt_.codedSymbols.begin() + static_cast<std::ptrdiff_t>(symbolsSent_),
        riblt_.codedSymbols.begin() + static_cast<std::ptrdiff_t>(totalExpanded_)
    );
    Message msg = serializeSymbols(delta);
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

RIBLTVerifier::RIBLTVerifier(size_t chunkSize, size_t maxSymbols)
    : chunkSize_(chunkSize), maxSymbols_(maxSymbols) {}

void RIBLTVerifier::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        riblet::CodedSymbol sym(rowKey(row));
        sym.negate();
        // IndexGenerator uses only hash (unchanged by negate), so it mirrors
        // the source's generator for the same key — positions match exactly.
        localEntries_.push_back({sym, riblet::IndexGenerator(sym)});
    });
}

std::optional<Message> RIBLTVerifier::process(const Message& msg) {
    // 1. Append incoming delta to the accumulated difference array.
    auto delta = deserializeSymbols(msg);
    diffSymbols_.insert(diffSymbols_.end(), delta.begin(), delta.end());
    size_t newSize = diffSymbols_.size();

    // 2. Apply each local key to only the new positions using parked generators.
    //    Each generator's curr points to the first unapplied position for its key.
    for (auto& entry : localEntries_) {
        while (entry.gen.curr < newSize) {
            diffSymbols_[entry.gen.curr].add(entry.negSym);
            entry.gen.jump();
        }
    }

    // 3. Peel a read-only copy so diffSymbols_ stays unmodified for future rounds.
    std::vector<riblet::CodedSymbol> peelCopy = diffSymbols_;
    RIBLT tempRiblt;
    tempRiblt.codedSymbols = std::move(peelCopy);
    tempRiblt.setDoneExpanding();

    std::vector<std::string> decoded;
    bool balanced = tempRiblt.peel([&](const riblet::CodedSymbol& sym) {
        decoded.push_back(sym.getVal());
    });

    if (balanced) {
        differences_ = std::move(decoded);
        done_ = true;
        return std::nullopt;
    }

    if (newSize >= maxSymbols_) {
        std::cerr << "[RIBLT] Peeling failed after " << newSize << " symbols: decoded "
                  << decoded.size() << " differing keys; some remain non-decodable.\n";
        differences_ = std::move(decoded);
        differences_.emplace_back("__RIBLT_PEELING_FAILED__");
        done_ = true;
        return std::nullopt;
    }

    // Signal the source to send the next chunk.
    return Message{std::byte(0x01)};
}

bool RIBLTVerifier::done() const { return done_; }

ReconciliationResult RIBLTVerifier::result() const { return {differences_}; }
