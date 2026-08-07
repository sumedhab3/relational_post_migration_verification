// methods/BFUSE/bfuse_source.cpp
#include "agent.hpp"
#include "datasource.hpp"
#include "bfuse_agents.hpp"
#include "wire_format.h"
#include <xxhash.h>
#include <binaryfusefilter.h>
#include <vector>
#include <cstdint>
#include <cstring>

// ── Wire format helpers ───────────────────────────────────────────────────
//
// Binary fuse filter message: [8B: serialized-filter-size][binary_fuse8_serialize output]
// Key list:                   [4B: count][4B: len1][bytes1][4B: len2][bytes2]...

static Message serializeBFuseFilter(const binary_fuse8_t* filter) {
    size_t bytes = binary_fuse8_serialization_bytes(filter);
    Message buf;
    w64(buf, static_cast<uint64_t>(bytes));

    size_t header = buf.size();
    buf.resize(header + bytes);
    binary_fuse8_serialize(filter, reinterpret_cast<char*>(buf.data() + header));
    return buf;
}

static void deserializeBFuseFilter(const Message& msg, binary_fuse8_t* filter) {
    size_t pos = 0;
    r64(msg, pos);  // serialized-filter-size; binary_fuse8_deserialize reads its own header
    binary_fuse8_deserialize(filter, reinterpret_cast<const char*>(msg.data() + pos));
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

// Hash string keys to uint64 for the binary fuse filter API.
static std::vector<uint64_t> hashKeys(const std::vector<std::string>& keys) {
    std::vector<uint64_t> hashes;
    hashes.reserve(keys.size());
    for (const auto& k : keys)
        hashes.push_back(XXH64(k.data(), k.size(), 0));
    return hashes;
}

// Build a binary_fuse8 filter from string keys. Returns a heap-allocated
// filter that the caller must free with binary_fuse8_free(). Handles empty
// key sets by allocating a filter with zeroed fingerprints (all-miss).
static binary_fuse8_t buildFilter(const std::vector<std::string>& keys) {
    binary_fuse8_t filter;
    if (keys.empty()) {
        binary_fuse8_allocate(1, &filter);  // calloc'd, already zero-filled
        filter.Seed = 0;
        return filter;
    }
    auto hashes = hashKeys(keys);
    binary_fuse8_allocate(static_cast<uint32_t>(hashes.size()), &filter);
    binary_fuse8_populate(hashes.data(), static_cast<uint32_t>(hashes.size()), &filter);
    return filter;
}

// ── BFuseSource ───────────────────────────────────────────────────────────

void BFuseSource::init(const DbConfig& cfg) {
    auto stream = makeRowStream(cfg);
    stream->forEach([&](const Row& row) { keys_.push_back(rowKey(row)); });
}

Message BFuseSource::nextMessage() {
    if (!sentRound1_) {
        binary_fuse8_t filter = buildFilter(keys_);
        Message msg = serializeBFuseFilter(&filter);
        binary_fuse8_free(&filter);
        sentRound1_ = true;
        return msg;
    }
    done_ = true;
    return round2Msg_;
}

void BFuseSource::handleResponse(const Message& feedback) {
    binary_fuse8_t verFilter;
    deserializeBFuseFilter(feedback, &verFilter);

    std::vector<std::string> srcOnly;
    for (const auto& k : keys_) {
        uint64_t h = XXH64(k.data(), k.size(), 0);
        if (!binary_fuse8_contain(h, &verFilter))
            srcOnly.push_back(k);
    }
    binary_fuse8_free(&verFilter);
    round2Msg_ = serializeKeys(srcOnly);
}

bool BFuseSource::done() const { return done_; }

// ── BFuseVerifier ─────────────────────────────────────────────────────────

void BFuseVerifier::init(const DbConfig& cfg) {
    auto stream = makeRowStream(cfg);
    stream->forEach([&](const Row& row) { localKeys_.push_back(rowKey(row)); });
}

std::optional<Message> BFuseVerifier::process(const Message& msg) {
    if (round_++ == 0) {
        // Round 1: check local keys against source filter; reply with verifier filter.
        binary_fuse8_t srcFilter;
        deserializeBFuseFilter(msg, &srcFilter);
        for (const auto& k : localKeys_) {
            uint64_t h = XXH64(k.data(), k.size(), 0);
            if (!binary_fuse8_contain(h, &srcFilter))
                differences_.push_back(k);
        }
        binary_fuse8_free(&srcFilter);

        binary_fuse8_t verFilter = buildFilter(localKeys_);
        Message reply = serializeBFuseFilter(&verFilter);
        binary_fuse8_free(&verFilter);
        return reply;
    }
    // Round 2: receive source-only keys and append to differences.
    auto srcOnly = deserializeKeys(msg);
    for (auto& k : srcOnly) differences_.push_back(std::move(k));
    done_ = true;
    return std::nullopt;
}

bool BFuseVerifier::done() const { return done_; }

ReconciliationResult BFuseVerifier::result() const { return {differences_}; }
