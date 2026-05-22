// methods/RIBLT/riblt_source.cpp
//
// Rateless IBLT (RIBLT) set-reconciliation method.
// Based on the RIBLT library in include/riblt/.
//
// Protocol (one-shot):
//   1. Source adds all its row keys as CodedSymbols, expands to numSymbols
//      coded positions, and sends the serialized coded-symbol vector.
//   2. Verifier loads the received coded symbols, then subtracts its own keys
//      (adds each as a negated CodedSymbol), and peels.  Pure symbols with
//      count=+1 are only in the source; count=-1 are only in the verifier.
//      On peeling failure, "__RIBLT_PEELING_FAILED__" is appended.

#include "agent.hpp"
#include "datasource.hpp"
#include "riblt_agents.hpp"

#include <riblt/RIBLT.h>

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

// ── Serialization ─────────────────────────────────────────────────────────
//
// Wire format:
//   [4B num_symbols]
//   For each CodedSymbol:
//     [16B hash.h][8B count (int64_t LE)][4B val_size][val_size bytes val]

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

RIBLTSource::RIBLTSource(size_t numSymbols) : numSymbols_(numSymbols) {}

void RIBLTSource::init(const DbConfig& cfg) {
    RIBLT riblt;
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        riblt.add(riblet::CodedSymbol(rowKey(row)));
    });
    riblt.expand(numSymbols_);
    riblt.setDoneExpanding();
    msg_ = serializeSymbols(riblt.codedSymbols);
}

Message RIBLTSource::nextMessage() {
    done_ = true;
    return msg_;
}

bool RIBLTSource::done() const { return done_; }

// ── Verifier ──────────────────────────────────────────────────────────────

RIBLTVerifier::RIBLTVerifier(size_t numSymbols) : numSymbols_(numSymbols) {}

void RIBLTVerifier::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        localKeys_.push_back(rowKey(row));
    });
}

std::optional<Message> RIBLTVerifier::process(const Message& msg) {
    auto syms = deserializeSymbols(msg);

    RIBLT riblt;
    riblt.codedSymbols = std::move(syms);
    riblt.setDoneExpanding();

    // Subtract verifier's keys: adding each with count negated cancels out
    // symbols present on both sides, leaving only the symmetric difference.
    for (const auto& key : localKeys_) {
        auto sym = riblet::CodedSymbol(key);
        sym.negate();
        riblt.add(std::move(sym));
    }

    bool balanced = riblt.peel([&](const riblet::CodedSymbol& sym) {
        differences_.push_back(sym.getVal());
    });

    if (!balanced) {
        std::cerr << "[RIBLT] Peeling failed: decoded " << differences_.size()
                  << " differing keys; some symbols remain non-decodable.\n"
                  << "        Increase numSymbols (current=" << numSymbols_
                  << ") to handle a larger difference set.\n";
        differences_.emplace_back("__RIBLT_PEELING_FAILED__");
    }

    done_ = true;
    return std::nullopt;
}

bool RIBLTVerifier::done() const { return done_; }

ReconciliationResult RIBLTVerifier::result() const { return {differences_}; }
