// methods/PSR/psr_source.cpp
//
// Practical Set Reconciliation (PSR).
// Minsky & Trachtenberg, "Practical Set Reconciliation", Allerton 2002.
//
// PSR partitions the element space so each partition has ≤ mbar differences,
// then applies CPI independently to each partition.  This cuts per-partition
// polynomial degree from O(d) to O(mbar) and total arithmetic from O(d²) to
// O(d·mbar).  With mbar = ⌈√d⌉ the total work is O(d^1.5).
//
// Wire format
//   Round 1  src→ver
//     [4B mbar][4B numPartitions]
//     per partition: [4B srcSize][{2·mbar+1} × 8B evals at x=1..2·mbar+1]
//
//   Round 2  ver→src
//     [4B numPartitions]
//     per partition: [4B coeff_count][coeff_count × 8B N_p coefficients]
//
//   Round 3  src→ver
//     [4B count] per key: [4B len][len bytes key]

#include "psr_agents.hpp"
#include "agent.hpp"
#include "datasource.hpp"
#include "poly_arith.h"
#include "wire_format.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <unordered_set>
#include <vector>

// ── Row-key hashing → Z_P element ────────────────────────────────────────

static constexpr uint64_t PSR_HASH_SEED = 0xbeef5a1ad1ffc5a1ULL;

static uint64_t hashKey(const std::string& s) {
    uint64_t h = PSR_HASH_SEED ^ (static_cast<uint64_t>(s.size()) * 2654435761ULL);
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; }
    h %= P;
    return (h == 0) ? (P - 1) : h;
}

// ── Partition assignment: map h ∈ [1, P−1] uniformly to [0, k−1] ─────────

static int partitionOf(uint64_t h, int k) {
    return static_cast<int>((__uint128_t)h * static_cast<uint64_t>(k) / P);
}

// ═══════════════════════════════════════════════════════════════════════════
// § 8  PSRSource
// ═══════════════════════════════════════════════════════════════════════════

PSRSource::PSRSource(int maxDiff, int mbar)
    : maxDiff_(maxDiff), mbar_(mbar) {}

void PSRSource::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query, cfg.bad);
    stream.forEach([&](const Row& row) {
        std::string k = rowKey(row);
        uint64_t    h = hashKey(k);
        if (hashToKey_.emplace(h, std::move(k)).second)
            elements_.push_back(h);
    });
}

Message PSRSource::nextMessage() {
    if (round_ == 0) {
        numPartitions_ = std::max(1, static_cast<int>(
            std::ceil(2.0 * maxDiff_ / mbar_)));
        int nSamples   = 2 * mbar_ + 1;

        std::vector<std::vector<uint64_t>> parts(numPartitions_);
        for (uint64_t h : elements_)
            parts[partitionOf(h, numPartitions_)].push_back(h);

        Message msg;
        w32(msg, static_cast<uint32_t>(mbar_));
        w32(msg, static_cast<uint32_t>(numPartitions_));
        for (int p = 0; p < numPartitions_; ++p) {
            w32(msg, static_cast<uint32_t>(parts[p].size()));
            for (int i = 1; i <= nSamples; ++i)
                w64(msg, evalCharPoly(parts[p], static_cast<uint64_t>(i)));
        }
        ++round_;
        return msg;
    }
    ++round_;
    return round2Msg_;
}

void PSRSource::handleResponse(const Message& feedback) {
    size_t   pos            = 0;
    uint32_t numPartitions  = r32(feedback, pos);

    // Read the N polynomial for each partition; test every source element
    // against the N polynomial of its own partition to find src\ver elements.
    std::vector<Poly> Npolys(numPartitions);
    for (uint32_t p = 0; p < numPartitions; ++p) {
        uint32_t nc = r32(feedback, pos);
        Npolys[p].resize(nc);
        for (uint32_t k = 0; k < nc; ++k)
            Npolys[p][k] = r64(feedback, pos);
    }

    std::vector<std::string> aMinusB;
    for (uint64_t h : elements_) {
        int p = partitionOf(h, static_cast<int>(numPartitions));
        if (evalPoly(Npolys[p], h) == 0) {
            auto it = hashToKey_.find(h);
            if (it != hashToKey_.end())
                aMinusB.push_back(it->second);
        }
    }

    round2Msg_.clear();
    w32(round2Msg_, static_cast<uint32_t>(aMinusB.size()));
    for (const auto& k : aMinusB) {
        w32(round2Msg_, static_cast<uint32_t>(k.size()));
        for (char c : k) round2Msg_.push_back(std::byte(c));
    }
}

bool PSRSource::done() const { return round_ >= 2; }

// ═══════════════════════════════════════════════════════════════════════════
// § 9  PSRVerifier
// ═══════════════════════════════════════════════════════════════════════════

PSRVerifier::PSRVerifier() {}

void PSRVerifier::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query, cfg.bad);
    stream.forEach([&](const Row& row) {
        std::string k = rowKey(row);
        if (localKeySet_.insert(k).second) {
            uint64_t h = hashKey(k);
            elements_.push_back(h);
            hashToKey_.emplace(h, std::move(k));
        }
    });
}

std::optional<Message> PSRVerifier::process(const Message& msg) {
    return (round_ == 0) ? processRound1(msg) : processRound2(msg);
}

std::optional<Message> PSRVerifier::processRound1(const Message& msg) {
    ++round_;
    size_t pos          = 0;
    int    mbar         = static_cast<int>(r32(msg, pos));
    int    numPartitions = static_cast<int>(r32(msg, pos));
    int    nSamples     = 2 * mbar + 1;

    // Build verifier's per-partition element lists
    std::vector<std::vector<uint64_t>> verParts(numPartitions);
    for (uint64_t h : elements_)
        verParts[partitionOf(h, numPartitions)].push_back(h);

    // Fixed sample points {1, …, 2·mbar+1} — same on both sides
    std::vector<uint64_t> xs(static_cast<size_t>(nSamples));
    for (int i = 0; i < nSamples; ++i) xs[static_cast<size_t>(i)] = static_cast<uint64_t>(i + 1);

    // Build response: one N polynomial per partition
    Message feedback;
    w32(feedback, static_cast<uint32_t>(numPartitions));

    static const Poly kIdentity = {1};  // N = 1 → no roots → no src\ver in partition

    for (int p = 0; p < numPartitions; ++p) {
        uint32_t srcSize = r32(msg, pos);
        std::vector<uint64_t> srcEvals(static_cast<size_t>(nSamples));
        for (int i = 0; i < nSamples; ++i)
            srcEvals[static_cast<size_t>(i)] = r64(msg, pos);

        int verSize = static_cast<int>(verParts[p].size());
        int d       = static_cast<int>(srcSize) - verSize;

        if (std::abs(d) > mbar) {
            std::cerr << "[PSR] partition " << p << ": |d|=" << std::abs(d)
                      << " > mbar=" << mbar << ", partition overflow\n";
            w32(feedback, static_cast<uint32_t>(kIdentity.size()));
            for (uint64_t c : kIdentity) w64(feedback, c);
            continue;
        }

        // Evaluate verifier's characteristic polynomial at the sample points
        std::vector<uint64_t> verEvals(static_cast<size_t>(nSamples));
        for (int i = 0; i < nSamples; ++i)
            verEvals[static_cast<size_t>(i)] =
                evalCharPoly(verParts[p], xs[static_cast<size_t>(i)]);

        // Point-wise ratios  r_i = χ_src(x_i) / χ_ver(x_i)
        std::vector<uint64_t> rs(static_cast<size_t>(nSamples));
        bool collision = false;
        for (int i = 0; i < nSamples; ++i) {
            if (verEvals[static_cast<size_t>(i)] == 0) {
                // A verifier element equals a sample point (astronomically unlikely)
                std::cerr << "[PSR] partition " << p << ": eval collision at x=" << xs[static_cast<size_t>(i)] << "\n";
                collision = true;
                break;
            }
            rs[static_cast<size_t>(i)] = mulp(srcEvals[static_cast<size_t>(i)],
                                              invp(verEvals[static_cast<size_t>(i)]));
        }
        if (collision) {
            w32(feedback, static_cast<uint32_t>(kIdentity.size()));
            for (uint64_t c : kIdentity) w64(feedback, c);
            continue;
        }

        Poly N, D;
        try {
            cauchyRationalInterp(xs, rs, mbar, N, D);
        } catch (const std::exception& e) {
            std::cerr << "[PSR] partition " << p << ": interpolation failed: " << e.what() << "\n";
            w32(feedback, static_cast<uint32_t>(kIdentity.size()));
            for (uint64_t c : kIdentity) w64(feedback, c);
            continue;
        }

        // ver\src: verifier elements in this partition that are roots of D
        for (uint64_t h : verParts[p])
            if (evalPoly(D, h) == 0) {
                auto it = hashToKey_.find(h);
                if (it != hashToKey_.end())
                    differences_.push_back(it->second);
            }

        // Send N to source so it can find src\ver
        w32(feedback, static_cast<uint32_t>(N.size()));
        for (uint64_t c : N) w64(feedback, c);
    }

    return feedback;
}

std::optional<Message> PSRVerifier::processRound2(const Message& msg) {
    ++round_;
    size_t   pos   = 0;
    uint32_t count = r32(msg, pos);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t len = r32(msg, pos);
        std::string key(len, '\0');
        for (char& c : key) c = static_cast<char>(msg[pos++]);
        if (localKeySet_.find(key) == localKeySet_.end())
            differences_.push_back(key);
    }
    done_ = true;
    return std::nullopt;
}

bool PSRVerifier::done() const { return done_; }
ReconciliationResult PSRVerifier::result() const { return { differences_ }; }
