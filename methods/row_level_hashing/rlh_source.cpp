// methods/row_level_hashing/rlh_source.cpp
#include "agent.hpp"
#include "datasource.hpp"
#include "rlh_agents.hpp"
#include <xxhash.h>
#include <cstdint>
#include <unordered_set>

// ── Wire format ───────────────────────────────────────────────────────────
//
// Hash+count set (round 1): [4B: N][8B: hash_0][4B: count_0]...
//   N = number of unique row hashes; count = occurrence count in the dataset.
//   Duplicate rows produce the same hash, so count > 1 represents duplicates.
//
// Hash request (verifier feedback): [4B: M][8B: hash_0]...
//   Only hashes that are completely absent from the verifier (not just a count
//   mismatch).  Count-mismatch rows are already known to the verifier by key.
//
// Key list (round 2): [4B: K][4B: len_0][bytes_0]...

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

// Serialize the hash+count map: [4B: N][(8B hash)(4B count)]...
static Message serializeHashCounts(
    const std::unordered_map<uint64_t, std::pair<std::string, int>>& hashData)
{
    Message buf;
    pushU32(buf, static_cast<uint32_t>(hashData.size()));
    for (const auto& [h, kc] : hashData) {
        pushU64(buf, h);
        pushU32(buf, static_cast<uint32_t>(kc.second));
    }
    return buf;
}

// Deserialize hash+count pairs into a plain count map (verifier side).
static std::unordered_map<uint64_t, int> deserializeHashCounts(const Message& msg) {
    size_t pos = 0;
    uint32_t n = readU32(msg, pos);
    std::unordered_map<uint64_t, int> out;
    out.reserve(n);
    for (uint32_t i = 0; i < n; i++) {
        uint64_t h   = readU64(msg, pos);
        uint32_t cnt = readU32(msg, pos);
        out[h] = static_cast<int>(cnt);
    }
    return out;
}

static std::vector<uint64_t> deserializeHashList(const Message& msg) {
    size_t pos = 0;
    uint32_t n = readU32(msg, pos);
    std::vector<uint64_t> hashes;
    hashes.reserve(n);
    for (uint32_t i = 0; i < n; i++) hashes.push_back(readU64(msg, pos));
    return hashes;
}

static Message serializeKeys(const std::vector<std::string>& keys) {
    Message buf;
    pushU32(buf, static_cast<uint32_t>(keys.size()));
    for (const auto& key : keys) {
        pushU32(buf, static_cast<uint32_t>(key.size()));
        for (char c : key) buf.push_back(std::byte(c));
    }
    return buf;
}

static std::vector<std::string> deserializeKeys(const Message& msg) {
    size_t pos = 0;
    uint32_t n = readU32(msg, pos);
    std::vector<std::string> keys;
    keys.reserve(n);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t len = readU32(msg, pos);
        std::string key(len, '\0');
        for (char& c : key) c = static_cast<char>(msg[pos++]);
        keys.push_back(std::move(key));
    }
    return keys;
}

// ── RLHSource ─────────────────────────────────────────────────────────────

void RLHSource::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        std::string key = rowKey(row);
        uint64_t h = XXH64(key.data(), key.size(), 0);
        auto& [k, cnt] = hashData_[h];
        if (cnt == 0) k = std::move(key);
        cnt++;
    });
}

Message RLHSource::nextMessage() {
    if (!sentRound1_) {
        sentRound1_ = true;
        return serializeHashCounts(hashData_);
    }
    done_ = true;
    return round2Msg_;
}

void RLHSource::handleResponse(const Message& feedback) {
    // Verifier requests keys for hashes completely absent on its side.
    auto requested = deserializeHashList(feedback);
    std::vector<std::string> keys;
    keys.reserve(requested.size());
    for (uint64_t h : requested) {
        auto it = hashData_.find(h);
        if (it != hashData_.end()) keys.push_back(it->second.first);
    }
    round2Msg_ = serializeKeys(keys);
}

bool RLHSource::done() const { return done_; }

// ── RLHVerifier ───────────────────────────────────────────────────────────

void RLHVerifier::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        std::string key = rowKey(row);
        uint64_t h = XXH64(key.data(), key.size(), 0);
        auto& [k, cnt] = hashData_[h];
        if (cnt == 0) k = std::move(key);
        cnt++;
    });
}

std::optional<Message> RLHVerifier::process(const Message& msg) {
    if (round_++ == 0) {
        // Round 1: receive source hash+count pairs
        auto srcCounts = deserializeHashCounts(msg);

        // Verifier-only rows and count mismatches — key is known locally
        for (const auto& [h, kc] : hashData_) {
            auto it = srcCounts.find(h);
            if (it == srcCounts.end() || it->second != kc.second)
                differences_.push_back(kc.first);
        }

        // Source-only rows — hash absent locally, need to request the key
        std::vector<uint64_t> missing;
        for (const auto& [h, cnt] : srcCounts) {
            if (!hashData_.count(h)) missing.push_back(h);
        }

        Message reply;
        pushU32(reply, static_cast<uint32_t>(missing.size()));
        for (uint64_t h : missing) pushU64(reply, h);
        return reply;
    }

    // Round 2: receive actual row keys for source-only rows
    auto srcOnlyKeys = deserializeKeys(msg);
    for (auto& key : srcOnlyKeys) differences_.push_back(std::move(key));
    done_ = true;
    return std::nullopt;
}

bool RLHVerifier::done() const { return done_; }

ReconciliationResult RLHVerifier::result() const { return {differences_}; }
