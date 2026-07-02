// methods/cuckoo/cuckoo_source.cpp
//
// Cuckoo Filter Set Reconciliation — symmetric, streaming design.
// See cuckoo_agents.hpp for the full protocol and accuracy description.

#include "agent.hpp"
#include "datasource.hpp"
#include "cuckoo_agents.hpp"

#include <cassert>
#include <iostream>
#include <stdexcept>
#include <vector>

// ─── Hash ─────────────────────────────────────────────────────────────────────

// FNV-1a 64-bit with an explicit starting seed.
static uint64_t cfHash(const char* data, size_t len, uint64_t seed) {
    uint64_t h = seed ^ 14695981039346656037ULL;
    for (size_t i = 0; i < len; i++) {
        h ^= static_cast<uint8_t>(data[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

static uint64_t cfHashStr(const std::string& s, uint64_t seed) {
    return cfHash(s.data(), s.size(), seed);
}

// ─── Helpers ──────────────────────────────────────────────────────────────────

// Smallest power of 2 >= v (minimum 1).
static size_t nextPow2(size_t v) {
    size_t p = 1;
    while (p < v) p <<= 1;
    return p;
}

// Compute numBuckets for a target 75 % load factor, rounded to next power of 2.
static size_t bucketsForCapacity(size_t n, int bucketSize) {
    if (n == 0) return 2;
    // Solve: n = 0.75 * numBuckets * bucketSize  →  numBuckets = n / (0.75*b)
    size_t min = (n * 4 + 3 * static_cast<size_t>(bucketSize) - 1) /
                 (3 * static_cast<size_t>(bucketSize));
    return nextPow2(std::max(min, size_t(2)));
}

// ─── CuckooFilter ─────────────────────────────────────────────────────────────
//
// Partial-key cuckoo hashing (Fan et al., 2014).
//
// numBuckets MUST be a power of 2.  This makes the alternate-bucket formula
// self-inverse without any masking:
//
//   altBucket(i, fp) = i XOR mix(fp)          (both values < m = 2^k)
//   altBucket(altBucket(i, fp), fp) = i  ✓   (XOR cancels exactly)
//
// Fingerprint value 0 is reserved for "empty slot"; fp=0 is mapped to 1.
// bitsPerFP must be in [4, 31] — 31 is the max that avoids shifting a uint32_t
// by its full width.

static constexpr uint64_t SEED_H   = 0x9e3779b97f4a7c15ULL;  // bucket index
static constexpr uint64_t SEED_FP  = 0x6c62272e07bb0142ULL;  // fingerprint
static constexpr int      MAX_KICK = 500;

class CuckooFilter {
public:
    CuckooFilter(size_t numBuckets, int bitsPerFP, int bucketSize)
        : m_(numBuckets), f_(bitsPerFP), b_(bucketSize),
          fpMask_((uint32_t(1) << f_) - 1u),
          table_(numBuckets * static_cast<size_t>(bucketSize), 0u)
    {
        assert((m_ & (m_ - 1)) == 0 && "numBuckets must be a power of 2");
        assert(f_ >= 4 && f_ <= 31 && "bitsPerFP must be in [4, 31]");
        assert(b_ >= 1 && b_ <= 8);
    }

    // Returns false only if the table is truly over-full after MAX_KICK kicks.
    bool insert(const std::string& key) {
        uint32_t fp = fpOf(key);
        size_t   i1 = bucket1(key);
        size_t   i2 = bucket2(i1, fp);

        if (trySlot(i1, fp) || trySlot(i2, fp)) return true;

        size_t i = i1;
        for (int n = 0; n < MAX_KICK; n++) {
            // Deterministic slot choice from current fp (no rng needed).
            int slot = static_cast<int>(
                (uint64_t(fp) * 2654435761ULL >> 32) % uint64_t(b_));
            uint32_t evicted       = table_[i * b_ + slot];
            table_[i * b_ + slot] = fp;
            fp = evicted;
            i  = bucket2(i, fp);
            if (trySlot(i, fp)) return true;
        }
        return false;
    }

    bool lookup(const std::string& key) const {
        uint32_t fp = fpOf(key);
        size_t   i1 = bucket1(key);
        size_t   i2 = bucket2(i1, fp);
        return bucketHas(i1, fp) || bucketHas(i2, fp);
    }

    // Wire format (all little-endian):
    //   [4B numBuckets][1B bitsPerFP][1B bucketSize]
    //   m * b entries, each ceil(f/8) bytes
    std::vector<std::byte> serialize() const {
        int fpBytes = (f_ + 7) / 8;
        std::vector<std::byte> buf;
        buf.reserve(6 + m_ * size_t(b_) * fpBytes);

        auto w32 = [&](uint32_t v) {
            for (int i = 0; i < 4; i++)
                buf.push_back(std::byte((v >> (8 * i)) & 0xFF));
        };
        w32(static_cast<uint32_t>(m_));
        buf.push_back(std::byte(uint8_t(f_)));
        buf.push_back(std::byte(uint8_t(b_)));

        for (size_t bi = 0; bi < m_; bi++)
            for (int s = 0; s < b_; s++) {
                uint32_t fp = table_[bi * b_ + s];
                for (int byte = 0; byte < fpBytes; byte++)
                    buf.push_back(std::byte((fp >> (8 * byte)) & 0xFF));
            }
        return buf;
    }

    static CuckooFilter deserialize(const std::vector<std::byte>& buf) {
        if (buf.size() < 6)
            throw std::runtime_error("CuckooFilter: buffer too short for header");

        size_t pos = 0;
        auto r32 = [&]() -> uint32_t {
            uint32_t v = 0;
            for (int i = 0; i < 4; i++)
                v |= uint32_t(buf[pos++]) << (8 * i);
            return v;
        };

        uint32_t m = r32();
        int f = int(buf[pos++]);
        int b = int(buf[pos++]);
        int fpBytes = (f + 7) / 8;

        size_t expected = 6 + size_t(m) * b * fpBytes;
        if (buf.size() < expected)
            throw std::runtime_error(
                "CuckooFilter: buffer too short (need " +
                std::to_string(expected) + ", have " +
                std::to_string(buf.size()) + ")");

        CuckooFilter cf(m, f, b);
        for (size_t bi = 0; bi < m; bi++)
            for (int s = 0; s < b; s++) {
                uint32_t fp = 0;
                for (int byte = 0; byte < fpBytes; byte++)
                    fp |= uint32_t(buf[pos++]) << (8 * byte);
                cf.table_[bi * b + s] = fp & cf.fpMask_;
            }
        return cf;
    }

private:
    size_t   m_;
    int      f_;
    int      b_;
    uint32_t fpMask_;
    std::vector<uint32_t> table_;  // m * b entries, row-major

    uint32_t fpOf(const std::string& key) const {
        uint32_t fp = uint32_t(cfHashStr(key, SEED_FP) >> 32) & fpMask_;
        return (fp == 0) ? 1u : fp;
    }

    size_t bucket1(const std::string& key) const {
        return cfHashStr(key, SEED_H) & (m_ - 1);
    }

    // Partial-key alternate bucket.  Since m is a power of 2 and both i and
    // mix(fp) are < m, XOR stays within [0, m-1] — no masking needed.
    size_t bucket2(size_t i, uint32_t fp) const {
        uint64_t h = uint64_t(fp) * 0x9e3779b97f4a7c15ULL;
        h ^= h >> 33;
        return i ^ (size_t(h) & (m_ - 1));
    }

    bool trySlot(size_t bucket, uint32_t fp) {
        for (int s = 0; s < b_; s++)
            if (table_[bucket * b_ + s] == 0) {
                table_[bucket * b_ + s] = fp;
                return true;
            }
        return false;
    }

    bool bucketHas(size_t bucket, uint32_t fp) const {
        for (int s = 0; s < b_; s++)
            if (table_[bucket * b_ + s] == fp) return true;
        return false;
    }
};

// ─── Build a CuckooFilter by streaming a dataset once ─────────────────────────
//
// To size the filter we need n (the element count) before building.  We make
// one pass over the query results into a temporary vector, build the filter,
// then immediately free the vector.  Peak extra memory during this function:
// O(n * avg_key_len).  After it returns, only the compact filter remains.

static CuckooFilter buildFilter(const DbConfig& cfg, int bitsPerFP, int bucketSize) {
    // Collect keys to count them (needed for filter sizing).
    std::vector<std::string> keys;
    {
        RowStream stream(cfg.connStr, cfg.query, cfg.bad);
        stream.forEach([&](const Row& row) { keys.push_back(rowKey(row)); });
    }

    size_t numBuckets = bucketsForCapacity(keys.size(), bucketSize);
    CuckooFilter cf(numBuckets, bitsPerFP, bucketSize);

    for (const auto& key : keys) {
        if (!cf.insert(key))
            throw std::runtime_error(
                "CuckooFilter: insertion failed after " +
                std::to_string(MAX_KICK) +
                " kicks — increase capacity or bitsPerFP");
    }

    // Explicitly release the key vector before returning the filter.
    keys.clear();
    keys.shrink_to_fit();

    return cf;
}

// ─── Key-list wire encoding ───────────────────────────────────────────────────
//
// Format:  [4B count]  { [2B keyLen] [keyLen bytes] } *
//
// Row keys ("col=val|...") are well within the 65 535-byte per-key limit.
// This encoding is only used for the small S \ V / V \ S difference payloads,
// not for full-dataset transfers.

static std::vector<std::byte> encodeKeyList(const std::vector<std::string>& keys) {
    std::vector<std::byte> buf;
    buf.reserve(4 + keys.size() * 64);

    auto w32 = [&](uint32_t v) {
        for (int i = 0; i < 4; i++) buf.push_back(std::byte((v >> (8 * i)) & 0xFF));
    };
    auto w16 = [&](uint16_t v) {
        buf.push_back(std::byte(v & 0xFF));
        buf.push_back(std::byte((v >> 8) & 0xFF));
    };

    w32(static_cast<uint32_t>(keys.size()));
    for (const auto& k : keys) {
        if (k.size() > 65535)
            throw std::runtime_error("CuckooFilter: row key exceeds 65535 bytes");
        w16(static_cast<uint16_t>(k.size()));
        for (unsigned char c : k) buf.push_back(std::byte(c));
    }
    return buf;
}

static std::vector<std::string> decodeKeyList(const std::vector<std::byte>& buf,
                                              size_t& pos) {
    if (pos + 4 > buf.size())
        throw std::runtime_error("CuckooFilter: key list truncated at count");
    uint32_t count = 0;
    for (int i = 0; i < 4; i++)
        count |= uint32_t(buf[pos++]) << (8 * i);

    std::vector<std::string> keys;
    keys.reserve(count);
    for (uint32_t idx = 0; idx < count; idx++) {
        if (pos + 2 > buf.size())
            throw std::runtime_error("CuckooFilter: key list truncated at length");
        uint16_t len = uint16_t(buf[pos]) | (uint16_t(buf[pos + 1]) << 8);
        pos += 2;
        if (pos + len > buf.size())
            throw std::runtime_error("CuckooFilter: key list truncated at data");
        keys.emplace_back(reinterpret_cast<const char*>(&buf[pos]), len);
        pos += len;
    }
    return keys;
}

// ─── CuckooFilterSource ───────────────────────────────────────────────────────

CuckooFilterSource::CuckooFilterSource(int bitsPerFP, int bucketSize)
    : bitsPerFP_(bitsPerFP), bucketSize_(bucketSize) {}

void CuckooFilterSource::init(const DbConfig& cfg) {
    cfg_ = cfg;  // saved so nextMessage() can re-stream in round 2
    CuckooFilter cf = buildFilter(cfg, bitsPerFP_, bucketSize_);
    filterMsg_ = cf.serialize();
    // CF(S) is now in filterMsg_; the temporary key vector is already freed.
}

Message CuckooFilterSource::nextMessage() {
    if (state_ == State::SEND_FILTER)
        return filterMsg_;  // round 1: send CF(S), wait for CF(V) reply

    // Round 2: re-stream S, test each key against CF(V), send S \ V.
    CuckooFilter cfv = CuckooFilter::deserialize(cfvMsg_);

    std::vector<std::string> sMinusV;
    {
        RowStream stream(cfg_.connStr, cfg_.query, cfg_.bad);
        stream.forEach([&](const Row& row) {
            std::string key = rowKey(row);
            if (!cfv.lookup(key))
                sMinusV.push_back(std::move(key));
        });
    }

    state_ = State::DONE;
    return encodeKeyList(sMinusV);
}

void CuckooFilterSource::handleResponse(const Message& reply) {
    // reply = serialised CF(V) from the verifier
    cfvMsg_ = reply;
    state_  = State::SEND_SDIFF;
}

bool CuckooFilterSource::done() const { return state_ == State::DONE; }

// ─── CuckooFilterVerifier ─────────────────────────────────────────────────────

CuckooFilterVerifier::CuckooFilterVerifier(int bitsPerFP, int bucketSize)
    : bitsPerFP_(bitsPerFP), bucketSize_(bucketSize) {}

void CuckooFilterVerifier::init(const DbConfig& cfg) {
    cfg_ = cfg;  // saved for the round-1 re-stream
    CuckooFilter cf = buildFilter(cfg, bitsPerFP_, bucketSize_);
    cfvMsg_ = cf.serialize();
    // CF(V) is in cfvMsg_; temporary key vector already freed.
}

std::optional<Message> CuckooFilterVerifier::process(const Message& msg) {
    if (round_ == 0) {
        // Receive CF(S).  Re-stream V and classify every key.
        CuckooFilter cfs = CuckooFilter::deserialize(msg);

        {
            RowStream stream(cfg_.connStr, cfg_.query, cfg_.bad);
            stream.forEach([&](const Row& row) {
                std::string key = rowKey(row);
                if (!cfs.lookup(key))
                    differences_.push_back(std::move(key));  // V \ S, zero FP
            });
        }

        ++round_;
        return cfvMsg_;  // send CF(V) back to source
    }

    // Round 2: receive S \ V from source, merge into differences.
    size_t pos = 0;
    auto sMinusV = decodeKeyList(msg, pos);
    for (auto& k : sMinusV) differences_.push_back(std::move(k));

    done_ = true;
    return std::nullopt;
}

bool CuckooFilterVerifier::done() const { return done_; }

ReconciliationResult CuckooFilterVerifier::result() const {
    return {differences_};
}
