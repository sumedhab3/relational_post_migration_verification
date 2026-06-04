// methods/merkle_tree/merkle_agents.hpp
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <vector>
#include "../../core_code/agent.hpp"

// ── MerkleTree ────────────────────────────────────────────────────────────
//
// Complete binary tree stored in BFS order (0-indexed, root = 0).
// For node i: left child = 2i+1, right child = 2i+2.
// Leaves occupy indices [cap-1 .. 2*cap-2]; cap = next power-of-2 >= n.
// Leaf slots beyond n are zero-padded so internal hashes are deterministic.
//
// Keys must be inserted before calling build(). build() sorts the keys so
// the tree is order-independent with respect to insertion order.

class MerkleTree {
public:
    void insert(std::string key) { keys_.push_back(std::move(key)); }

    void build() {
        std::sort(keys_.begin(), keys_.end());
        n_ = keys_.size();
        cap_ = 1;
        while (cap_ < n_) cap_ <<= 1;

        nodes_.assign(2 * cap_ - 1, 0ULL);
        for (size_t i = 0; i < n_; i++)
            nodes_[cap_ - 1 + i] = hashKey(keys_[i]);
        for (int i = (int)cap_ - 2; i >= 0; i--)
            nodes_[i] = hashPair(nodes_[2*i+1], nodes_[2*i+2]);
    }

    uint64_t root() const { return nodes_.empty() ? 0ULL : nodes_[0]; }
    const std::vector<uint64_t>&    nodes() const { return nodes_; }
    const std::vector<std::string>& keys()  const { return keys_; }
    uint32_t n()   const { return (uint32_t)n_; }
    uint32_t cap() const { return cap_; }

    // Returns the cap_ leaf hash slots (nodes_[cap_-1 .. 2*cap_-2]), zero-padded.
    std::vector<uint64_t> leafHashes() const {
        if (nodes_.empty()) return std::vector<uint64_t>(cap_, 0ULL);
        return { nodes_.begin() + (cap_ - 1), nodes_.end() };
    }

    static uint64_t hashKey(const std::string& s) {
        uint64_t h = 14695981039346656037ULL;
        for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; }
        return h;
    }

    static uint64_t hashPair(uint64_t a, uint64_t b) {
        uint8_t buf[16];
        std::memcpy(buf,     &a, 8);
        std::memcpy(buf + 8, &b, 8);
        uint64_t h = 14695981039346656037ULL;
        for (int i = 0; i < 16; i++) { h ^= buf[i]; h *= 1099511628211ULL; }
        return h;
    }

private:
    std::vector<std::string> keys_;
    std::vector<uint64_t>    nodes_;
    size_t   n_   = 0;
    uint32_t cap_ = 1;
};

// ── Agents ────────────────────────────────────────────────────────────────

class MerkleTreeSource : public SourceAgent {
public:
    void    init(const DbConfig& cfg)               override;
    Message nextMessage()                           override;
    void    handleResponse(const Message& feedback) override;
    bool    done()    const                         override;

private:
    MerkleTree            tree_;
    std::vector<uint32_t> pending_leaves_;
    bool round1_done_ = false;
    bool done_        = false;
};

class MerkleTreeVerifier : public VerifierAgent {
public:
    void                   init(const DbConfig& cfg)   override;
    std::optional<Message> process(const Message& msg) override;
    bool                   done()   const              override;
    ReconciliationResult   result() const              override;

private:
    MerkleTree               tree_;
    std::vector<uint32_t>    candidates_;
    std::vector<std::string> differences_;
    int  round_ = 0;
    bool done_  = false;
};
