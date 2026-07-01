// methods/checksum/checksum_source.cpp
#include "agent.hpp"
#include "datasource.hpp"
#include "checksum_agents.hpp"
#include <xxhash.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

using ColChecksums = std::vector<std::pair<std::string, uint64_t>>;

static ColChecksums computeChecksums(const DbConfig& cfg) {
    std::unordered_map<std::string, uint64_t> acc;
    RowStream stream(cfg.connStr, cfg.query, cfg.bad);
    stream.forEach([&](const Row& row) {
        for (auto& [name, val] : row)
            acc[name] ^= XXH64(val.data(), val.size(), 0);
    });
    ColChecksums result(acc.begin(), acc.end());
    std::sort(result.begin(), result.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    return result;
}

// Wire format: [n:u32][ [name_len:u32][name bytes][checksum:u64] ... ]
static Message serializeChecksums(const ColChecksums& cols) {
    size_t size = 4;
    for (auto& [name, _] : cols)
        size += 4 + name.size() + 8;

    Message msg(size);
    std::byte* p = msg.data();

    uint32_t n = static_cast<uint32_t>(cols.size());
    std::memcpy(p, &n, 4); p += 4;

    for (auto& [name, checksum] : cols) {
        uint32_t len = static_cast<uint32_t>(name.size());
        std::memcpy(p, &len, 4); p += 4;
        std::memcpy(p, name.data(), len); p += len;
        std::memcpy(p, &checksum, 8); p += 8;
    }
    return msg;
}

static ColChecksums deserializeChecksums(const Message& msg) {
    const std::byte* p = msg.data();

    uint32_t n;
    std::memcpy(&n, p, 4); p += 4;

    ColChecksums cols;
    cols.reserve(n);
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t len;
        std::memcpy(&len, p, 4); p += 4;

        std::string name(reinterpret_cast<const char*>(p), len); p += len;

        uint64_t checksum;
        std::memcpy(&checksum, p, 8); p += 8;

        cols.emplace_back(std::move(name), checksum);
    }
    return cols;
}

// ── Source ────────────────────────────────────────────────────────────────

void ChecksumSource::init(const DbConfig& cfg) {
    msg_ = serializeChecksums(computeChecksums(cfg));
}

Message ChecksumSource::nextMessage() {
    done_ = true;
    return msg_;
}

bool ChecksumSource::done() const { return done_; }

// ── Verifier ──────────────────────────────────────────────────────────────

void ChecksumVerifier::init(const DbConfig& cfg) {
    localChecksums_ = computeChecksums(cfg);
}

std::optional<Message> ChecksumVerifier::process(const Message& msg) {
    ColChecksums remote = deserializeChecksums(msg);

    std::unordered_map<std::string, uint64_t> remoteMap;
    for (auto& [name, checksum] : remote)
        remoteMap[name] = checksum;

    std::unordered_map<std::string, uint64_t> localMap;
    for (auto& [name, checksum] : localChecksums_)
        localMap[name] = checksum;

    mismatchedCols_.clear();
    for (auto& [name, localChecksum] : localChecksums_) {
        auto it = remoteMap.find(name);
        if (it == remoteMap.end() || it->second != localChecksum)
            mismatchedCols_.push_back(name);
    }
    for (auto& [name, checksum] : remote) {
        if (localMap.find(name) == localMap.end())
            mismatchedCols_.push_back(name);
    }

    done_ = true;
    return std::nullopt;
}

bool ChecksumVerifier::done() const { return done_; }

ReconciliationResult ChecksumVerifier::result() const {
    if (mismatchedCols_.empty()) return {};
    ReconciliationResult res;
    for (auto& col : mismatchedCols_)
        res.reportedKeys.push_back("__CHECKSUM_MISMATCH__:" + col);
    return res;
}
