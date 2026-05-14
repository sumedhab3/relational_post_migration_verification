// methods/rbsr/rbsr_source.cpp
//
// Range-Based Set Reconciliation (RBSR).
// Based on: Aljoscha Meyer, "Range-Based Set Reconciliation", arXiv:2212.13567
//
// Protocol overview (Source drives, Verifier responds):
//
//   Round N — Source sends for each pending range:
//     FINGERPRINT  the source's fingerprint for that range
//     ELEMENTS     the source's element list for that range (leaf ranges)
//
//   Round N — Verifier replies for each received range:
//     SKIP          fingerprints matched; range is fully reconciled
//     WANT_ELEMENTS fingerprints differ but range is small; send elements
//     SPLIT         fingerprints differ; here are my fingerprints for
//                   sub-ranges — compare against yours and recurse
//
//   When the source has no more pending ranges it sends a 0-item message.
//   The verifier marks itself done on receipt.
//
// Fingerprint scheme: 128-bit XOR accumulator (two independent FNV-1a seeds)
// plus an explicit count field.  Collision probability ≈ 1/2^128 per range.

#include "agent.hpp"
#include "datasource.hpp"
#include "rbsr_agents.hpp"

#include <algorithm>
#include <cassert>
#include <stdexcept>
#include <string>
#include <vector>

// ── Hash ─────────────────────────────────────────────────────────────────────

static constexpr uint64_t RBSR_SEED1 = 0x517cc1b727220a95ULL;
static constexpr uint64_t RBSR_SEED2 = 0xd6e8feb86659fd93ULL;

static uint64_t fnv1a64(const std::string& s, uint64_t seed) {
    uint64_t h = seed ^ 14695981039346656037ULL;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; }
    return h;
}

// ── Fingerprint ───────────────────────────────────────────────────────────────

struct Fingerprint {
    uint64_t lo    = 0;   // XOR of fnv1a(element, SEED1) for all elements in range
    uint64_t hi    = 0;   // XOR of fnv1a(element, SEED2) for all elements in range
    uint64_t count = 0;   // number of elements in range

    bool operator==(const Fingerprint& o) const noexcept {
        return lo == o.lo && hi == o.hi && count == o.count;
    }
};

// ── Wire encoding helpers (little-endian) ─────────────────────────────────────

static void wU8(Message& b, uint8_t v) {
    b.push_back(std::byte(v));
}
static void wU32(Message& b, uint32_t v) {
    for (int i = 0; i < 4; i++) b.push_back(std::byte((v >> (8*i)) & 0xFF));
}
static void wU64(Message& b, uint64_t v) {
    for (int i = 0; i < 8; i++) b.push_back(std::byte((v >> (8*i)) & 0xFF));
}
static void wStr(Message& b, const std::string& s) {
    wU32(b, static_cast<uint32_t>(s.size()));
    for (unsigned char c : s) b.push_back(std::byte(c));
}
static void wFP(Message& b, const Fingerprint& fp) {
    wU64(b, fp.lo); wU64(b, fp.hi); wU64(b, fp.count);
}

static uint8_t rU8(const Message& b, size_t& p) {
    return static_cast<uint8_t>(b[p++]);
}
static uint32_t rU32(const Message& b, size_t& p) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v |= (static_cast<uint32_t>(b[p++]) << (8*i));
    return v;
}
static uint64_t rU64(const Message& b, size_t& p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (static_cast<uint64_t>(b[p++]) << (8*i));
    return v;
}
static std::string rStr(const Message& b, size_t& p) {
    uint32_t len = rU32(b, p);
    std::string s(reinterpret_cast<const char*>(&b[p]), len);
    p += len;
    return s;
}
static Fingerprint rFP(const Message& b, size_t& p) {
    Fingerprint fp;
    fp.lo = rU64(b, p); fp.hi = rU64(b, p); fp.count = rU64(b, p);
    return fp;
}

// ── Message type tags ─────────────────────────────────────────────────────────

static constexpr uint8_t T_SKIP          = 0;
static constexpr uint8_t T_FINGERPRINT   = 1;
static constexpr uint8_t T_ELEMENTS      = 2;
static constexpr uint8_t T_WANT_ELEMENTS = 3;
static constexpr uint8_t T_SPLIT         = 4;

// ── Range helpers ─────────────────────────────────────────────────────────────

// First index in sorted `elems` that is >= lo_str.  "" means index 0 (no lower bound).
static size_t loIdx(const std::vector<std::string>& elems, const std::string& lo_str) {
    if (lo_str.empty()) return 0;
    return static_cast<size_t>(
        std::lower_bound(elems.begin(), elems.end(), lo_str) - elems.begin());
}

// First index in sorted `elems` that is >= hi_str.  "" means elems.size() (no upper bound).
static size_t hiIdx(const std::vector<std::string>& elems, const std::string& hi_str) {
    if (hi_str.empty()) return elems.size();
    return static_cast<size_t>(
        std::lower_bound(elems.begin(), elems.end(), hi_str) - elems.begin());
}

// O(1) range fingerprint using precomputed prefix-XOR tables.
// prefix_lo[i] = XOR of fnv(elem, SEED1) for elems[0..i).
// fingerprint(lo, hi).lo = prefix_lo[hi] XOR prefix_lo[lo], which cancels
// everything outside [lo, hi) and leaves exactly the XOR over that range.
static Fingerprint fingerprint(const std::vector<uint64_t>& prefix_lo,
                               const std::vector<uint64_t>& prefix_hi,
                               size_t lo, size_t hi) {
    return { prefix_lo[hi] ^ prefix_lo[lo],
             prefix_hi[hi] ^ prefix_hi[lo],
             hi - lo };
}

// ── Sub-range splitting ───────────────────────────────────────────────────────

struct SubRange {
    std::string lo, hi;
    Fingerprint fp;
};

// Split the range [lo_str, hi_str) into up to `n` equal-count sub-ranges.
// Each sub-range boundary is the actual element value that starts the next bucket,
// so both parties can reproduce the same boundaries via binary search.
static std::vector<SubRange> splitRange(
        const std::vector<std::string>& elems,
        const std::vector<uint64_t>& prefix_lo,
        const std::vector<uint64_t>& prefix_hi,
        const std::string& lo_str, const std::string& hi_str, int n) {

    size_t lo = loIdx(elems, lo_str);
    size_t hi = hiIdx(elems, hi_str);
    size_t count = hi - lo;

    // Clamp to at most `count` buckets (can't split finer than one element each).
    size_t buckets = std::min(static_cast<size_t>(n), count);
    if (buckets == 0) {
        // Empty range — return a single empty sub-range so the caller can send
        // an empty element list and let the verifier record any local elements
        // in that range as differences.
        return {{ lo_str, hi_str, {} }};
    }

    std::vector<SubRange> subs;
    subs.reserve(buckets);

    std::string cur_lo = lo_str;
    size_t cur_lo_idx  = lo;

    for (size_t b = 1; b <= buckets; b++) {
        size_t cur_hi_idx = lo + (count * b) / buckets;
        std::string cur_hi = (b == buckets) ? hi_str : elems[cur_hi_idx];

        subs.push_back({ cur_lo, cur_hi,
                         fingerprint(prefix_lo, prefix_hi, cur_lo_idx, cur_hi_idx) });

        cur_lo     = cur_hi;
        cur_lo_idx = cur_hi_idx;
    }
    return subs;
}

// ── RBSRSource ────────────────────────────────────────────────────────────────

RBSRSource::RBSRSource(int splitFactor, int leafThreshold)
    : leafThreshold_(leafThreshold) { (void)splitFactor; }

void RBSRSource::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) { elements_.push_back(rowKey(row)); });
    std::sort(elements_.begin(), elements_.end());
    elements_.erase(std::unique(elements_.begin(), elements_.end()), elements_.end());

    // Build prefix-XOR tables so every range fingerprint is O(1).
    prefix_lo_.resize(elements_.size() + 1, 0);
    prefix_hi_.resize(elements_.size() + 1, 0);
    for (size_t i = 0; i < elements_.size(); i++) {
        prefix_lo_[i+1] = prefix_lo_[i] ^ fnv1a64(elements_[i], RBSR_SEED1);
        prefix_hi_[i+1] = prefix_hi_[i] ^ fnv1a64(elements_[i], RBSR_SEED2);
    }

    pending_.push_back({ "", "", false });  // full range, send fingerprint first
}

Message RBSRSource::nextMessage() {
    Message msg;

    if (pending_.empty()) {
        done_ = true;
        wU32(msg, 0);   // 0-item message signals protocol complete
        return msg;
    }

    wU32(msg, static_cast<uint32_t>(pending_.size()));

    for (const auto& pr : pending_) {
        size_t lo = loIdx(elements_, pr.lo);
        size_t hi = hiIdx(elements_, pr.hi);

        if (!pr.sendElements) {
            wU8(msg, T_FINGERPRINT);
            wStr(msg, pr.lo);
            wStr(msg, pr.hi);
            wFP(msg, fingerprint(prefix_lo_, prefix_hi_, lo, hi));
        } else {
            wU8(msg, T_ELEMENTS);
            wStr(msg, pr.lo);
            wStr(msg, pr.hi);
            wU32(msg, static_cast<uint32_t>(hi - lo));
            for (size_t i = lo; i < hi; i++) wStr(msg, elements_[i]);
        }
    }

    pending_.clear();
    return msg;
}

void RBSRSource::handleResponse(const Message& feedback) {
    size_t pos = 0;
    uint32_t n = rU32(feedback, pos);

    for (uint32_t i = 0; i < n; i++) {
        uint8_t type    = rU8(feedback, pos);
        std::string lo  = rStr(feedback, pos);
        std::string hi  = rStr(feedback, pos);

        if (type == T_SKIP) {
            // Range matched or elements were exchanged — nothing more to do.

        } else if (type == T_WANT_ELEMENTS) {
            // Verifier wants our elements for this range.
            pending_.push_back({ lo, hi, true });

        } else if (type == T_SPLIT) {
            // Verifier split this range.  Compare each sub-fingerprint against ours;
            // queue only the sub-ranges where we disagree.
            uint32_t nsub = rU32(feedback, pos);
            for (uint32_t j = 0; j < nsub; j++) {
                std::string sub_lo  = rStr(feedback, pos);
                std::string sub_hi  = rStr(feedback, pos);
                Fingerprint their_fp = rFP(feedback, pos);

                size_t slo = loIdx(elements_, sub_lo);
                size_t shi = hiIdx(elements_, sub_hi);
                Fingerprint my_fp = fingerprint(prefix_lo_, prefix_hi_, slo, shi);

                if (!(my_fp == their_fp)) {
                    size_t cnt = shi - slo;
                    bool leaf  = (cnt <= static_cast<size_t>(leafThreshold_));
                    pending_.push_back({ sub_lo, sub_hi, leaf });
                }
                // Matching sub-ranges need no further work.
            }
        }
    }
}

bool RBSRSource::done() const { return done_; }

// ── RBSRVerifier ──────────────────────────────────────────────────────────────

RBSRVerifier::RBSRVerifier(int splitFactor, int leafThreshold)
    : splitFactor_(splitFactor), leafThreshold_(leafThreshold) {}

void RBSRVerifier::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) { elements_.push_back(rowKey(row)); });
    std::sort(elements_.begin(), elements_.end());
    elements_.erase(std::unique(elements_.begin(), elements_.end()), elements_.end());

    // Build prefix-XOR tables so every range fingerprint is O(1).
    prefix_lo_.resize(elements_.size() + 1, 0);
    prefix_hi_.resize(elements_.size() + 1, 0);
    for (size_t i = 0; i < elements_.size(); i++) {
        prefix_lo_[i+1] = prefix_lo_[i] ^ fnv1a64(elements_[i], RBSR_SEED1);
        prefix_hi_[i+1] = prefix_hi_[i] ^ fnv1a64(elements_[i], RBSR_SEED2);
    }
}

std::optional<Message> RBSRVerifier::process(const Message& msg) {
    size_t pos = 0;
    uint32_t n = rU32(msg, pos);

    if (n == 0) {
        // Source has exhausted its pending queue — protocol complete.
        done_ = true;
        return std::nullopt;
    }

    Message resp;
    wU32(resp, n);   // one response item per input item

    int needs_more = 0;

    for (uint32_t i = 0; i < n; i++) {
        uint8_t type   = rU8(msg, pos);
        std::string lo = rStr(msg, pos);
        std::string hi = rStr(msg, pos);

        if (type == T_FINGERPRINT) {
            size_t vlo = loIdx(elements_, lo);
            size_t vhi = hiIdx(elements_, hi);
            Fingerprint their_fp = rFP(msg, pos);
            Fingerprint my_fp    = fingerprint(prefix_lo_, prefix_hi_, vlo, vhi);

            if (my_fp == their_fp) {
                wU8(resp, T_SKIP);
                wStr(resp, lo);
                wStr(resp, hi);
            } else {
                size_t cnt = vhi - vlo;
                if (cnt <= static_cast<size_t>(leafThreshold_)) {
                    // Small range: ask source for its elements so we can diff.
                    wU8(resp, T_WANT_ELEMENTS);
                    wStr(resp, lo);
                    wStr(resp, hi);
                    needs_more++;
                } else {
                    // Large range: split on our side and send sub-fingerprints.
                    auto subs = splitRange(elements_, prefix_lo_, prefix_hi_, lo, hi, splitFactor_);
                    wU8(resp, T_SPLIT);
                    wStr(resp, lo);
                    wStr(resp, hi);
                    wU32(resp, static_cast<uint32_t>(subs.size()));
                    for (const auto& sub : subs) {
                        wStr(resp, sub.lo);
                        wStr(resp, sub.hi);
                        wFP(resp, sub.fp);
                    }
                    needs_more++;
                }
            }

        } else if (type == T_ELEMENTS) {
            // Source sent its element list for this range.
            // Merge-compare against our own sorted elements to find the diff.
            uint32_t nsrc = rU32(msg, pos);
            std::vector<std::string> src_elems;
            src_elems.reserve(nsrc);
            for (uint32_t j = 0; j < nsrc; j++) src_elems.push_back(rStr(msg, pos));

            size_t vlo = loIdx(elements_, lo);
            size_t vhi = hiIdx(elements_, hi);

            // Both src_elems and elements_[vlo..vhi) are sorted.
            size_t si = 0, vi = vlo;
            while (si < src_elems.size() && vi < vhi) {
                if      (src_elems[si] == elements_[vi]) { si++; vi++; }
                else if (src_elems[si]  < elements_[vi]) { differences_.push_back(src_elems[si++]); }
                else                                     { differences_.push_back(elements_[vi++]); }
            }
            while (si < src_elems.size()) differences_.push_back(src_elems[si++]);
            while (vi < vhi)              differences_.push_back(elements_[vi++]);

            wU8(resp, T_SKIP);
            wStr(resp, lo);
            wStr(resp, hi);
        }
    }

    if (needs_more == 0) {
        done_ = true;
        return std::nullopt;   // all ranges resolved; source ignores the all-SKIP response
    }
    return resp;
}

bool RBSRVerifier::done() const { return done_; }

ReconciliationResult RBSRVerifier::result() const { return { differences_ }; }
