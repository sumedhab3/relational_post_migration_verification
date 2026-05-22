// methods/merkle_tree/merkle_source.cpp
//
// Merkle-tree reconciliation.
//
// Protocol (one-shot, source → verifier):
//
//   Source builds a sorted complete binary Merkle tree over its row keys,
//   serializes it (node hashes + leaf keys), and sends it in one message.
//
//   Verifier builds its own tree, then:
//     1. Compares root hashes — if equal the sets are identical, done.
//     2. Otherwise computes the symmetric difference via a sorted merge of
//        the two leaf-key lists (both sides are already sorted from build()).
//
// Serialization format:
//   [4 bytes LE: n]             number of leaves
//   [4 bytes LE: cap]           tree capacity (next power-of-2 >= n)
//   [(2*cap-1) * 8 bytes LE]    all node hashes in BFS order (root first)
//   [for each of n keys:
//       [4 bytes LE: key_len]
//       [key_len bytes: key]
//   ]

#include "agent.hpp"
#include "datasource.hpp"
#include "merkle_agents.hpp"

// ── Serialization helpers ─────────────────────────────────────────────────

static Message serializeTree(const MerkleTree& t) {
    Message buf;
    auto appendU32 = [&](uint32_t v) {
        for (int i = 0; i < 4; i++)
            buf.push_back(std::byte((v >> (8*i)) & 0xFF));
    };
    auto appendU64 = [&](uint64_t v) {
        for (int i = 0; i < 8; i++)
            buf.push_back(std::byte((v >> (8*i)) & 0xFF));
    };

    appendU32(t.n());
    appendU32(t.cap());
    for (uint64_t h : t.nodes()) appendU64(h);
    for (const auto& key : t.keys()) {
        appendU32(static_cast<uint32_t>(key.size()));
        for (char c : key) buf.push_back(std::byte(c));
    }
    return buf;
}

struct ParsedTree {
    uint32_t n, cap;
    std::vector<uint64_t>    nodes;
    std::vector<std::string> keys;
};

static ParsedTree deserializeTree(const Message& buf) {
    ParsedTree t;
    size_t pos = 0;
    auto readU32 = [&]() -> uint32_t {
        uint32_t v = 0;
        for (int i = 0; i < 4; i++) v |= uint32_t(buf[pos++]) << (8*i);
        return v;
    };
    auto readU64 = [&]() -> uint64_t {
        uint64_t v = 0;
        for (int i = 0; i < 8; i++) v |= uint64_t(buf[pos++]) << (8*i);
        return v;
    };

    t.n   = readU32();
    t.cap = readU32();

    uint32_t num_nodes = 2 * t.cap - 1;
    t.nodes.resize(num_nodes);
    for (uint32_t i = 0; i < num_nodes; i++) t.nodes[i] = readU64();

    t.keys.resize(t.n);
    for (uint32_t i = 0; i < t.n; i++) {
        uint32_t len = readU32();
        t.keys[i].resize(len);
        for (char& c : t.keys[i]) c = static_cast<char>(buf[pos++]);
    }
    return t;
}

// ── Source ────────────────────────────────────────────────────────────────

void MerkleTreeSource::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        tree_.insert(rowKey(row));
    });
    tree_.build();
}

Message MerkleTreeSource::nextMessage() {
    done_ = true;
    return serializeTree(tree_);
}

bool MerkleTreeSource::done() const { return done_; }

// ── Verifier ──────────────────────────────────────────────────────────────

void MerkleTreeVerifier::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        tree_.insert(rowKey(row));
    });
    tree_.build();
}

std::optional<Message> MerkleTreeVerifier::process(const Message& msg) {
    auto src = deserializeTree(msg);

    // Fast path: matching root hash and leaf count → sets are identical.
    if (src.n == tree_.n() && src.nodes[0] == tree_.root()) {
        done_ = true;
        return std::nullopt;
    }

    // Symmetric difference via sorted merge.
    // Both src.keys and tree_.keys() are sorted (guaranteed by MerkleTree::build()).
    const auto& vkeys = tree_.keys();
    size_t si = 0, vi = 0;
    while (si < src.keys.size() && vi < vkeys.size()) {
        if      (src.keys[si] == vkeys[vi]) { ++si; ++vi; }
        else if (src.keys[si]  < vkeys[vi]) differences_.push_back(src.keys[si++]);
        else                                differences_.push_back(vkeys[vi++]);
    }
    while (si < src.keys.size()) differences_.push_back(src.keys[si++]);
    while (vi < vkeys.size())    differences_.push_back(vkeys[vi++]);

    done_ = true;
    return std::nullopt;
}

bool MerkleTreeVerifier::done() const { return done_; }

ReconciliationResult MerkleTreeVerifier::result() const {
    return {differences_};
}