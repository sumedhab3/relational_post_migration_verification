// methods/bloom/bloom_source.cpp
#include "agent.hpp"
#include "datasource.hpp"
#include "bloom_agents.hpp"
#include <xxhash.h>
#include <vector>
#include <cstdint>

// ── BloomFilter ───────────────────────────────────────────────────────────

struct BloomFilter {
    uint64_t             m;     // bit-array length
    int                  k;     // hash count
    std::vector<uint8_t> bits;  // packed bits, length = ceil(m/8)

    BloomFilter() : m(1), k(1) { bits.assign(1, 0); }

    BloomFilter(size_t numItems, size_t bitsPerEntry, int numHashes)
        : m(static_cast<uint64_t>(numItems) * bitsPerEntry), k(numHashes)
    {
        if (m == 0) m = 1;
        bits.assign((m + 7) / 8, 0);
    }

    void insert(const std::string& key) {
        for (int i = 0; i < k; i++) {
            uint64_t bit = XXH64(key.data(), key.size(), static_cast<uint64_t>(i)) % m;
            bits[bit / 8] |= static_cast<uint8_t>(1u << (bit % 8));
        }
    }

    bool query(const std::string& key) const {
        for (int i = 0; i < k; i++) {
            uint64_t bit = XXH64(key.data(), key.size(), static_cast<uint64_t>(i)) % m;
            if (!(bits[bit / 8] & (1u << (bit % 8)))) return false;
        }
        return true;
    }
};

// ── Wire format helpers ───────────────────────────────────────────────────
//
// Bloom filter: [8B: m][4B: k][ceil(m/8) bytes: bit array]
// Key list:     [4B: count][4B: len1][bytes1][4B: len2][bytes2]...

static Message serializeFilter(const BloomFilter& bf) {
    Message buf;
    auto pushU64 = [&](uint64_t v) {
        for (int i = 0; i < 8; i++) buf.push_back(std::byte((v >> (8*i)) & 0xFF));
    };
    auto pushU32 = [&](uint32_t v) {
        for (int i = 0; i < 4; i++) buf.push_back(std::byte((v >> (8*i)) & 0xFF));
    };
    pushU64(bf.m);
    pushU32(static_cast<uint32_t>(bf.k));
    for (uint8_t b : bf.bits) buf.push_back(std::byte(b));
    return buf;
}

static BloomFilter deserializeFilter(const Message& msg) {
    BloomFilter bf;
    size_t pos = 0;
    auto readU64 = [&]() -> uint64_t {
        uint64_t v = 0;
        for (int i = 0; i < 8; i++) v |= static_cast<uint64_t>(msg[pos++]) << (8*i);
        return v;
    };
    auto readU32 = [&]() -> uint32_t {
        uint32_t v = 0;
        for (int i = 0; i < 4; i++) v |= static_cast<uint32_t>(msg[pos++]) << (8*i);
        return v;
    };
    bf.m = readU64();
    bf.k = static_cast<int>(readU32());
    size_t numBytes = (bf.m + 7) / 8;
    bf.bits.resize(numBytes);
    for (size_t i = 0; i < numBytes; i++) bf.bits[i] = static_cast<uint8_t>(msg[pos++]);
    return bf;
}

static Message serializeKeys(const std::vector<std::string>& keys) {
    Message buf;
    auto pushU32 = [&](uint32_t v) {
        for (int i = 0; i < 4; i++) buf.push_back(std::byte((v >> (8*i)) & 0xFF));
    };
    pushU32(static_cast<uint32_t>(keys.size()));
    for (const auto& key : keys) {
        pushU32(static_cast<uint32_t>(key.size()));
        for (char c : key) buf.push_back(std::byte(c));
    }
    return buf;
}

static std::vector<std::string> deserializeKeys(const Message& msg) {
    std::vector<std::string> keys;
    size_t pos = 0;
    auto readU32 = [&]() -> uint32_t {
        uint32_t v = 0;
        for (int i = 0; i < 4; i++) v |= static_cast<uint32_t>(msg[pos++]) << (8*i);
        return v;
    };
    uint32_t count = readU32();
    keys.reserve(count);
    for (uint32_t i = 0; i < count; i++) {
        uint32_t len = readU32();
        std::string key(len, '\0');
        for (char& c : key) c = static_cast<char>(msg[pos++]);
        keys.push_back(std::move(key));
    }
    return keys;
}

// ── BloomSource ───────────────────────────────────────────────────────────

BloomSource::BloomSource(size_t bitsPerEntry, int numHashes)
    : bitsPerEntry_(bitsPerEntry), numHashes_(numHashes) {}

void BloomSource::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query, cfg.bad);
    stream.forEach([&](const Row& row) { keys_.push_back(rowKey(row)); });
}

Message BloomSource::nextMessage() {
    if (!sentRound1_) {
        BloomFilter bf(keys_.size(), bitsPerEntry_, numHashes_);
        for (const auto& k : keys_) bf.insert(k);
        sentRound1_ = true;
        return serializeFilter(bf);
    }
    // Round 2: send source-only keys (prepared in handleResponse)
    done_ = true;
    return round2Msg_;
}

void BloomSource::handleResponse(const Message& feedback) {
    BloomFilter verBF = deserializeFilter(feedback);
    std::vector<std::string> srcOnly;
    for (const auto& k : keys_) {
        if (!verBF.query(k)) srcOnly.push_back(k);
    }
    round2Msg_ = serializeKeys(srcOnly);
}

bool BloomSource::done() const { return done_; }

// ── BloomVerifier ─────────────────────────────────────────────────────────

BloomVerifier::BloomVerifier(size_t bitsPerEntry, int numHashes)
    : bitsPerEntry_(bitsPerEntry), numHashes_(numHashes) {}

void BloomVerifier::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query, cfg.bad);
    stream.forEach([&](const Row& row) { localKeys_.push_back(rowKey(row)); });
}

std::optional<Message> BloomVerifier::process(const Message& msg) {
    if (round_++ == 0) {
        // Round 1: check local keys against source BF; reply with verifier BF
        BloomFilter srcBF = deserializeFilter(msg);
        for (const auto& k : localKeys_) {
            if (!srcBF.query(k)) differences_.push_back(k);
        }
        BloomFilter verBF(localKeys_.size(), bitsPerEntry_, numHashes_);
        for (const auto& k : localKeys_) verBF.insert(k);
        return serializeFilter(verBF);
    }
    // Round 2: receive source-only keys and append to differences
    auto srcOnly = deserializeKeys(msg);
    for (auto& k : srcOnly) differences_.push_back(std::move(k));
    done_ = true;
    return std::nullopt;
}

bool BloomVerifier::done() const { return done_; }

ReconciliationResult BloomVerifier::result() const { return {differences_}; }
