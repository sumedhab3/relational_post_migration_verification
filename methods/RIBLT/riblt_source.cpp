// methods/RIBLT/riblt_source.cpp
//
// Rateless IBLT (RIBLT) set-reconciliation — multi-round streaming protocol.
//
// Coded symbols carry only a hash + count; the raw key string is never sent
// over the wire during the RIBLT exchange.  Instead, each agent keeps a local
// hashMap_ (hash → rowKey) populated during init().  After peeling succeeds:
//
//   count == -1  →  verifier-only key  →  resolved from verifier's hashMap_
//   count == +1  →  source-only key    →  verifier sends a 0x02 lookup request
//
// Source responds with a 0x03 message containing the actual key strings, then
// both sides are done.
//
// ── Wire format ───────────────────────────────────────────────────────────
//
// Source → verifier (coded symbols, type 0x00):
//   [1B=0x00][4B num_symbols]
//   For each CodedSymbol: [8B hash.h][8B hashCheck.h][8B count (int64_t LE)]
//
// Verifier → source (send more, type 0x01):
//   [1B=0x01]
//
// Verifier → source (hash lookup request, type 0x02):
//   [1B=0x02][4B num_hashes][8B hash] * num_hashes
//
// Source → verifier (hash lookup response, type 0x03):
//   [1B=0x03][4B num_entries]
//   For each entry: [8B hash][4B key_len][key_len bytes]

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

// ── Serialization helpers ─────────────────────────────────────────────────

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

// Coded symbols: [1B=0x00][4B n][8B hash + 8B hashCheck + 8B count] * n
static Message serializeSymbols(const std::vector<riblet::CodedSymbol>& syms,
                                 size_t from, size_t to) {
    Message buf;
    buf.reserve(1 + 4 + (to - from) * 24);
    buf.push_back(std::byte(0x00));
    writeU32(buf, static_cast<uint32_t>(to - from));
    for (size_t i = from; i < to; i++) {
        const auto& s = syms[i];
        const auto* hp = reinterpret_cast<const std::byte*>(s.hash.h);
        buf.insert(buf.end(), hp, hp + sizeof(s.hash.h));
        const auto* hcp = reinterpret_cast<const std::byte*>(s.hashCheck.h);
        buf.insert(buf.end(), hcp, hcp + sizeof(s.hashCheck.h));
        writeI64(buf, s.count);
    }
    return buf;
}

static std::vector<riblet::CodedSymbol> deserializeSymbols(const Message& msg) {
    size_t pos = 1; // skip type byte
    if (pos + 4 > msg.size()) throw std::runtime_error("RIBLT deserialize: message too short");
    uint32_t n = readU32(msg, pos);
    std::vector<riblet::CodedSymbol> syms(n);
    for (auto& s : syms) {
        if (pos + 24 > msg.size())
            throw std::runtime_error("RIBLT deserialize: truncated symbol");
        std::memcpy(s.hash.h, &msg[pos], sizeof(s.hash.h));
        pos += sizeof(s.hash.h);
        std::memcpy(s.hashCheck.h, &msg[pos], sizeof(s.hashCheck.h));
        pos += sizeof(s.hashCheck.h);
        s.count = readI64(msg, pos);
    }
    return syms;
}

// Lookup request: [1B=0x02][4B n][8B hash] * n
static Message serializeLookupRequest(const std::vector<riblet::Hash>& hashes) {
    Message buf;
    buf.reserve(1 + 4 + hashes.size() * 8);
    buf.push_back(std::byte(0x02));
    writeU32(buf, static_cast<uint32_t>(hashes.size()));
    for (const auto& h : hashes) {
        const auto* hp = reinterpret_cast<const std::byte*>(h.h);
        buf.insert(buf.end(), hp, hp + sizeof(h.h));
    }
    return buf;
}

static std::vector<riblet::Hash> deserializeLookupRequest(const Message& msg) {
    size_t pos = 1; // skip type byte
    if (pos + 4 > msg.size()) throw std::runtime_error("RIBLT lookup request: too short");
    uint32_t n = readU32(msg, pos);
    std::vector<riblet::Hash> hashes(n);
    for (auto& h : hashes) {
        if (pos + 8 > msg.size()) throw std::runtime_error("RIBLT lookup request: truncated hash");
        std::memcpy(h.h, &msg[pos], sizeof(h.h));
        pos += sizeof(h.h);
    }
    return hashes;
}

// Lookup response: [1B=0x03][4B n][8B hash + 4B keylen + key bytes] * n
static Message serializeLookupResponse(
        const std::vector<std::pair<riblet::Hash, std::string>>& entries) {
    size_t cap = 1 + 4;
    for (const auto& [h, key] : entries) cap += 8 + 4 + key.size();
    Message buf;
    buf.reserve(cap);
    buf.push_back(std::byte(0x03));
    writeU32(buf, static_cast<uint32_t>(entries.size()));
    for (const auto& [h, key] : entries) {
        const auto* hp = reinterpret_cast<const std::byte*>(h.h);
        buf.insert(buf.end(), hp, hp + sizeof(h.h));
        writeU32(buf, static_cast<uint32_t>(key.size()));
        const auto* kp = reinterpret_cast<const std::byte*>(key.data());
        buf.insert(buf.end(), kp, kp + key.size());
    }
    return buf;
}

static void deserializeLookupResponse(const Message& msg,
        const std::function<void(const std::string&)>& cb) {
    size_t pos = 1; // skip type byte
    if (pos + 4 > msg.size()) throw std::runtime_error("RIBLT lookup response: too short");
    uint32_t n = readU32(msg, pos);
    for (uint32_t i = 0; i < n; i++) {
        if (pos + 12 > msg.size()) throw std::runtime_error("RIBLT lookup response: truncated entry");
        pos += 8; // skip hash (we don't need it on the verifier side)
        uint32_t keylen = readU32(msg, pos);
        if (pos + keylen > msg.size()) throw std::runtime_error("RIBLT lookup response: truncated key");
        std::string key(reinterpret_cast<const char*>(&msg[pos]), keylen);
        pos += keylen;
        cb(key);
    }
}

// ── Source ────────────────────────────────────────────────────────────────

RIBLTSource::RIBLTSource(size_t chunkSize, size_t maxSymbols)
    : chunkSize_(chunkSize), maxSymbols_(maxSymbols) {}

void RIBLTSource::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        std::string key = rowKey(row);
        riblet::Hash h(key);
        hashMap_[h] = key;
        riblt_.add(riblet::CodedSymbol(key));
    });
    size_t first = std::min(chunkSize_, maxSymbols_);
    riblt_.expand(first);
    totalExpanded_ = first;
}

Message RIBLTSource::nextMessage() {
    if (inLookupPhase_) {
        done_ = true;
        return serializeLookupResponse(pendingLookups_);
    }
    Message msg = serializeSymbols(riblt_.codedSymbols, symbolsSent_, totalExpanded_);
    symbolsSent_ = totalExpanded_;
    return msg;
}

void RIBLTSource::handleResponse(const Message& feedback) {
    if (!feedback.empty() && feedback[0] == std::byte(0x02)) {
        auto hashes = deserializeLookupRequest(feedback);
        pendingLookups_.clear();
        for (const auto& h : hashes) {
            auto it = hashMap_.find(h);
            if (it != hashMap_.end())
                pendingLookups_.emplace_back(h, it->second);
        }
        inLookupPhase_ = true;
        return;
    }
    // 0x01: need more symbols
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
        std::string key = rowKey(row);
        riblet::Hash h(key);
        hashMap_[h] = key;
        riblet::CodedSymbol sym(key);
        sym.negate();
        diffRiblt_.add(std::move(sym));
    });
}

std::optional<Message> RIBLTVerifier::process(const Message& msg) {
    if (!msg.empty() && msg[0] == std::byte(0x03)) {
        // Lookup response from source: collect source-only keys
        deserializeLookupResponse(msg, [&](const std::string& key) {
            differences_.push_back(key);
        });
        done_ = true;
        return std::nullopt;
    }

    // Normal coded-symbol message (type 0x00)
    auto delta = deserializeSymbols(msg);
    size_t n = delta.size();

    if (n == 0) {
        // Source sent an empty chunk — it has exhausted its symbol budget.
        std::cerr << "[RIBLT] Source exhausted after " << symbolsSeen_ << " symbols: decoded "
                  << differences_.size() << " differing keys; peeling incomplete.\n";
        differences_.emplace_back("__RIBLT_PEELING_FAILED__");
        done_ = true;
        return std::nullopt;
    }

    diffRiblt_.expand(n);

    for (size_t i = 0; i < n; i++)
        diffRiblt_.codedSymbols[symbolsSeen_ + i].add(delta[i]);
    symbolsSeen_ += n;

    bool balanced = diffRiblt_.peel([&](const riblet::CodedSymbol& sym) {
        if (sym.count < 0) {
            // verifier-only: resolve from local map
            auto it = hashMap_.find(sym.hash);
            if (it != hashMap_.end())
                differences_.push_back(it->second);
        } else {
            // source-only: queue for lookup request
            pendingLookups_.push_back(sym.hash);
        }
    });

    if (balanced) {
        if (pendingLookups_.empty()) {
            done_ = true;
            return std::nullopt;
        }
        return serializeLookupRequest(pendingLookups_);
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
