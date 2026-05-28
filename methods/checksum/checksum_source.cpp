// methods/checksum/checksum_source.cpp
#include "agent.hpp"
#include "datasource.hpp"
#include "checksum_agents.hpp"
#include <xxhash.h>
#include <cstdint>
#include <cstring>

static uint64_t computeChecksum(const DbConfig& cfg) {
    uint64_t checksum = 0;
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        std::string key = rowKey(row);
        checksum ^= XXH64(key.data(), key.size(), 0);
    });
    return checksum;
}

static Message serializeChecksum(uint64_t checksum) {
    Message msg(8);
    std::memcpy(msg.data(), &checksum, 8);
    return msg;
}

static uint64_t deserializeChecksum(const Message& msg) {
    uint64_t checksum = 0;
    std::memcpy(&checksum, msg.data(), 8);
    return checksum;
}

// ── Source ────────────────────────────────────────────────────────────────

void ChecksumSource::init(const DbConfig& cfg) {
    msg_ = serializeChecksum(computeChecksum(cfg));
}

Message ChecksumSource::nextMessage() {
    done_ = true;
    return msg_;
}

bool ChecksumSource::done() const { return done_; }

// ── Verifier ──────────────────────────────────────────────────────────────

void ChecksumVerifier::init(const DbConfig& cfg) {
    localChecksum_ = computeChecksum(cfg);
}

std::optional<Message> ChecksumVerifier::process(const Message& msg) {
    equal_ = (localChecksum_ == deserializeChecksum(msg));
    done_  = true;
    return std::nullopt;
}

bool ChecksumVerifier::done() const { return done_; }

ReconciliationResult ChecksumVerifier::result() const {
    if (equal_) return {};
    return {{"__CHECKSUM_MISMATCH__"}};
}
