// methods/pinsketch/pinsketch_source.cpp
//
// PinSketch set-reconciliation using the minisketch library.
// Based on: Dodis, Reyzin & Smith, "Fuzzy Extractors: How to Generate
// Strong Keys from Biometrics and Other Noisy Data", EUROCRYPT 2004.
// Implementation uses: Wuille et al., minisketch (BCH-based sketch library).
//
// Protocol (two rounds):
//   1. Source builds a BCH sketch of its row-key hashes, serializes, and sends.
//   2. Verifier merges the received sketch with its own (XOR), then decodes to
//      recover the symmetric difference as a set of hashes.
//      - Hashes found in the verifier's hash→key map are verifier-only rows.
//      - Hashes NOT found must be source-only; their keys are requested via
//        a feedback message containing the unresolved hashes.
//   3. Source looks up each requested hash in its own map and sends the keys.
//   4. Verifier appends those keys and finishes.
//
//   If every differing hash belongs to the verifier's dataset, no feedback is
//   sent and the protocol completes in one round.

#include "agent.hpp"
#include "datasource.hpp"
#include "pinsketch_agents.hpp"
#include "wire_format.h"
#include "minisketch.h"
#include "xxhash.h"

#include <cassert>
#include <iostream>
#include <vector>

// ── Helpers ───────────────────────────────────────────────────────────────

// Hash a row key down to a field element in GF(2^bits).
// Returns at least 1 because minisketch treats 0 as a no-op.
static uint64_t toFieldElement(const std::string& key, uint32_t bits) {
    uint64_t h = XXH64(key.data(), key.size(), 0x9e3779b97f4a7c15ULL);
    if (bits < 64) h &= (1ULL << bits) - 1;
    return h ? h : 1;
}

// ── Source ────────────────────────────────────────────────────────────────

PinsketchSource::PinsketchSource(uint32_t bits, size_t capacity)
    : bits_(bits), capacity_(capacity) {}

void PinsketchSource::init(const DbConfig& cfg) {
    Minisketch sketch(bits_, 0, capacity_);
    RowStream stream(cfg.connStr, cfg.query, cfg.bad);
    stream.forEach([&](const Row& row) {
        std::string key = rowKey(row);
        uint64_t h = toFieldElement(key, bits_);
        hashToKey_[h] = key;
        sketch.Add(h);
    });

    auto raw = sketch.Serialize();
    sketchMsg_.assign(
        reinterpret_cast<const std::byte*>(raw.data()),
        reinterpret_cast<const std::byte*>(raw.data() + raw.size()));
}

Message PinsketchSource::nextMessage() {
    if (!sentSketch_) {
        sentSketch_ = true;
        return sketchMsg_;
    }

    // Round 2: send key strings for the hashes the verifier couldn't resolve.
    Message reply;
    w64(reply, unknownHashes_.size());
    for (uint64_t h : unknownHashes_) {
        auto it = hashToKey_.find(h);
        w64(reply, h);
        if (it != hashToKey_.end()) {
            w32(reply, static_cast<uint32_t>(it->second.size()));
            for (char c : it->second) reply.push_back(std::byte(c));
        } else {
            // Hash not found — shouldn't happen in a correct run, but be safe.
            w32(reply, 0);
        }
    }
    done_ = true;
    return reply;
}

void PinsketchSource::handleResponse(const Message& feedback) {
    size_t pos = 0;
    uint64_t count = r64(feedback, pos);
    unknownHashes_.resize(static_cast<size_t>(count));
    for (size_t i = 0; i < static_cast<size_t>(count); i++)
        unknownHashes_[i] = r64(feedback, pos);
    if (count == 0) done_ = true;
}

bool PinsketchSource::done() const { return done_; }

// ── Verifier ──────────────────────────────────────────────────────────────

PinsketchVerifier::PinsketchVerifier(uint32_t bits, size_t capacity)
    : bits_(bits), capacity_(capacity), localSketch_(bits, 0, capacity) {}

void PinsketchVerifier::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query, cfg.bad);
    stream.forEach([&](const Row& row) {
        std::string key = rowKey(row);
        uint64_t h = toFieldElement(key, bits_);
        hashToKey_[h] = key;
        localSketch_.Add(h);
    });
}

std::optional<Message> PinsketchVerifier::process(const Message& msg) {
    if (!receivedSketch_) {
        receivedSketch_ = true;

        // Deserialize source sketch into a fresh Minisketch of the same size.
        size_t sketchBytes = localSketch_.GetSerializedSize();
        if (msg.size() < sketchBytes) {
            std::cerr << "[Pinsketch] Message too short (got " << msg.size()
                      << " bytes, need " << sketchBytes << ")\n";
            differences_.emplace_back("__PINSKETCH_SHORT_MSG__");
            done_ = true;
            return std::nullopt;
        }
        std::vector<unsigned char> raw(sketchBytes);
        for (size_t i = 0; i < sketchBytes; i++)
            raw[i] = static_cast<unsigned char>(msg[i]);

        Minisketch srcSketch(bits_, 0, capacity_);
        srcSketch.Deserialize(raw);

        // Merge: srcSketch ⊕ localSketch_ encodes the symmetric difference.
        srcSketch.Merge(localSketch_);

        std::vector<uint64_t> decoded(capacity_);
        if (!srcSketch.Decode(decoded)) {
            std::cerr << "[Pinsketch] Decode failed — symmetric difference exceeds "
                      << "capacity (" << capacity_ << "). Increase capacity.\n";
            differences_.emplace_back("__PINSKETCH_DECODE_FAILED__");
            done_ = true;
            return std::nullopt;
        }

        // Resolved vs. unresolved: verifier-only hashes are in our map.
        std::vector<uint64_t> unknownHashes;
        for (uint64_t h : decoded) {
            auto it = hashToKey_.find(h);
            if (it != hashToKey_.end())
                differences_.push_back(it->second);
            else
                unknownHashes.push_back(h);
        }

        if (unknownHashes.empty()) {
            done_ = true;
            return std::nullopt;
        }

        // Ask the source for the actual keys of unresolved (source-only) hashes.
        Message feedback;
        w64(feedback, unknownHashes.size());
        for (uint64_t h : unknownHashes) w64(feedback, h);
        return feedback;
    }

    // Round 2: receive key strings from source.
    size_t pos = 0;
    uint64_t count = r64(msg, pos);
    for (uint64_t i = 0; i < count; i++) {
        uint64_t h    = r64(msg, pos);
        uint32_t klen = r32(msg, pos);
        (void)h;
        std::string key(klen, '\0');
        for (uint32_t j = 0; j < klen; j++) key[j] = char(static_cast<uint8_t>(msg[pos++]));
        if (klen > 0) differences_.push_back(std::move(key));
    }
    done_ = true;
    return std::nullopt;
}

bool PinsketchVerifier::done() const { return done_; }

ReconciliationResult PinsketchVerifier::result() const { return {differences_}; }
