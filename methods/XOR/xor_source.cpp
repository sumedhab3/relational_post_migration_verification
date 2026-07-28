// methods/XOR/xor_source.cpp
#include "agent.hpp"
#include "datasource.hpp"
#include "xor_agents.hpp"
#include "wire_format.h"
#include <xxhash.h>
#include <xorfilter.h>
#include <vector>
#include <cstdint>
#include <cstring>

// ── Wire format helpers ───────────────────────────────────────────────────
//
// XOR filter message: [8B: serialized-filter-size][xor8_serialize output]
// Key list:           [4B: count][4B: len1][bytes1][4B: len2][bytes2]...

static Message serializeXorFilter(const xor8_t* filter) {
    size_t bytes = xor8_serialization_bytes(filter);
    Message buf;
    w64(buf, static_cast<uint64_t>(bytes));

    size_t header = buf.size();
    buf.resize(header + bytes);
    xor8_serialize(filter, reinterpret_cast<char*>(buf.data() + header));
    return buf;
}

static void deserializeXorFilter(const Message& msg, xor8_t* filter) {
    size_t pos = 0;
    r64(msg, pos);  // serialized-filter-size; xor8_deserialize reads its own header
    xor8_deserialize(filter, reinterpret_cast<const char*>(msg.data() + pos));
}

static Message serializeKeys(const std::vector<std::string>& keys) {
    Message buf;
    w32(buf, static_cast<uint32_t>(keys.size()));
    for (const auto& key : keys) wStr(buf, key);
    return buf;
}

static std::vector<std::string> deserializeKeys(const Message& msg) {
    std::vector<std::string> keys;
    size_t pos = 0;
    uint32_t count = r32(msg, pos);
    keys.reserve(count);
    for (uint32_t i = 0; i < count; i++) keys.push_back(rStr(msg, pos));
    return keys;
}

// Hash string keys to uint64 for the xor filter API.
static std::vector<uint64_t> hashKeys(const std::vector<std::string>& keys) {
    std::vector<uint64_t> hashes;
    hashes.reserve(keys.size());
    for (const auto& k : keys)
        hashes.push_back(XXH64(k.data(), k.size(), 0));
    return hashes;
}

// Build an xor8 filter from string keys. Returns a heap-allocated filter
// that the caller must free with xor8_free().  Handles empty key sets by
// allocating a filter with zeroed fingerprints (all-miss).
static xor8_t buildFilter(const std::vector<std::string>& keys) {
    xor8_t filter;
    if (keys.empty()) {
        xor8_allocate(1, &filter);
        std::memset(filter.fingerprints, 0, 3 * filter.blockLength * sizeof(uint8_t));
        filter.seed = 0;
        return filter;
    }
    auto hashes = hashKeys(keys);
    xor8_allocate(static_cast<uint32_t>(hashes.size()), &filter);
    xor8_populate(hashes.data(), static_cast<uint32_t>(hashes.size()), &filter);
    return filter;
}

// ── XorFilterSource ───────────────────────────────────────────────────────

void XorFilterSource::init(const DbConfig& cfg) {
    auto stream = makeRowStream(cfg);
    stream->forEach([&](const Row& row) { keys_.push_back(rowKey(row)); });
}

Message XorFilterSource::nextMessage() {
    if (!sentRound1_) {
        xor8_t filter = buildFilter(keys_);
        Message msg = serializeXorFilter(&filter);
        xor8_free(&filter);
        sentRound1_ = true;
        return msg;
    }
    done_ = true;
    return round2Msg_;
}

void XorFilterSource::handleResponse(const Message& feedback) {
    xor8_t verFilter;
    deserializeXorFilter(feedback, &verFilter);

    std::vector<std::string> srcOnly;
    for (const auto& k : keys_) {
        uint64_t h = XXH64(k.data(), k.size(), 0);
        if (!xor8_contain(h, &verFilter))
            srcOnly.push_back(k);
    }
    xor8_free(&verFilter);
    round2Msg_ = serializeKeys(srcOnly);
}

bool XorFilterSource::done() const { return done_; }

// ── XorFilterVerifier ─────────────────────────────────────────────────────

void XorFilterVerifier::init(const DbConfig& cfg) {
    auto stream = makeRowStream(cfg);
    stream->forEach([&](const Row& row) { localKeys_.push_back(rowKey(row)); });
}

std::optional<Message> XorFilterVerifier::process(const Message& msg) {
    if (round_++ == 0) {
        // Round 1: check local keys against source filter; reply with verifier filter.
        xor8_t srcFilter;
        deserializeXorFilter(msg, &srcFilter);
        for (const auto& k : localKeys_) {
            uint64_t h = XXH64(k.data(), k.size(), 0);
            if (!xor8_contain(h, &srcFilter))
                differences_.push_back(k);
        }
        xor8_free(&srcFilter);

        xor8_t verFilter = buildFilter(localKeys_);
        Message reply = serializeXorFilter(&verFilter);
        xor8_free(&verFilter);
        return reply;
    }
    // Round 2: receive source-only keys and append to differences.
    auto srcOnly = deserializeKeys(msg);
    for (auto& k : srcOnly) differences_.push_back(std::move(k));
    done_ = true;
    return std::nullopt;
}

bool XorFilterVerifier::done() const { return done_; }

ReconciliationResult XorFilterVerifier::result() const { return {differences_}; }
