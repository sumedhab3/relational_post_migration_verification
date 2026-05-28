// methods/mbt/mbt_source.cpp
//
// Merkle Bucket Tree reconciliation.
//
// Protocol (one-shot, source → verifier):
//
//   Source assigns each key to bucket (hashKey(key) % b), hashes each bucket
//   as XOR of its key hashes (order-independent), and builds a Merkle tree
//   over the b bucket hashes.  It serializes the tree (all node hashes) and
//   the full key list for every bucket, then sends it in one message.
//
//   Verifier builds its own MBT with the same b, then:
//     1. Compares root hashes — if equal the sets are identical, done.
//     2. Otherwise walks each leaf: for buckets whose leaf hashes differ,
//        computes the symmetric difference via a sorted merge of the two
//        bucket key lists.
//
// Serialization format:
//   [4 bytes LE: b]              number of buckets
//   [4 bytes LE: cap]            tree capacity (next power-of-2 >= b)
//   [(2*cap-1) * 8 bytes LE]     all node hashes in BFS order (root first)
//   [for each of b buckets:
//       [4 bytes LE: count]      number of keys in this bucket
//       [for each key:
//           [4 bytes LE: key_len]
//           [key_len bytes: key]
//       ]
//   ]

#include "agent.hpp"
#include "datasource.hpp"
#include "mbt_agents.hpp"

// ── Serialization helpers ─────────────────────────────────────────────────

static Message serializeMBT(const MerkleBucketTree& t) {
    Message buf;
    auto appendU32 = [&](uint32_t v) {
        for (int i = 0; i < 4; i++)
            buf.push_back(std::byte((v >> (8*i)) & 0xFF));
    };
    auto appendU64 = [&](uint64_t v) {
        for (int i = 0; i < 8; i++)
            buf.push_back(std::byte((v >> (8*i)) & 0xFF));
    };

    appendU32(t.b());
    appendU32(t.cap());
    for (uint64_t h : t.nodes()) appendU64(h);
    for (const auto& bkt : t.buckets()) {
        appendU32(static_cast<uint32_t>(bkt.size()));
        for (const auto& key : bkt) {
            appendU32(static_cast<uint32_t>(key.size()));
            for (char c : key) buf.push_back(std::byte(c));
        }
    }
    return buf;
}

struct ParsedMBT {
    uint32_t b, cap;
    std::vector<uint64_t>                 nodes;
    std::vector<std::vector<std::string>> buckets;
};

static ParsedMBT deserializeMBT(const Message& buf) {
    ParsedMBT t;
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

    t.b   = readU32();
    t.cap = readU32();

    uint32_t num_nodes = 2 * t.cap - 1;
    t.nodes.resize(num_nodes);
    for (uint32_t i = 0; i < num_nodes; i++) t.nodes[i] = readU64();

    t.buckets.resize(t.b);
    for (uint32_t i = 0; i < t.b; i++) {
        uint32_t count = readU32();
        t.buckets[i].resize(count);
        for (auto& key : t.buckets[i]) {
            uint32_t len = readU32();
            key.resize(len);
            for (char& c : key) c = static_cast<char>(buf[pos++]);
        }
    }
    return t;
}

// ── Source ────────────────────────────────────────────────────────────────

void MerkleBucketTreeSource::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        tree_.insert(rowKey(row));
    });
    tree_.build();
}

Message MerkleBucketTreeSource::nextMessage() {
    done_ = true;
    return serializeMBT(tree_);
}

bool MerkleBucketTreeSource::done() const { return done_; }

// ── Verifier ──────────────────────────────────────────────────────────────

void MerkleBucketTreeVerifier::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        tree_.insert(rowKey(row));
    });
    tree_.build();
}

std::optional<Message> MerkleBucketTreeVerifier::process(const Message& msg) {
    auto src = deserializeMBT(msg);

    // Fast path: matching root hashes → sets are identical.
    if (src.nodes[0] == tree_.root()) {
        done_ = true;
        return std::nullopt;
    }

    const uint32_t cap          = tree_.cap();
    const auto&    local_nodes   = tree_.nodes();
    const auto&    local_buckets = tree_.buckets();

    // Walk each leaf; for buckets that differ, compute symmetric difference.
    for (uint32_t i = 0; i < src.b; i++) {
        uint32_t leaf_idx = cap - 1 + i;
        if (src.nodes[leaf_idx] == local_nodes[leaf_idx]) continue;

        // Both bucket key lists are sorted (guaranteed by MerkleBucketTree::build()).
        const auto& sv = src.buckets[i];
        const auto& lv = local_buckets[i];
        size_t si = 0, li = 0;
        while (si < sv.size() && li < lv.size()) {
            if      (sv[si] == lv[li]) { ++si; ++li; }
            else if (sv[si]  < lv[li]) differences_.push_back(sv[si++]);
            else                        differences_.push_back(lv[li++]);
        }
        while (si < sv.size()) differences_.push_back(sv[si++]);
        while (li < lv.size()) differences_.push_back(lv[li++]);
    }

    done_ = true;
    return std::nullopt;
}

bool MerkleBucketTreeVerifier::done() const { return done_; }

ReconciliationResult MerkleBucketTreeVerifier::result() const {
    return {differences_};
}
