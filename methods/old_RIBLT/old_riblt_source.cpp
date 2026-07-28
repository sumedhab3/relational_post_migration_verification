// methods/RIBLT/old_riblt_source.cpp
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
#include "old_riblt_agents.hpp"
#include "wire_format.h"

#include <riblt/old_RIBLT.h>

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

static Message serializeSymbols(const std::vector<old_RIBLT::CodedSymbol>& syms) {
    Message buf;
    w32(buf, static_cast<uint32_t>(syms.size()));
    for (const auto& s : syms) {
        wRaw(buf, s.hash.h, sizeof(s.hash.h));
        wI64(buf, s.count);
        wStr(buf, s.val);
    }
    return buf;
}

static std::vector<old_RIBLT::CodedSymbol> deserializeSymbols(const Message& msg) {
    if (msg.size() < 4) throw std::runtime_error("RIBLT deserialize: message too short");
    size_t pos = 0;
    uint32_t n = r32(msg, pos);
    std::vector<old_RIBLT::CodedSymbol> syms(n);
    for (auto& s : syms) {
        if (pos + sizeof(s.hash.h) + 8 + 4 > msg.size())
            throw std::runtime_error("RIBLT deserialize: truncated symbol header");
        for (auto& b : s.hash.h) b = r8(msg, pos);
        s.count = rI64(msg, pos);
        if (pos + 4 > msg.size())
            throw std::runtime_error("RIBLT deserialize: truncated val");
        s.val = rStr(msg, pos);
    }
    return syms;
}

// ── Source ────────────────────────────────────────────────────────────────

OldRIBLTSource::OldRIBLTSource(size_t chunkSize, size_t maxSymbols)
    : chunkSize_(chunkSize), maxSymbols_(maxSymbols) {}

void OldRIBLTSource::init(const DbConfig& cfg) {
    auto stream = makeRowStream(cfg);
    stream->forEach([&](const Row& row) {
        riblt_.add(old_RIBLT::CodedSymbol(rowKey(row)));
    });
    // Expand for the first round; keep doneExpanding=false so we can grow later.
    size_t first = std::min(chunkSize_, maxSymbols_);
    riblt_.expand(first);
    totalExpanded_ = first;
}

Message OldRIBLTSource::nextMessage() {
    // Serialize the delta: coded symbols in [symbolsSent_, totalExpanded_).
    std::vector<old_RIBLT::CodedSymbol> delta(
        riblt_.codedSymbols.begin() + static_cast<std::ptrdiff_t>(symbolsSent_),
        riblt_.codedSymbols.begin() + static_cast<std::ptrdiff_t>(totalExpanded_)
    );
    Message msg = serializeSymbols(delta);
    symbolsSent_ = totalExpanded_;
    return msg;
}

void OldRIBLTSource::handleResponse(const Message& /*feedback*/) {
    // Feedback == "need more".  Expand by another chunk unless at the cap.
    if (symbolsSent_ >= maxSymbols_) {
        done_ = true;
        return;
    }
    size_t toExpand = std::min(chunkSize_, maxSymbols_ - symbolsSent_);
    riblt_.expand(toExpand);
    totalExpanded_ += toExpand;
}

bool OldRIBLTSource::done() const { return done_; }

// ── Verifier ──────────────────────────────────────────────────────────────

OldRIBLTVerifier::OldRIBLTVerifier(size_t chunkSize, size_t maxSymbols)
    : chunkSize_(chunkSize), maxSymbols_(maxSymbols) {}

void OldRIBLTVerifier::init(const DbConfig& cfg) {
    auto stream = makeRowStream(cfg);
    stream->forEach([&](const Row& row) {
        old_RIBLT::CodedSymbol sym(rowKey(row));
        sym.negate();
        // IndexGenerator uses only hash (unchanged by negate), so it mirrors
        // the source's generator for the same key — positions match exactly.
        localEntries_.push_back({sym, old_RIBLT::IndexGenerator(sym)});
    });
}

std::optional<Message> OldRIBLTVerifier::process(const Message& msg) {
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
    std::vector<old_RIBLT::CodedSymbol> peelCopy = diffSymbols_;
    old_RIBLT::old_RIBLT tempRiblt;
    tempRiblt.codedSymbols = std::move(peelCopy);
    tempRiblt.setDoneExpanding();

    std::vector<std::string> decoded;
    bool balanced = tempRiblt.peel([&](const old_RIBLT::CodedSymbol& sym) {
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

bool OldRIBLTVerifier::done() const { return done_; }

ReconciliationResult OldRIBLTVerifier::result() const { return {differences_}; }