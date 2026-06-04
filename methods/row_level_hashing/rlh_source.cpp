// methods/row_level_hashing/rlh_source.cpp
#include "agent.hpp"
#include "datasource.hpp"
#include "rlh_agents.hpp"
#include <xxhash.h>
#include <cstdint>
#include <algorithm>

// ── Wire format ───────────────────────────────────────────────────────────
//
// Sorted hash array (round 1): [4B: N][8B: hash_0]...[8B: hash_N-1]
//   N row hashes in ascending order; duplicates preserved so count mismatches
//   are handled naturally by the two-pointer merge on the verifier side.
//
// Hash request (verifier feedback): [4B: M][8B: hash_0]...
//   Hashes present on the source but absent from the verifier.
//
// Row string list (round 2): [4B: K][4B: len_0][bytes_0]...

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

static Message serializeU64List(const std::vector<uint64_t>& values) {
    Message buf;
    pushU32(buf, static_cast<uint32_t>(values.size()));
    for (uint64_t v : values) pushU64(buf, v);
    return buf;
}

static std::vector<uint64_t> deserializeU64List(const Message& msg) {
    size_t pos = 0;
    uint32_t n = readU32(msg, pos);
    std::vector<uint64_t> values;
    values.reserve(n);
    for (uint32_t i = 0; i < n; i++) values.push_back(readU64(msg, pos));
    return values;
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

static std::vector<std::string> deserializeRows(const Message& msg) {
    size_t pos = 0;
    uint32_t n = readU32(msg, pos);
    std::vector<std::string> rows;
    rows.reserve(n);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t len = readU32(msg, pos);
        std::string row(len, '\0');
        for (char& c : row) c = static_cast<char>(msg[pos++]);
        rows.push_back(std::move(row));
    }
    return rows;
}

// ── RLHSource ─────────────────────────────────────────────────────────────

void RLHSource::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        std::string key = rowKey(row);
        uint64_t h = XXH64(key.data(), key.size(), 0);
        hashToRow_.try_emplace(h, key);
        sortedHashes_.push_back(h);
    });
    std::sort(sortedHashes_.begin(), sortedHashes_.end());
}

Message RLHSource::nextMessage() {
    if (!sentRound1_) {
        sentRound1_ = true;
        return serializeU64List(sortedHashes_);
    }
    done_ = true;
    return round2Msg_;
}

void RLHSource::handleResponse(const Message& feedback) {
    auto requested = deserializeU64List(feedback);
    std::vector<std::string> rows;
    rows.reserve(requested.size());
    for (uint64_t h : requested) {
        auto it = hashToRow_.find(h);
        if (it != hashToRow_.end()) rows.push_back(it->second);
    }
    round2Msg_ = serializeRows(rows);
}

bool RLHSource::done() const { return done_; }

// ── RLHVerifier ───────────────────────────────────────────────────────────

void RLHVerifier::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        std::string key = rowKey(row);
        uint64_t h = XXH64(key.data(), key.size(), 0);
        hashToRow_.try_emplace(h, key);
        sortedHashes_.push_back(h);
    });
    std::sort(sortedHashes_.begin(), sortedHashes_.end());
}

std::optional<Message> RLHVerifier::process(const Message& msg) {
    if (round_++ == 0) {
        auto srcHashes = deserializeU64List(msg);

        std::vector<uint64_t> sourceOnly;
        size_t i = 0, j = 0;
        while (i < srcHashes.size() && j < sortedHashes_.size()) {
            if (srcHashes[i] == sortedHashes_[j]) {
                i++; j++;
            } else if (srcHashes[i] < sortedHashes_[j]) {
                // Source has this hash, verifier does not — request the row string
                sourceOnly.push_back(srcHashes[i++]);
            } else {
                // Verifier has this hash, source does not — already know the row string
                differences_.push_back(hashToRow_[sortedHashes_[j++]]);
            }
        }
        while (i < srcHashes.size())    sourceOnly.push_back(srcHashes[i++]);
        while (j < sortedHashes_.size()) differences_.push_back(hashToRow_[sortedHashes_[j++]]);

        return serializeU64List(sourceOnly);
    }

    // Round 2: receive row strings for source-only hashes
    auto srcOnlyRows = deserializeRows(msg);
    for (auto& row : srcOnlyRows) differences_.push_back(std::move(row));
    done_ = true;
    return std::nullopt;
}

bool RLHVerifier::done() const { return done_; }

ReconciliationResult RLHVerifier::result() const { return {differences_}; }
