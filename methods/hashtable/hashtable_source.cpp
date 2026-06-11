// methods/hashtable/hashtable_source.cpp
#include "agent.hpp"
#include "datasource.hpp"
#include "measure.hpp"
#include "hashtable_agents.hpp"
#include <xxhash.h>
#include <unordered_map>
#include <vector>
#include <cstdint>

// ── Wire format ───────────────────────────────────────────────────────────
//
// Round 1 (source → verifier): hash-count map
//   [4B: N entries][8B: hash][4B: count]...
//
// Hash request (verifier → source): [4B: M][8B: hash_0]...
//   Hashes present on the source but absent from the verifier.
//
// Row string list (source → verifier, round 2): [4B: K][4B: len_0][bytes_0]...

static void pushU32(Message& buf, uint32_t v) {
    for (int i = 0; i < 4; i++) buf.push_back(std::byte((v >> (8*i)) & 0xFF));
}

static void pushU64(Message& buf, uint64_t v) {
    for (int i = 0; i < 8; i++) buf.push_back(std::byte((v >> (8*i)) & 0xFF));
}

static uint32_t readU32(const Message& buf, size_t& pos) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v |= static_cast<uint32_t>(buf[pos++]) << (8*i);
    return v;
}

static uint64_t readU64(const Message& buf, size_t& pos) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= static_cast<uint64_t>(buf[pos++]) << (8*i);
    return v;
}

static Message serializeHashTable(const std::unordered_map<uint64_t, int>& m) {
    Message buf;
    pushU32(buf, static_cast<uint32_t>(m.size()));
    for (const auto& [hash, cnt] : m) {
        pushU64(buf, hash);
        pushU32(buf, static_cast<uint32_t>(cnt));
    }
    return buf;
}

static std::unordered_map<uint64_t, int> deserializeHashTable(const Message& buf) {
    std::unordered_map<uint64_t, int> m;
    size_t pos = 0;
    uint32_t n = readU32(buf, pos);
    m.reserve(n);
    for (uint32_t i = 0; i < n; i++) {
        uint64_t hash = readU64(buf, pos);
        uint32_t cnt  = readU32(buf, pos);
        m[hash] = static_cast<int>(cnt);
    }
    return m;
}

static Message serializeHashRequest(const std::vector<uint64_t>& hashes) {
    Message buf;
    pushU32(buf, static_cast<uint32_t>(hashes.size()));
    for (uint64_t h : hashes) pushU64(buf, h);
    return buf;
}

static std::vector<uint64_t> deserializeHashRequest(const Message& buf) {
    size_t pos = 0;
    uint32_t n = readU32(buf, pos);
    std::vector<uint64_t> hashes;
    hashes.reserve(n);
    for (uint32_t i = 0; i < n; i++) hashes.push_back(readU64(buf, pos));
    return hashes;
}

static Message serializeRows(const std::vector<std::string>& rows) {
    Message buf;
    pushU32(buf, static_cast<uint32_t>(rows.size()));
    for (const auto& row : rows) {
        pushU32(buf, static_cast<uint32_t>(row.size()));
        for (char c : row) buf.push_back(std::byte(c));
    }
    return buf;
}

static std::vector<std::string> deserializeRows(const Message& buf) {
    size_t pos = 0;
    uint32_t n = readU32(buf, pos);
    std::vector<std::string> rows;
    rows.reserve(n);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t len = readU32(buf, pos);
        std::string row(len, '\0');
        for (char& c : row) c = static_cast<char>(buf[pos++]);
        rows.push_back(std::move(row));
    }
    return rows;
}

// ── Source ────────────────────────────────────────────────────────────────

void HashTableSource::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        std::string key = rowKey(row);
        uint64_t h = XXH64(key.data(), key.size(), 0);
        hashToRow_.try_emplace(h, key);
        hashTable_[h]++;
    });
}

Message HashTableSource::nextMessage() {
    if (!sentRound1_) {
        sentRound1_ = true;
        return serializeHashTable(hashTable_);
    }
    done_ = true;
    return round2Msg_;
}

void HashTableSource::handleResponse(const Message& feedback) {
    auto requested = deserializeHashRequest(feedback);
    std::vector<std::string> rows;
    rows.reserve(requested.size());
    for (uint64_t h : requested) {
        auto it = hashToRow_.find(h);
        if (it != hashToRow_.end()) rows.push_back(it->second);
    }
    round2Msg_ = serializeRows(rows);
}

bool HashTableSource::done() const { return done_; }

// ── Verifier ──────────────────────────────────────────────────────────────

void HashTableVerifier::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        std::string key = rowKey(row);
        uint64_t h = XXH64(key.data(), key.size(), 0);
        hashToRow_.try_emplace(h, key);
        localHashTable_[h]++;
    });
}

std::optional<Message> HashTableVerifier::process(const Message& msg) {
    if (round_++ == 0) {
        auto srcTable = deserializeHashTable(msg);

        std::vector<uint64_t> sourceOnly;

        // Hashes in verifier not in source, or with mismatched counts.
        // Push one entry per differing row instance so the harness TP/FP/FN is correct.
        for (const auto& [h, cnt] : localHashTable_) {
            auto it = srcTable.find(h);
            int srcCnt = (it == srcTable.end()) ? 0 : static_cast<int>(it->second);
            int diff = std::abs(srcCnt - static_cast<int>(cnt));
            for (int i = 0; i < diff; i++)
                differences_.push_back(hashToRow_[h]);
        }
        // Hashes only in source: request row strings since we don't have them locally.
        for (const auto& [h, cnt] : srcTable) {
            if (!localHashTable_.count(h)) {
                sourceOnly.push_back(h);
                sourceOnlyCounts_[h] = static_cast<int>(cnt);
            }
        }

        return serializeHashRequest(sourceOnly);
    }

    // Round 2: receive row strings for source-only hashes.
    // Push each row srcCount times to match the harness's multiplicity accounting.
    auto srcOnlyRows = deserializeRows(msg);
    for (auto& row : srcOnlyRows) {
        uint64_t h = XXH64(row.data(), row.size(), 0);
        int cnt = sourceOnlyCounts_.count(h) ? sourceOnlyCounts_[h] : 1;
        for (int i = 0; i < cnt; i++) differences_.push_back(row);
    }
    done_ = true;
    return std::nullopt;
}

bool HashTableVerifier::done() const { return done_; }

ReconciliationResult HashTableVerifier::result() const { return {differences_}; }
