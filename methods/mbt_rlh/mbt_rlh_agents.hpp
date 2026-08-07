// methods/mbt_rlh/mbt_rlh_agents.hpp
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <vector>
#include <xxhash.h>
#include "../../core_code/agent.hpp"

// ── MerkleBucketTree ──────────────────────────────────────────────────────
//
// Complete binary tree with exactly b leaves (buckets).
// Each key is assigned to bucket (hashKey(key) % b).
// Each leaf stores the XOR of hashed keys in its bucket (order-independent).
// Internal nodes are hashed pairwise bottom-up (BFS order, root = 0).
// Leaves occupy indices [cap-1 .. cap-1+b-1]; cap = next power-of-2 >= b.
// Unused leaf slots (b < cap) remain zero so internal hashes are deterministic.

class MerkleBucketTree {
public:
    explicit MerkleBucketTree(uint32_t b) : b_(b), cap_(1) {
        while (cap_ < b_) cap_ <<= 1;
        buckets_.resize(b_);
    }

    void insert(std::string key) {
        uint32_t bkt = static_cast<uint32_t>(hashKey(key) % b_);
        buckets_[bkt].push_back(std::move(key));
    }

    // Places key directly into bucket bkt, bypassing hashing. Used for
    // primary-key bucketing: rows are read in primary-key order (see
    // DbConfig::pkCols) and chunked into b fixed-size ranges by position, so
    // the bucket index is already known by the time insertAt() is called —
    // adjacent primary keys land in the same or a neighboring bucket instead
    // of being scattered by a hash.
    void insertAt(std::string key, uint32_t bkt) {
        buckets_[bkt].push_back(std::move(key));
    }

    void build() {
        for (auto& bkt : buckets_) std::sort(bkt.begin(), bkt.end());

        nodes_.assign(2 * cap_ - 1, 0ULL);
        for (uint32_t i = 0; i < b_; i++) {
            uint64_t h = 0;
            for (const auto& k : buckets_[i]) h ^= hashKey(k);
            nodes_[cap_ - 1 + i] = h;
        }
        for (int i = (int)cap_ - 2; i >= 0; i--)
            nodes_[i] = hashPair(nodes_[2*i+1], nodes_[2*i+2]);
    }

    uint64_t root() const { return nodes_.empty() ? 0ULL : nodes_[0]; }
    uint32_t b()    const { return b_; }
    uint32_t cap()  const { return cap_; }
    const std::vector<uint64_t>&                 nodes()   const { return nodes_; }
    const std::vector<std::vector<std::string>>& buckets() const { return buckets_; }

    static uint64_t hashKey(const std::string& s) {
        return XXH64(s.data(), s.size(), 0);
    }

    static uint64_t hashPair(uint64_t a, uint64_t b) {
        uint8_t buf[16];
        std::memcpy(buf,     &a, 8);
        std::memcpy(buf + 8, &b, 8);
        return XXH64(buf, sizeof(buf), 0);
    }

private:
    uint32_t b_, cap_;
    std::vector<std::vector<std::string>> buckets_;
    std::vector<uint64_t>                 nodes_;
};

// ── Agents ────────────────────────────────────────────────────────────────

class MerkleBucketTreeSource : public SourceAgent {
public:
    explicit MerkleBucketTreeSource(uint32_t b) : tree_(b) {}

    void    init(const DbConfig& cfg)              override;
    Message nextMessage()                          override;
    void    handleResponse(const Message& feedback) override;
    bool    done()    const                        override;

private:
    MerkleBucketTree         tree_;
    // Node indices whose hashes should be sent in the next message. Starts
    // at the root and descends one tree level per round, following the
    // verifier's requests for the children of mismatching nodes.
    std::vector<uint32_t>    frontier_ = {0};
    std::vector<uint32_t>    pending_buckets_;
    bool sending_keys_ = false;  // true once the verifier has requested leaf keys
    bool done_         = false;
};

class MerkleBucketTreeVerifier : public VerifierAgent {
public:
    explicit MerkleBucketTreeVerifier(uint32_t b) : tree_(b) {}

    void                   init(const DbConfig& cfg)   override;
    std::optional<Message> process(const Message& msg) override;
    bool                   done()   const              override;
    ReconciliationResult   result() const              override;

private:
    MerkleBucketTree         tree_;
    std::vector<std::string> differences_;
    std::vector<uint32_t>    diff_buckets_;  // leaf buckets found to differ so far
    bool awaiting_keys_ = false;             // true once leaf keys were requested
    bool done_          = false;
};
