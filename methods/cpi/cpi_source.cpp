// methods/cpi/cpi_source.cpp
//
// Characteristic Polynomial Interpolation (CPI) set-reconciliation.
// Paper: Minsky, Trachtenberg, Zippel — "Set Reconciliation With Nearly
//        Optimal Communication Complexity", IEEE Trans. Inf. Theory 2003.
//
// Protocol (two rounds):
//   Round 1  src→ver : 2·maxDiff+1 evaluations of χ_src at {1,…,2d+1}
//            ver→src : coefficients of the reduced numerator polynomial N(x)
//   Round 2  src→ver : row keys of elements in src \ ver
//
// The verifier finds ver\src locally (roots of reduced denominator D via
// testing every element it holds) and receives src\ver in round 2.
//
// Interpolation uses Cauchy rational interpolation:
//   1. Lagrange-interpolate the ratios r_i → R(x)
//   2. Extended GCD on (W, R) where W = ∏(x − x_i): stop at deg ≤ d
//   3. GCD of the resulting pair → reduced N, D

#include "cpi_agents.hpp"
#include "agent.hpp"
#include "datasource.hpp"
#include "poly_arith.h"
#include "wire_format.h"

#include <cassert>
#include <iostream>
#include <stdexcept>
#include <unordered_set>
#include <vector>
#include <utility>

// ── Row-key hashing → Z_P element ────────────────────────────────────────

static constexpr uint64_t CPI_HASH_SEED = 0xdeadbeef13579aceULL;

static uint64_t hashKey(const std::string& s) {
    uint64_t h = CPI_HASH_SEED ^ (static_cast<uint64_t>(s.size()) * 2654435761ULL);
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; }
    h %= P;
    return (h == 0) ? (P - 1) : h;
}

// ═══════════════════════════════════════════════════════════════════════════
// § 7  CPISource
// ═══════════════════════════════════════════════════════════════════════════

CPISource::CPISource(int maxDiff) : maxDiff_(maxDiff) {}

void CPISource::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query, cfg.bad);
    stream.forEach([&](const Row& row) {
        std::string k = rowKey(row);
        uint64_t    h = hashKey(k);
        elements_.push_back(h);
        hashToKey_.emplace(h, std::move(k));
    });
}

Message CPISource::nextMessage() {
    if (round_ == 0) {
        int     nEval = 2 * maxDiff_ + 1;
        Message msg;
        w32(msg, static_cast<uint32_t>(maxDiff_));
        for (int i = 0; i < nEval; ++i)
            w64(msg, evalCharPoly(elements_, static_cast<uint64_t>(i + 1)));
        ++round_;
        return msg;
    }
    ++round_;
    return round2Msg_;
}

void CPISource::handleResponse(const Message& feedback) {
    size_t   pos = 0;
    uint32_t nc  = r32(feedback, pos);
    Poly N(nc);
    for (uint32_t k = 0; k < nc; ++k) N[k] = r64(feedback, pos);

    // Keys in src whose hash is a root of N(x)
    round2Msg_.clear();
    std::vector<std::string> aMinusB;
    for (uint64_t h : elements_)
        if (evalPoly(N, h) == 0) {
            auto it = hashToKey_.find(h);
            if (it != hashToKey_.end())
                aMinusB.push_back(it->second);
        }

    w32(round2Msg_, static_cast<uint32_t>(aMinusB.size()));
    for (const auto& k : aMinusB) {
        w32(round2Msg_, static_cast<uint32_t>(k.size()));
        for (char c : k) round2Msg_.push_back(std::byte(c));
    }
}

bool CPISource::done() const { return round_ >= 2; }

// ═══════════════════════════════════════════════════════════════════════════
// § 8  CPIVerifier
// ═══════════════════════════════════════════════════════════════════════════

CPIVerifier::CPIVerifier() {}

void CPIVerifier::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query, cfg.bad);
    stream.forEach([&](const Row& row) {
        std::string k = rowKey(row);
        uint64_t    h = hashKey(k);
        elements_.push_back(h);
        hashToKey_.emplace(h, k);
        localKeySet_.insert(std::move(k));
    });
}

std::optional<Message> CPIVerifier::process(const Message& msg) {
    return (round_ == 0) ? processRound1(msg) : processRound2(msg);
}

std::optional<Message> CPIVerifier::processRound1(const Message& msg) {
    ++round_;
    size_t pos = 0;
    int    d   = static_cast<int>(r32(msg, pos));
    int    n   = 2 * d + 1;

    std::vector<uint64_t> chiA(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) chiA[static_cast<size_t>(i)] = r64(msg, pos);

    // Evaluation points: 1, 2, …, 2d+1
    std::vector<uint64_t> xs(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) xs[static_cast<size_t>(i)] = static_cast<uint64_t>(i + 1);

    // Point-wise ratios r_i = χ_src(x_i) / χ_ver(x_i)
    std::vector<uint64_t> rs(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        uint64_t chiB = evalCharPoly(elements_, xs[static_cast<size_t>(i)]);
        if (chiB == 0) {
            std::cerr << "[CPI] Evaluation-point collision at x="
                      << xs[static_cast<size_t>(i)] << "\n";
            differences_.emplace_back("__CPI_EVAL_COLLISION__");
            done_ = true;
            Message fb; w32(fb, 1); w64(fb, 1); return fb;
        }
        rs[static_cast<size_t>(i)] = mulp(chiA[static_cast<size_t>(i)], invp(chiB));
    }

    Poly N_true, D_true;
    try {
        cauchyRationalInterp(xs, rs, d, N_true, D_true);
    } catch (const std::exception& e) {
        std::cerr << "[CPI] Interpolation failed: " << e.what() << '\n';
        differences_.emplace_back("__CPI_INTERPOLATION_FAILED__");
        done_ = true;
        Message fb; w32(fb, 1); w64(fb, 1); return fb;
    }

    // ver\src: elements b where D_true(hash(b)) == 0
    for (uint64_t h : elements_)
        if (evalPoly(D_true, h) == 0) {
            auto it = hashToKey_.find(h);
            if (it != hashToKey_.end()) differences_.push_back(it->second);
        }

    // Send N_true to source so it can find src\ver
    Message feedback;
    w32(feedback, static_cast<uint32_t>(N_true.size()));
    for (uint64_t c : N_true) w64(feedback, c);
    return feedback;
}

std::optional<Message> CPIVerifier::processRound2(const Message& msg) {
    ++round_;
    size_t   pos   = 0;
    uint32_t count = r32(msg, pos);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t len = r32(msg, pos);
        std::string key(len, '\0');
        for (char& c : key) c = static_cast<char>(msg[pos++]);
        // Accept only keys genuinely absent from verifier's local set
        if (localKeySet_.find(key) == localKeySet_.end())
            differences_.push_back(key);
    }
    done_ = true;
    return std::nullopt;
}

bool CPIVerifier::done() const { return done_; }
ReconciliationResult CPIVerifier::result() const { return { differences_ }; }
