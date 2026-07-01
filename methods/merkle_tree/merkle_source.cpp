// methods/merkle_tree/merkle_source.cpp
//
// Merkle-tree reconciliation — two-round DFS protocol.
//
// Round 1 (source → verifier): leaf hashes only
//   [4 bytes LE: n]        source row count
//   [4 bytes LE: cap]      source tree capacity (next power-of-2 ≥ n)
//   [cap × 8 bytes LE]     leaf hashes in sorted key order, zero-padded
//
// Round 1 (verifier → source): differing leaf indices
//   [4 bytes LE: count]
//   [count × 4 bytes LE]   sorted leaf indices
//
//   The verifier reconstructs source's full internal tree from the leaf
//   hashes, then does a simultaneous DFS on both trees. When two subtree
//   hashes differ it descends into the children; when a leaf hash differs
//   it records that leaf index as a candidate difference.
//
// Round 2 (source → verifier): keys at requested leaf indices
//   [4 bytes LE: count]
//   [per entry:
//       [4 bytes LE: leaf_idx]
//       [4 bytes LE: key_len]   0 = padding slot (index ≥ n), no key follows
//       [key_len bytes: key]
//   ]
//
//   Verifier builds two sorted arrays:
//     A = source keys at candidate positions (non-empty slots only)
//     B = verifier keys at candidate positions (non-empty slots only)
//   Then finds the symmetric difference with one pointer per array.

#include "agent.hpp"
#include "datasource.hpp"
#include "merkle_agents.hpp"

// ── Helpers ───────────────────────────────────────────────────────────────

// Reconstruct all BFS Merkle nodes from exactly `cap` leaf hashes.
static std::vector<uint64_t> buildNodes(const std::vector<uint64_t>& leaves,
                                        uint32_t cap) {
    std::vector<uint64_t> nodes(2 * cap - 1, 0ULL);
    for (uint32_t i = 0; i < cap; i++)
        nodes[cap - 1 + i] = leaves[i];
    for (int i = (int)cap - 2; i >= 0; i--)
        nodes[i] = MerkleTree::hashPair(nodes[2*i+1], nodes[2*i+2]);
    return nodes;
}

// DFS on two same-cap trees; appends differing leaf indices in sorted order.
static void dfs(uint32_t node,
                const std::vector<uint64_t>& src,
                const std::vector<uint64_t>& tgt,
                uint32_t cap, uint32_t n_src, uint32_t n_tgt,
                std::vector<uint32_t>& out) {
    if (src[node] == tgt[node]) return;
    if (node >= cap - 1) {
        uint32_t idx = node - (cap - 1);
        if (idx < n_src || idx < n_tgt) out.push_back(idx);
        return;
    }
    dfs(2*node+1, src, tgt, cap, n_src, n_tgt, out);
    dfs(2*node+2, src, tgt, cap, n_src, n_tgt, out);
}

// ── Source ────────────────────────────────────────────────────────────────

void MerkleTreeSource::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query, cfg.bad);
    stream.forEach([&](const Row& row) { tree_.insert(rowKey(row)); });
    tree_.build();
}

Message MerkleTreeSource::nextMessage() {
    if (!round1_done_) {
        round1_done_ = true;
        Message buf;
        auto appendU32 = [&](uint32_t v) {
            for (int i = 0; i < 4; i++) buf.push_back(std::byte((v >> (8*i)) & 0xFF));
        };
        auto appendU64 = [&](uint64_t v) {
            for (int i = 0; i < 8; i++) buf.push_back(std::byte((v >> (8*i)) & 0xFF));
        };
        appendU32(tree_.n());
        appendU32(tree_.cap());
        for (uint64_t h : tree_.leafHashes()) appendU64(h);
        return buf;
    }

    // Round 2: send key (or empty) for each requested leaf index.
    done_ = true;
    Message buf;
    auto appendU32 = [&](uint32_t v) {
        for (int i = 0; i < 4; i++) buf.push_back(std::byte((v >> (8*i)) & 0xFF));
    };
    const auto& keys = tree_.keys();
    appendU32(static_cast<uint32_t>(pending_leaves_.size()));
    for (uint32_t idx : pending_leaves_) {
        appendU32(idx);
        if (idx < tree_.n()) {
            appendU32(static_cast<uint32_t>(keys[idx].size()));
            for (char c : keys[idx]) buf.push_back(std::byte(c));
        } else {
            appendU32(0);
        }
    }
    return buf;
}

void MerkleTreeSource::handleResponse(const Message& msg) {
    size_t pos = 0;
    auto readU32 = [&]() -> uint32_t {
        uint32_t v = 0;
        for (int i = 0; i < 4; i++) v |= uint32_t(msg[pos++]) << (8*i);
        return v;
    };
    uint32_t count = readU32();
    pending_leaves_.resize(count);
    for (auto& idx : pending_leaves_) idx = readU32();
}

bool MerkleTreeSource::done() const { return done_; }

// ── Verifier ──────────────────────────────────────────────────────────────

void MerkleTreeVerifier::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query, cfg.bad);
    stream.forEach([&](const Row& row) { tree_.insert(rowKey(row)); });
    tree_.build();
}

std::optional<Message> MerkleTreeVerifier::process(const Message& msg) {
    if (round_++ == 0) {
        // Round 1: deserialize source leaf hashes and DFS both trees.
        size_t pos = 0;
        auto readU32 = [&]() -> uint32_t {
            uint32_t v = 0;
            for (int i = 0; i < 4; i++) v |= uint32_t(msg[pos++]) << (8*i);
            return v;
        };
        auto readU64 = [&]() -> uint64_t {
            uint64_t v = 0;
            for (int i = 0; i < 8; i++) v |= uint64_t(msg[pos++]) << (8*i);
            return v;
        };

        uint32_t n_src   = readU32();
        uint32_t cap_src = readU32();
        std::vector<uint64_t> src_leaves(cap_src);
        for (auto& h : src_leaves) h = readU64();

        // Build source's full node array from its leaf hashes.
        auto src_nodes = buildNodes(src_leaves, cap_src);

        // Fast path: identical row counts and matching root hashes.
        if (n_src == tree_.n() && src_nodes[0] == tree_.root()) {
            done_ = true;
            return std::nullopt;
        }

        // Expand both trees to a common capacity for DFS comparison.
        uint32_t dfs_cap = std::max(cap_src, tree_.cap());

        if (cap_src < dfs_cap) {
            src_leaves.resize(dfs_cap, 0ULL);
            src_nodes = buildNodes(src_leaves, dfs_cap);
        }

        // Build target node array at dfs_cap (reuse existing if caps match).
        std::vector<uint64_t> tgt_nodes;
        if (tree_.cap() == dfs_cap) {
            tgt_nodes = tree_.nodes();
        } else {
            std::vector<uint64_t> tgt_leaves(dfs_cap, 0ULL);
            uint32_t tgt_cap = tree_.cap();
            for (uint32_t i = 0; i < tree_.n(); i++)
                tgt_leaves[i] = tree_.nodes()[tgt_cap - 1 + i];
            tgt_nodes = buildNodes(tgt_leaves, dfs_cap);
        }

        // Simultaneous DFS: collect differing leaf indices.
        dfs(0, src_nodes, tgt_nodes, dfs_cap, n_src, tree_.n(), candidates_);

        if (candidates_.empty()) {
            done_ = true;
            return std::nullopt;
        }

        // Request source keys for all candidate leaf indices.
        Message reply;
        auto appendU32 = [&](uint32_t v) {
            for (int i = 0; i < 4; i++) reply.push_back(std::byte((v >> (8*i)) & 0xFF));
        };
        appendU32(static_cast<uint32_t>(candidates_.size()));
        for (uint32_t idx : candidates_) appendU32(idx);
        return reply;
    }

    // Round 2: receive source keys at candidate positions; find symmetric difference.
    size_t pos = 0;
    auto readU32 = [&]() -> uint32_t {
        uint32_t v = 0;
        for (int i = 0; i < 4; i++) v |= uint32_t(msg[pos++]) << (8*i);
        return v;
    };

    const auto& tgt_keys = tree_.keys();
    uint32_t n_tgt = tree_.n();

    // Build sorted key arrays: A = source keys, B = verifier keys at candidates.
    std::vector<std::string> src_cands, tgt_cands;
    uint32_t count = readU32();
    for (uint32_t e = 0; e < count; e++) {
        uint32_t idx     = readU32();
        uint32_t key_len = readU32();
        if (key_len > 0) {
            std::string key(key_len, '\0');
            for (char& c : key) c = static_cast<char>(msg[pos++]);
            src_cands.push_back(std::move(key));
        }
        if (idx < n_tgt)
            tgt_cands.push_back(tgt_keys[idx]);
    }

    // One pointer per array: sorted merge to find symmetric difference.
    size_t si = 0, ti = 0;
    while (si < src_cands.size() && ti < tgt_cands.size()) {
        if      (src_cands[si] == tgt_cands[ti]) { ++si; ++ti; }
        else if (src_cands[si]  < tgt_cands[ti]) differences_.push_back(src_cands[si++]);
        else                                      differences_.push_back(tgt_cands[ti++]);
    }
    while (si < src_cands.size()) differences_.push_back(src_cands[si++]);
    while (ti < tgt_cands.size()) differences_.push_back(tgt_cands[ti++]);

    done_ = true;
    return std::nullopt;
}

bool MerkleTreeVerifier::done() const { return done_; }

ReconciliationResult MerkleTreeVerifier::result() const {
    return {differences_};
}
