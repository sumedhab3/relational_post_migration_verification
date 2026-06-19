// core_code/poly_arith.h
//
// Polynomial arithmetic over Z_P (P = 2^61 − 1, a Mersenne prime).
// Used by CPI and PSR for characteristic-polynomial set reconciliation.
#pragma once
#include <cassert>
#include <cstdint>
#include <stdexcept>
#include <vector>

// ── Prime-field arithmetic ────────────────────────────────────────────────

static constexpr uint64_t P = (1ULL << 61) - 1;

inline uint64_t addp(uint64_t a, uint64_t b) {
    a += b; if (a >= P) a -= P; return a;
}
inline uint64_t subp(uint64_t a, uint64_t b) { return addp(a, P - b); }
inline uint64_t mulp(uint64_t a, uint64_t b) {
    return static_cast<uint64_t>((__uint128_t)a * b % P);
}
inline uint64_t powp(uint64_t base, uint64_t exp) {
    uint64_t r = 1; base %= P;
    for (; exp; exp >>= 1) { if (exp & 1) r = mulp(r, base); base = mulp(base, base); }
    return r;
}
inline uint64_t invp(uint64_t a) {
    if (a == 0) throw std::runtime_error("poly_arith: field inversion of zero");
    return powp(a, P - 2);
}

// ── Polynomial arithmetic ─────────────────────────────────────────────────

using Poly = std::vector<uint64_t>;

inline void normPoly(Poly& p) {
    while (p.size() > 1 && p.back() == 0) p.pop_back();
}
inline bool isZeroPoly(const Poly& p) {
    return p.empty() || (p.size() == 1 && p[0] == 0);
}
inline int degPoly(const Poly& p) { return static_cast<int>(p.size()) - 1; }

inline uint64_t evalPoly(const Poly& p, uint64_t x) {
    if (p.empty()) return 0;
    uint64_t v = p.back();
    for (int i = static_cast<int>(p.size()) - 2; i >= 0; --i)
        v = addp(mulp(v, x), p[i]);
    return v;
}

inline void scalePolyInPlace(Poly& p, uint64_t c) {
    for (auto& v : p) v = mulp(v, c);
}
inline void makeMonicInPlace(Poly& p) {
    if (p.empty() || p.back() == 0 || p.back() == 1) return;
    scalePolyInPlace(p, invp(p.back()));
}
inline void subPolyInPlace(Poly& A, const Poly& B) {
    if (A.size() < B.size()) A.resize(B.size(), 0);
    for (size_t i = 0; i < B.size(); ++i)
        A[i] = subp(A[i], B[i]);
    normPoly(A);
}

inline Poly mulPoly(const Poly& A, const Poly& B) {
    if (isZeroPoly(A) || isZeroPoly(B)) return {0};
    Poly C(A.size() + B.size() - 1, 0);
    for (size_t i = 0; i < A.size(); ++i)
        for (size_t j = 0; j < B.size(); ++j)
            C[i + j] = addp(C[i + j], mulp(A[i], B[j]));
    normPoly(C);
    return C;
}

// Returns quotient; puts remainder in R_out.
inline Poly divModPoly(const Poly& A, const Poly& B, Poly& R_out) {
    if (isZeroPoly(B)) throw std::runtime_error("poly_arith: poly division by zero");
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

inline Poly gcdPoly(Poly A, Poly B) {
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

// ── Characteristic polynomial ─────────────────────────────────────────────

inline uint64_t evalCharPoly(const std::vector<uint64_t>& elems, uint64_t x) {
    uint64_t v = 1;
    for (uint64_t e : elems) v = mulp(v, subp(x, e));
    return v;
}

// ── Cauchy rational interpolation ─────────────────────────────────────────
//
// Given 2d+1 pairs (xs[i], rs[i]) where rs[i] = N(xs[i])/D(xs[i]),
// deg(N)+deg(D) ≤ 2d, recover N and D (monic denominator).

inline Poly buildNodePoly(const std::vector<uint64_t>& xs) {
    Poly W = {1};
    for (uint64_t xi : xs) {
        Poly f = { subp(0, xi), 1 };
        W = mulPoly(W, f);
    }
    return W;
}

inline Poly lagrangeInterp(const std::vector<uint64_t>& xs,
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
        if (ci == 0) throw std::runtime_error("poly_arith: duplicate evaluation points");
        uint64_t scale = mulp(yi, invp(ci));
        if (R.size() < Wi.size()) R.resize(Wi.size(), 0);
        for (size_t j = 0; j < Wi.size(); ++j)
            R[j] = addp(R[j], mulp(scale, Wi[j]));
    }
    normPoly(R);
    return R;
}

inline void cauchyRationalInterp(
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
            throw std::runtime_error(
                "poly_arith: zero remainder in extended GCD — "
                "likely an element hashes to an evaluation point");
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
