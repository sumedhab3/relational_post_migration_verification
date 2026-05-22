#include "agent.hpp"
#include "datasource.hpp"
#include "pinsketch_agents.hpp"
#include <unordered_set>
#include <sstream>
#include "minisketch.h"
#include <iostream>
#include <stdexcept>

// taken from CPI implemenation
static constexpr uint64_t P = (1ULL << 61) - 1;
static constexpr uint64_t HASH_SEED = 0xdeadbeef13579aceULL;

static uint64_t hashKey(const std::string& s) {
    uint64_t h = HASH_SEED ^ (static_cast<uint64_t>(s.size()) * 2654435761ULL);
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; }
    h %= P;
    return (h == 0) ? (P - 1) : h;
}

// Source
PinsketchSource::PinsketchSource(uint32_t bits, size_t capacity)
    : bits_(bits), capacity_(capacity) {}

void PinsketchSource::init(const DbConfig& cfg) {
    Minisketch sketch_s(bits_, 0, capacity_);
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        std::string k = rowKey(row);
        uint64_t    h = hashKey(k);
        sketch_s.Add(h);
        hashToKey_.emplace(h, std::move(k));
    });
    std::vector<unsigned char> serial = sketch_s.Serialize();
    const auto* raw = reinterpret_cast<const std::byte*>(serial.data());
    msg_ = Message(raw, raw + serial.size());
}

Message PinsketchSource::nextMessage() {
    done_ = true;
    return msg_;
}

bool PinsketchSource::done() const { return done_; }

// Verifier
PinsketchVerifier::PinsketchVerifier(uint32_t bits, size_t capacity)
    : bits_(bits), capacity_(capacity) {}

void PinsketchVerifier::init(const DbConfig& cfg) {
    localSketch_ = Minisketch(bits_, 0, capacity_);
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        std::string k = rowKey(row);
        uint64_t    h = hashKey(k);
        localSketch_.Add(h);
        hashToKey_.emplace(h, k);
    });
}

std::optional<Message> PinsketchVerifier::process(const Message& msg) {
    Minisketch srcSketch(bits_, 0, capacity_);
    const auto* raw = reinterpret_cast<const unsigned char*>(msg.data());
    std::vector<unsigned char> serializedSource(raw, raw + msg.size());
    srcSketch.Deserialize(serializedSource);

    localSketch_.Merge(srcSketch);
    auto diff = localSketch_.Decode(capacity_);

    if (!diff) {
        std::cerr << "Sketch failed decoding\n";
        return std::nullopt;
    }

    for (uint64_t key : *diff) {
        auto it = hashToKey_.find(key);
        if (it != hashToKey_.end()) differences_.push_back(it->second);
    }
    
    done_ = true;
    return std::nullopt;
}

bool PinsketchVerifier::done() const { return done_; }

ReconciliationResult PinsketchVerifier::result() const { return {differences_}; }
