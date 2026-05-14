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

#include <cassert>
#include <iostream>
#include <stdexcept>
#include <unordered_set>
#include <vector>
#include <utility>

// ═══════════════════════════════════════════════════════════════════════════
// § 1  Prime-field arithmetic  (Z_P,  P = 2^61 − 1)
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
    if (a == 0) throw std::runtime_error("CPI: field inversion of zero");
    return powp(a, P - 2);
}

// ═══════════════════════════════════════════════════════════════════════════
// § 2  Row-key hashing → Z_P element
// ═══════════════════════════════════════════════════════════════════════════

static constexpr uint64_t CPI_HASH_SEED = 0xdeadbeef13579aceULL;

static uint64_t hashKey(const std::string& s) {
    uint64_t h = CPI_HASH_SEED ^ (static_cast<uint64_t>(s.size()) * 2654435761ULL);
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; }
    h %= P;
    return (h == 0) ? (P - 1) : h;
}

// ═══════════════════════════════════════════════════════════════════════════
// § 3  Polynomial arithmetic over Z_P
// ═══════════════════════════════════════════════════════════════════════════

using Poly = std::vector<uint64_t>;

// Remove trailing zeros; keep at least one element.
static void normPoly(Poly& p) {
    while (p.size() > 1 && p.back() == 0) p.pop_back();
}
static bool isZeroPoly(const Poly& p) {
    return p.empty() || (p.size() == 1 && p[0] == 0);
}
static int degPoly(const Poly& p) { return static_cast<int>(p.size()) - 1; }

// Horner evaluation.
static uint64_t evalPoly(const Poly& p, uint64_t x) {
    if (p.empty()) return 0;
    uint64_t v = p.back();
    for (int i = static_cast<int>(p.size()) - 2; i >= 0; --i)
        v = addp(mulp(v, x), p[i]);
    return v;
}

// Multiply each coefficient by scalar c.
static void scalePolyInPlace(Poly& p, uint64_t c) {
    for (auto& v : p) v = mulp(v, c);
}

// Make polynomial monic in-place.
static void makeMonicInPlace(Poly& p) {
    if (p.empty() || p.back() == 0 || p.back() == 1) return;
    uint64_t inv = invp(p.back());
    scalePolyInPlace(p, inv);
}

// A[i] -= B[i] for all i, extending A if needed.
static void subPolyInPlace(Poly& A, const Poly& B) {
    if (A.size() < B.size()) A.resize(B.size(), 0);
    for (size_t i = 0; i < B.size(); ++i)
        A[i] = subp(A[i], B[i]);
    normPoly(A);
}

// C = A * B.
static Poly mulPoly(const Poly& A, const Poly& B) {
    if (isZeroPoly(A) || isZeroPoly(B)) return {0};
    Poly C(A.size() + B.size() - 1, 0);
    for (size_t i = 0; i < A.size(); ++i)
        for (size_t j = 0; j < B.size(); ++j)
            C[i + j] = addp(C[i + j], mulp(A[i], B[j]));
    normPoly(C);
    return C;
}

// Euclidean division: A = Q·B + R  (degR < degB).
// Returns Q; puts remainder into R_out.
static Poly divModPoly(const Poly& A, const Poly& B, Poly& R_out) {
    if (isZeroPoly(B)) throw std::runtime_error("CPI: poly division by zero");
    int degB = degPoly(B);
    if (degPoly(A) < degB) {
        R_out = A; normPoly(R_out);
        return {0};
    }
    Poly R = A;
    int  degQ = degPoly(A) - degB;
    Poly Q(static_cast<size_t>(degQ + 1), 0);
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

// GCD of two polynomials; result is monic.
static Poly gcdPoly(Poly A, Poly B) {
    normPoly(A); normPoly(B);
    while (!isZeroPoly(B)) {
        Poly rem;
        divModPoly(A, B, rem);  // discard quotient
        A = std::move(B);
        B = std::move(rem);
        normPoly(B);
    }
    makeMonicInPlace(A);
    return A;
}

// ═══════════════════════════════════════════════════════════════════════════
// § 4  Characteristic polynomial evaluation
// ═══════════════════════════════════════════════════════════════════════════

static uint64_t evalCharPoly(const std::vector<uint64_t>& elems, uint64_t x) {
    uint64_t v = 1;
    for (uint64_t e : elems) v = mulp(v, subp(x, e));
    return v;
}

// ═══════════════════════════════════════════════════════════════════════════
// § 5  Cauchy rational interpolation
// ═══════════════════════════════════════════════════════════════════════════
//
// Given 2d+1 pairs (xs[i], rs[i]) where rs[i] = N(xs[i])/D(xs[i])
// with deg(N)+deg(D) ≤ d, recover N and D (monic denominator).
//
// Algorithm:
//   1. Lagrange-interpolate the rs values → R(x),  deg(R) ≤ 2d
//   2. W(x) = ∏(x − xs[i]),               deg(W) = 2d+1
//   3. Extended GCD of (W, R): stop when deg(remainder) ≤ d
//   4. Divide both outputs by their polynomial GCD to get the reduced pair.

static Poly buildNodePoly(const std::vector<uint64_t>& xs) {
    Poly W = {1};
    for (uint64_t xi : xs) {
        // W = W * (t − xi)
        Poly f = { subp(0, xi), 1 };
        W = mulPoly(W, f);
    }
    return W;
}

// Lagrange interpolation given the precomputed node polynomial W.
static Poly lagrangeInterp(const std::vector<uint64_t>& xs,
                           const std::vector<uint64_t>& ys,
                           const Poly& W)
{
    int    n = static_cast<int>(xs.size());
    Poly   R(static_cast<size_t>(n), 0);

    for (int i = 0; i < n; ++i) {
        uint64_t yi = ys[static_cast<size_t>(i)];
        if (yi == 0) continue;

        // Wi = W / (t − xs[i])
        Poly divisor = { subp(0, xs[static_cast<size_t>(i)]), 1 };
        Poly rem;
        Poly Wi = divModPoly(W, divisor, rem);

        uint64_t ci = evalPoly(Wi, xs[static_cast<size_t>(i)]);
        if (ci == 0) throw std::runtime_error("CPI: duplicate evaluation points");

        uint64_t scale = mulp(yi, invp(ci));

        // R += scale * Wi
        if (R.size() < Wi.size()) R.resize(Wi.size(), 0);
        for (size_t j = 0; j < Wi.size(); ++j)
            R[j] = addp(R[j], mulp(scale, Wi[j]));
    }
    normPoly(R);
    return R;
}

// Recover numerator N and denominator D from 2d+1 point-wise evaluations
// of the rational function N/D.  Both outputs are placed in N_out, D_out.
static void cauchyRationalInterp(
    const std::vector<uint64_t>& xs,
    const std::vector<uint64_t>& rs,
    int d,
    Poly& N_out,
    Poly& D_out)
{
    assert(static_cast<int>(xs.size()) == 2 * d + 1);

    Poly W = buildNodePoly(xs);
    Poly R = lagrangeInterp(xs, rs, W);

    // Extended GCD on (W, R): track cofactor t for R only.
    // Invariant: r_k = u_k*W + t_k*R
    Poly r0 = W;
    Poly r1 = R;
    Poly t0 = {0};
    Poly t1 = {1};

    while (degPoly(r1) > d) {
        if (isZeroPoly(r1))
            throw std::runtime_error(
                "CPI: zero remainder in extended GCD — "
                "likely an element hashes to an evaluation point");

        // r2 = r0 mod r1,  t2 = t0 − q*t1
        Poly rem;
        Poly q = divModPoly(r0, r1, rem);
        normPoly(rem);

        Poly qt1 = mulPoly(q, t1);
        subPolyInPlace(t0, qt1);   // t0 = t0 − q*t1
        normPoly(t0);

        r0 = std::move(r1);
        r1 = std::move(rem);
        t0.swap(t1);               // rotate: new (t0,t1) = old (t1,t0_modified)
    }

    // r1 = N_raw,  t1 = D_raw  (both may share a common polynomial factor)
    Poly g = gcdPoly(r1, t1);

    Poly remN, remD;
    N_out = divModPoly(r1, g, remN);
    D_out = divModPoly(t1, g, remD);
    normPoly(N_out);
    normPoly(D_out);

    // Make D_out monic; scale N_out by the same factor.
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
// § 7  CPISource
// ═══════════════════════════════════════════════════════════════════════════

CPISource::CPISource(int maxDiff) : maxDiff_(maxDiff) {}

void CPISource::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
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
    RowStream stream(cfg.connStr, cfg.query);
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
