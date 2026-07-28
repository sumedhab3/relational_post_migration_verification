// methods/mbt/mbt_source.cpp
//
// Merkle Bucket Tree reconciliation — level-by-level descent protocol.
//
// Identical wire protocol and descent logic to mbt_rlh, with one
// deliberate accuracy/cost tradeoff: once a bucket's hash mismatches, this
// variant reports every key in that bucket — both the keys the source sent
// and the keys already in the verifier's own copy of the bucket — instead
// of computing the symmetric difference between the two. This still finds
// every real difference (whichever side a differing row lives on, it's in
// one of those two lists), but keys the two sides actually agree on, which
// happen to share a flagged bucket with a real mismatch, get reported too —
// as false positives, and sometimes as duplicate reports of the same key.
// Cheaper (no local sort/merge needed to reconcile bucket contents), but
// strictly worse accuracy than mbt_rlh's sorted-merge approach.
//
// Both sides build the same-shaped tree (same b, so same cap), so only
// hashes ever need to cross the wire, one tree level at a time:
//
// Round 1: source sends the root's hash. If it matches the verifier's own
// root, the sets are identical and reconciliation ends immediately.
//
// Otherwise the verifier walks down: for every node whose hash mismatches
// it asks for that node's two children (if the node is internal) or
// remembers it as a differing bucket (if the node is a leaf). It replies
// with the index set for the next round:
//
//   [1 byte:  request type — 0 = node hashes, 1 = bucket keys]
//   [4 bytes LE: count]
//   [count * 4 bytes LE: indices]
//
// The source answers a node-hash request with the hashes for exactly
// those indices:
//
//   [1 byte:  message type — 0 = node hashes]
//   [4 bytes LE: count]
//   [count * (4 bytes LE idx + 8 bytes LE hash)]
//
// This repeats level by level — only the subtrees under mismatching nodes
// are ever descended into — until the frontier reaches leaves. At that
// point the verifier has the full set of differing buckets and asks for
// their keys instead of more hashes:
//
//   [1 byte:  message type — 1 = bucket keys]
//   [4 bytes LE: count]
//   [for each bucket:
//       [4 bytes LE: bucket_idx]
//       [4 bytes LE: key_count]
//       [for each key:
//           [4 bytes LE: key_len]
//           [key_len bytes: key]
//       ]
//   ]
//
// The verifier reports every key received for each flagged bucket, plus
// every key already in its own copy of that bucket, with no comparison
// between the two lists.

#include "agent.hpp"
#include "datasource.hpp"
#include "mbt_agents.hpp"

namespace {

constexpr uint8_t kMsgNodeHashes  = 0;
constexpr uint8_t kMsgBucketKeys  = 1;
constexpr uint8_t kReqNodeHashes  = 0;
constexpr uint8_t kReqBucketKeys  = 1;

void appendU32(Message& buf, uint32_t v) {
    for (int i = 0; i < 4; i++) buf.push_back(std::byte((v >> (8*i)) & 0xFF));
}

void appendU64(Message& buf, uint64_t v) {
    for (int i = 0; i < 8; i++) buf.push_back(std::byte((v >> (8*i)) & 0xFF));
}

uint32_t readU32(const Message& buf, size_t& pos) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v |= uint32_t(buf[pos++]) << (8*i);
    return v;
}

uint64_t readU64(const Message& buf, size_t& pos) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= uint64_t(buf[pos++]) << (8*i);
    return v;
}

} // namespace

// ── Serialization helpers ─────────────────────────────────────────────────

static Message serializeNodeHashes(const MBTTree& t,
                                    const std::vector<uint32_t>& indices) {
    Message buf;
    buf.push_back(std::byte(kMsgNodeHashes));
    appendU32(buf, static_cast<uint32_t>(indices.size()));
    for (uint32_t idx : indices) {
        appendU32(buf, idx);
        appendU64(buf, t.nodes()[idx]);
    }
    return buf;
}

static Message serializeIndexRequest(uint8_t type, const std::vector<uint32_t>& indices) {
    Message buf;
    buf.push_back(std::byte(type));
    appendU32(buf, static_cast<uint32_t>(indices.size()));
    for (uint32_t idx : indices) appendU32(buf, idx);
    return buf;
}

static Message serializeBucketKeys(const MBTTree& t,
                                    const std::vector<uint32_t>& indices) {
    Message buf;
    buf.push_back(std::byte(kMsgBucketKeys));
    appendU32(buf, static_cast<uint32_t>(indices.size()));
    for (uint32_t idx : indices) {
        const auto& bkt = t.buckets()[idx];
        appendU32(buf, idx);
        appendU32(buf, static_cast<uint32_t>(bkt.size()));
        for (const auto& key : bkt) {
            appendU32(buf, static_cast<uint32_t>(key.size()));
            for (char c : key) buf.push_back(std::byte(c));
        }
    }
    return buf;
}

struct ParsedNodeHashes {
    std::vector<uint32_t> idx;
    std::vector<uint64_t> hash;
};

static ParsedNodeHashes deserializeNodeHashes(const Message& buf) {
    size_t pos = 1;  // skip message-type byte
    ParsedNodeHashes p;
    uint32_t count = readU32(buf, pos);
    p.idx.resize(count);
    p.hash.resize(count);
    for (uint32_t i = 0; i < count; i++) {
        p.idx[i]  = readU32(buf, pos);
        p.hash[i] = readU64(buf, pos);
    }
    return p;
}

static std::vector<uint32_t> deserializeIndexRequest(const Message& buf) {
    size_t pos = 1;  // skip request-type byte
    uint32_t count = readU32(buf, pos);
    std::vector<uint32_t> indices(count);
    for (auto& idx : indices) idx = readU32(buf, pos);
    return indices;
}

// ── Source ────────────────────────────────────────────────────────────────

void MBTSource::init(const DbConfig& cfg) {
    auto stream = makeRowStream(cfg);
    stream->forEach([&](const Row& row) {
        tree_.insert(rowKey(row));
    });
    tree_.build();
}

Message MBTSource::nextMessage() {
    if (sending_keys_) {
        done_ = true;
        return serializeBucketKeys(tree_, pending_buckets_);
    }
    return serializeNodeHashes(tree_, frontier_);
}

void MBTSource::handleResponse(const Message& feedback) {
    uint8_t type = static_cast<uint8_t>(feedback[0]);
    auto indices = deserializeIndexRequest(feedback);
    if (type == kReqBucketKeys) {
        pending_buckets_ = std::move(indices);
        sending_keys_    = true;
    } else {
        frontier_ = std::move(indices);
    }
}

bool MBTSource::done() const { return done_; }

// ── Verifier ──────────────────────────────────────────────────────────────

void MBTVerifier::init(const DbConfig& cfg) {
    auto stream = makeRowStream(cfg);
    stream->forEach([&](const Row& row) {
        tree_.insert(rowKey(row));
    });
    tree_.build();
}

std::optional<Message> MBTVerifier::process(const Message& msg) {
    if (awaiting_keys_) {
        // Final round: receive differing bucket keys and report all of them
        // as differences — no sorted merge against the local bucket.
        size_t pos = 1;  // skip message-type byte

        const auto& local_buckets = tree_.buckets();

        uint32_t count = readU32(msg, pos);
        for (uint32_t b = 0; b < count; b++) {
            uint32_t idx       = readU32(msg, pos);
            uint32_t key_count = readU32(msg, pos);

            for (uint32_t k = 0; k < key_count; k++) {
                uint32_t len = readU32(msg, pos);
                std::string key(len, '\0');
                for (char& c : key) c = static_cast<char>(msg[pos++]);
                differences_.push_back(std::move(key));
            }

            // Also report every key already in our own copy of this bucket —
            // a mismatch could stem from either side, and skipping the merge
            // means we can't tell which. This is what makes the accuracy
            // worse than mbt_rlh: keys the two sides actually agree on, but
            // which share a flagged bucket, get reported on both sides too.
            for (const auto& key : local_buckets[idx]) differences_.push_back(key);
        }

        done_ = true;
        return std::nullopt;
    }

    // Level-by-level descent: compare the hashes we were sent against our
    // own tree at the same indices. Mismatching internal nodes push their
    // children into the next frontier; mismatching leaves become confirmed
    // differing buckets.
    auto src = deserializeNodeHashes(msg);

    const uint32_t cap         = tree_.cap();
    const auto&    local_nodes = tree_.nodes();

    std::vector<uint32_t> next_frontier;
    for (size_t i = 0; i < src.idx.size(); i++) {
        uint32_t idx = src.idx[i];
        if (src.hash[i] == local_nodes[idx]) continue;  // subtree matches — prune

        if (idx >= cap - 1) {
            diff_buckets_.push_back(idx - (cap - 1));
        } else {
            next_frontier.push_back(2*idx + 1);
            next_frontier.push_back(2*idx + 2);
        }
    }

    if (!next_frontier.empty())
        return serializeIndexRequest(kReqNodeHashes, next_frontier);

    if (!diff_buckets_.empty()) {
        awaiting_keys_ = true;
        return serializeIndexRequest(kReqBucketKeys, diff_buckets_);
    }

    done_ = true;
    return std::nullopt;
}

bool MBTVerifier::done() const { return done_; }

ReconciliationResult MBTVerifier::result() const {
    return {differences_};
}
