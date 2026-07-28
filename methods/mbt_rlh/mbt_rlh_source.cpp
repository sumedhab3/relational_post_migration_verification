// methods/mbt/mbt_source.cpp
//
// Merkle Bucket Tree reconciliation — two-round protocol.
//
// Round 1 (source → verifier): bucket hashes only
//   Source sends the full Merkle tree of bucket hashes:
//     [4 bytes LE: b]
//     [4 bytes LE: cap]
//     [(2*cap-1) * 8 bytes LE: all node hashes, BFS order]
//
//   Verifier compares root hashes.  If equal, sets are identical — done.
//   Otherwise it identifies which leaf (bucket) hashes differ and replies:
//     [4 bytes LE: count]
//     [count * 4 bytes LE: differing bucket indices, sorted]
//
// Round 2 (source → verifier): differing bucket keys only
//   Source sends the keys for each requested bucket:
//     [4 bytes LE: count]         number of buckets
//     [for each bucket:
//         [4 bytes LE: bucket_idx]
//         [4 bytes LE: key_count]
//         [for each key:
//             [4 bytes LE: key_len]
//             [key_len bytes: key]
//         ]
//     ]
//
//   Verifier does a sorted merge per differing bucket to compute the
//   symmetric difference.  Both bucket key lists are sorted by build().

#include "agent.hpp"
#include "datasource.hpp"
#include "mbt_agents.hpp"

// ── Serialization helpers ─────────────────────────────────────────────────

static Message serializeTreeHashes(const MerkleBucketTree& t) {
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
    return buf;
}

static Message serializeBucketKeys(const MerkleBucketTree& t,
                                   const std::vector<uint32_t>& indices) {
    Message buf;
    auto appendU32 = [&](uint32_t v) {
        for (int i = 0; i < 4; i++)
            buf.push_back(std::byte((v >> (8*i)) & 0xFF));
    };

    appendU32(static_cast<uint32_t>(indices.size()));
    for (uint32_t idx : indices) {
        const auto& bkt = t.buckets()[idx];
        appendU32(idx);
        appendU32(static_cast<uint32_t>(bkt.size()));
        for (const auto& key : bkt) {
            appendU32(static_cast<uint32_t>(key.size()));
            for (char c : key) buf.push_back(std::byte(c));
        }
    }
    return buf;
}

struct ParsedTreeHashes {
    uint32_t b, cap;
    std::vector<uint64_t> nodes;
};

static ParsedTreeHashes deserializeTreeHashes(const Message& buf) {
    ParsedTreeHashes t;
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
    return t;
}

static std::vector<uint32_t> deserializeBucketRequests(const Message& buf) {
    size_t pos = 0;
    auto readU32 = [&]() -> uint32_t {
        uint32_t v = 0;
        for (int i = 0; i < 4; i++) v |= uint32_t(buf[pos++]) << (8*i);
        return v;
    };

    uint32_t count = readU32();
    std::vector<uint32_t> indices(count);
    for (auto& idx : indices) idx = readU32();
    return indices;
}

// ── Source ────────────────────────────────────────────────────────────────

void MerkleBucketTreeSource::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query, cfg.bad);
    stream.forEach([&](const Row& row) {
        tree_.insert(rowKey(row));
    });
    tree_.build();
}

Message MerkleBucketTreeSource::nextMessage() {
    if (!round1_done_) {
        round1_done_ = true;
        return serializeTreeHashes(tree_);
    }
    done_ = true;
    return serializeBucketKeys(tree_, pending_buckets_);
}

void MerkleBucketTreeSource::handleResponse(const Message& feedback) {
    pending_buckets_ = deserializeBucketRequests(feedback);
}

bool MerkleBucketTreeSource::done() const { return done_; }

// ── Verifier ──────────────────────────────────────────────────────────────

void MerkleBucketTreeVerifier::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query, cfg.bad);
    stream.forEach([&](const Row& row) {
        tree_.insert(rowKey(row));
    });
    tree_.build();
}

std::optional<Message> MerkleBucketTreeVerifier::process(const Message& msg) {
    if (round_++ == 0) {
        auto src = deserializeTreeHashes(msg);

        // Fast path: matching roots → sets are identical.
        if (src.nodes[0] == tree_.root()) {
            done_ = true;
            return std::nullopt;
        }

        // Identify differing buckets and request their keys.
        const uint32_t cap         = tree_.cap();
        const auto&    local_nodes = tree_.nodes();

        std::vector<uint32_t> diff_buckets;
        for (uint32_t i = 0; i < src.b; i++) {
            if (src.nodes[cap - 1 + i] != local_nodes[cap - 1 + i])
                diff_buckets.push_back(i);
        }

        Message reply;
        auto appendU32 = [&](uint32_t v) {
            for (int i = 0; i < 4; i++)
                reply.push_back(std::byte((v >> (8*i)) & 0xFF));
        };
        appendU32(static_cast<uint32_t>(diff_buckets.size()));
        for (uint32_t idx : diff_buckets) appendU32(idx);
        return reply;
    }

    // Round 2: receive differing bucket keys, compute symmetric difference.
    size_t pos = 0;
    auto readU32 = [&]() -> uint32_t {
        uint32_t v = 0;
        for (int i = 0; i < 4; i++) v |= uint32_t(msg[pos++]) << (8*i);
        return v;
    };

    const auto& local_buckets = tree_.buckets();

    uint32_t count = readU32();
    for (uint32_t b = 0; b < count; b++) {
        uint32_t idx       = readU32();
        uint32_t key_count = readU32();

        std::vector<std::string> sv(key_count);
        for (auto& key : sv) {
            uint32_t len = readU32();
            key.resize(len);
            for (char& c : key) c = static_cast<char>(msg[pos++]);
        }

        const auto& lv = local_buckets[idx];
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
