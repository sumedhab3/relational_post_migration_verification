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

#include <cassert>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <unordered_set>
#include <vector>

// ═══════════════════════════════════════════════════════════════════════════
// § 1  Prime-field arithmetic  (Z_P,  P = 2^61 − 1, a Mersenne prime)
// ═══════════════════════════════════════════════════════════════════════════

static constexpr uint64_t P = (1ULL << 61) - 1;

static uint64_t addp(uint64_t a, uint64_t b) {
    a += b; if (a >= P) a -= P; return a;
}
static uint64_t subp(uint64_t a, uint64_t b) { return addp(a, P - b); }
static uint64_t mulp(uint64_t a, uint64_t b) {
    return static_cast<uint64_t>((__uint128_t)a * b % P);
}
static uint64_t powp(uint64_t base, uint64_t exp) {
    uint64_t r = 1; base %= P;
    for (; exp; exp >>= 1) { if (exp & 1) r = mulp(r, base); base = mulp(base, base); }
    return r;
}
static uint64_t invp(uint64_t a) {
    if (a == 0) throw std::runtime_error("PSR: field inversion of zero");
    return powp(a, P - 2);
}

// ═══════════════════════════════════════════════════════════════════════════
// § 2  Row-key hashing → Z_P element
// ═══════════════════════════════════════════════════════════════════════════

static constexpr uint64_t PSR_HASH_SEED = 0xbeef5a1ad1ffc5a1ULL;

static uint64_t hashKey(const std::string& s) {
    uint64_t h = PSR_HASH_SEED ^ (static_cast<uint64_t>(s.size()) * 2654435761ULL);
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; }
    h %= P;
    return (h == 0) ? (P - 1) : h;
}

// ═══════════════════════════════════════════════════════════════════════════
// § 3  Polynomial arithmetic over Z_P
// ═══════════════════════════════════════════════════════════════════════════

using Poly = std::vector<uint64_t>;

static void normPoly(Poly& p) {
    while (p.size() > 1 && p.back() == 0) p.pop_back();
}
static bool isZeroPoly(const Poly& p) {
    return p.empty() || (p.size() == 1 && p[0] == 0);
}
static int degPoly(const Poly& p) { return static_cast<int>(p.size()) - 1; }

static uint64_t evalPoly(const Poly& p, uint64_t x) {
    if (p.empty()) return 0;
    uint64_t v = p.back();
    for (int i = static_cast<int>(p.size()) - 2; i >= 0; --i)
        v = addp(mulp(v, x), p[i]);
    return v;
}

static void scalePolyInPlace(Poly& p, uint64_t c) {
    for (auto& v : p) v = mulp(v, c);
}
static void makeMonicInPlace(Poly& p) {
    if (p.empty() || p.back() == 0 || p.back() == 1) return;
    uint64_t inv = invp(p.back());
    scalePolyInPlace(p, inv);
}
static void subPolyInPlace(Poly& A, const Poly& B) {
    if (A.size() < B.size()) A.resize(B.size(), 0);
    for (size_t i = 0; i < B.size(); ++i)
        A[i] = subp(A[i], B[i]);
    normPoly(A);
}
static Poly mulPoly(const Poly& A, const Poly& B) {
    if (isZeroPoly(A) || isZeroPoly(B)) return {0};
    Poly C(A.size() + B.size() - 1, 0);
    for (size_t i = 0; i < A.size(); ++i)
        for (size_t j = 0; j < B.size(); ++j)
            C[i + j] = addp(C[i + j], mulp(A[i], B[j]));
    normPoly(C);
    return C;
}
static Poly divModPoly(const Poly& A, const Poly& B, Poly& R_out) {
    if (isZeroPoly(B)) throw std::runtime_error("PSR: poly division by zero");
    int degB = degPoly(B);
    if (degPoly(A) < degB) { R_out = A; normPoly(R_out); return {0}; }
    Poly     R = A;
    int      degQ = degPoly(A) - degB;
    Poly     Q(static_cast<size_t>(degQ + 1), 0);
    uint64_t invLead = invp(B.back());
    while (degPoly(R) >= degB && !isZeroPoly(R)) {
        int      dR    = degPoly(R);
        uint64_t ratio = mulp(R.back(), invLead);
        int      k     = dR - degB;
        Q[static_cast<size_t>(k)] = ratio;
        for (int i = 0; i <= degB; ++i)
            R[static_cast<size_t>(i + k)] =
                subp(R[static_cast<size_t>(i + k)],
                     mulp(ratio, B[static_cast<size_t>(i)]));
        normPoly(R);
    }
    normPoly(Q);
    R_out = std::move(R);
    return Q;
}
static Poly gcdPoly(Poly A, Poly B) {
    normPoly(A); normPoly(B);
    while (!isZeroPoly(B)) {
        Poly rem;
        divModPoly(A, B, rem);
        A = std::move(B);
        B = std::move(rem);
        normPoly(B);
    }
    makeMonicInPlace(A);
    return A;
}

// ═══════════════════════════════════════════════════════════════════════════
// § 4  Characteristic polynomial evaluation:  χ_S(x) = ∏_{e∈S} (x − e)
// ═══════════════════════════════════════════════════════════════════════════

static uint64_t evalCharPoly(const std::vector<uint64_t>& elems, uint64_t x) {
    uint64_t v = 1;
    for (uint64_t e : elems) v = mulp(v, subp(x, e));
    return v;
}

// ═══════════════════════════════════════════════════════════════════════════
// § 5  Cauchy rational interpolation
//
// Given 2d+1 pairs (xs[i], rs[i]) where rs[i] = N(xs[i])/D(xs[i]),
// deg(N)+deg(D) ≤ 2d, recover N and D (monic denominator).
//
// Algorithm: Lagrange-interpolate rs → R(x); extended GCD on (W, R) where
// W = ∏(x − xs[i]); stop when deg(remainder) ≤ d; GCD-reduce the result.
// ═══════════════════════════════════════════════════════════════════════════

static Poly buildNodePoly(const std::vector<uint64_t>& xs) {
    Poly W = {1};
    for (uint64_t xi : xs) {
        Poly f = { subp(0, xi), 1 };
        W = mulPoly(W, f);
    }
    return W;
}

static Poly lagrangeInterp(const std::vector<uint64_t>& xs,
                           const std::vector<uint64_t>& ys,
                           const Poly& W)
{
    int  n = static_cast<int>(xs.size());
    Poly R(static_cast<size_t>(n), 0);
    for (int i = 0; i < n; ++i) {
        uint64_t yi = ys[static_cast<size_t>(i)];
        if (yi == 0) continue;
        Poly divisor = { subp(0, xs[static_cast<size_t>(i)]), 1 };
        Poly rem;
        Poly Wi = divModPoly(W, divisor, rem);
        uint64_t ci = evalPoly(Wi, xs[static_cast<size_t>(i)]);
        if (ci == 0) throw std::runtime_error("PSR: duplicate evaluation points");
        uint64_t scale = mulp(yi, invp(ci));
        if (R.size() < Wi.size()) R.resize(Wi.size(), 0);
        for (size_t j = 0; j < Wi.size(); ++j)
            R[j] = addp(R[j], mulp(scale, Wi[j]));
    }
    normPoly(R);
    return R;
}

static void cauchyRationalInterp(
    const std::vector<uint64_t>& xs,
    const std::vector<uint64_t>& rs,
    int d,
    Poly& N_out,
    Poly& D_out)
{
    assert(static_cast<int>(xs.size()) == 2 * d + 1);

    Poly W  = buildNodePoly(xs);
    Poly R  = lagrangeInterp(xs, rs, W);
    Poly r0 = W,   r1 = R;
    Poly t0 = {0}, t1 = {1};

    while (degPoly(r1) > d) {
        if (isZeroPoly(r1))
            throw std::runtime_error("PSR: zero remainder in extended GCD");
        Poly rem;
        Poly q = divModPoly(r0, r1, rem);
        normPoly(rem);
        Poly qt1 = mulPoly(q, t1);
        subPolyInPlace(t0, qt1);
        normPoly(t0);
        r0 = std::move(r1);
        r1 = std::move(rem);
        t0.swap(t1);
    }

    Poly g = gcdPoly(r1, t1);
    Poly remN, remD;
    N_out = divModPoly(r1, g, remN);
    D_out = divModPoly(t1, g, remD);
    normPoly(N_out);
    normPoly(D_out);

    if (!isZeroPoly(D_out) && D_out.back() != 0 && D_out.back() != 1) {
        uint64_t inv = invp(D_out.back());
        scalePolyInPlace(D_out, inv);
        scalePolyInPlace(N_out, inv);
    }
}

// ═══════════════════════════════════════════════════════════════════════════
// § 6  Wire-format helpers  (little-endian)
// ═══════════════════════════════════════════════════════════════════════════

static void w32(Message& buf, uint32_t v) {
    for (int i = 0; i < 4; ++i) buf.push_back(std::byte((v >> (8*i)) & 0xFF));
}
static void w64(Message& buf, uint64_t v) {
    for (int i = 0; i < 8; ++i) buf.push_back(std::byte((v >> (8*i)) & 0xFF));
}
static uint32_t r32(const Message& buf, size_t& pos) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(buf[pos++]) << (8*i);
    return v;
}
static uint64_t r64(const Message& buf, size_t& pos) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(buf[pos++]) << (8*i);
    return v;
}

// ═══════════════════════════════════════════════════════════════════════════
// § 7  Partition assignment: map h ∈ [1, P−1] uniformly to [0, k−1]
// ═══════════════════════════════════════════════════════════════════════════

static int partitionOf(uint64_t h, int k) {
    return static_cast<int>((__uint128_t)h * static_cast<uint64_t>(k) / P);
}

// ═══════════════════════════════════════════════════════════════════════════
// § 8  PSRSource
// ═══════════════════════════════════════════════════════════════════════════

PSRSource::PSRSource(int maxDiff, int mbar)
    : maxDiff_(maxDiff), mbar_(mbar) {}

void PSRSource::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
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
    RowStream stream(cfg.connStr, cfg.query);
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
