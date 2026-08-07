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
//
// Bucket assignment: by default a row's bucket is hashKey(rowKey(row)) % b,
// i.e. derived from the row's full content — order-scrambling, since two
// adjacent primary keys can land in unrelated buckets. If DbConfig::pkCols
// is set, the row stream is instead queried with an added "ORDER BY
// <pkCols>" clause (skipped for Csv, which ignores the query entirely — the
// file itself must already be in primary-key order), and rows are chunked
// into b fixed-size ranges by their position in that ordered stream: row i
// of n goes to bucket floor(i*b/n). Since both sides query the same table
// ordered the same way, a row whose non-key columns changed still lands in
// the same bucket on both sides — only that bucket's hash then mismatches,
// instead of the row scattering to an unrelated bucket on just one side.

#include "agent.hpp"
#include "datasource.hpp"
#include "mbt_agents.hpp"
#include "wire_format.h"

namespace {

constexpr uint8_t kMsgNodeHashes  = 0;
constexpr uint8_t kMsgBucketKeys  = 1;
constexpr uint8_t kReqNodeHashes  = 0;
constexpr uint8_t kReqBucketKeys  = 1;

} // namespace

// ── Serialization helpers ─────────────────────────────────────────────────

static Message serializeNodeHashes(const MBTTree& t,
                                    const std::vector<uint32_t>& indices) {
    Message buf;
    w8(buf, kMsgNodeHashes);
    w32(buf, static_cast<uint32_t>(indices.size()));
    for (uint32_t idx : indices) {
        w32(buf, idx);
        w64(buf, t.nodes()[idx]);
    }
    return buf;
}

static Message serializeIndexRequest(uint8_t type, const std::vector<uint32_t>& indices) {
    Message buf;
    w8(buf, type);
    w32(buf, static_cast<uint32_t>(indices.size()));
    for (uint32_t idx : indices) w32(buf, idx);
    return buf;
}

static Message serializeBucketKeys(const MBTTree& t,
                                    const std::vector<uint32_t>& indices) {
    Message buf;
    w8(buf, kMsgBucketKeys);
    w32(buf, static_cast<uint32_t>(indices.size()));
    for (uint32_t idx : indices) {
        const auto& bkt = t.buckets()[idx];
        w32(buf, idx);
        w32(buf, static_cast<uint32_t>(bkt.size()));
        for (const auto& key : bkt) wStr(buf, key);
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
    uint32_t count = r32(buf, pos);
    p.idx.resize(count);
    p.hash.resize(count);
    for (uint32_t i = 0; i < count; i++) {
        p.idx[i]  = r32(buf, pos);
        p.hash[i] = r64(buf, pos);
    }
    return p;
}

static std::vector<uint32_t> deserializeIndexRequest(const Message& buf) {
    size_t pos = 1;  // skip request-type byte
    uint32_t count = r32(buf, pos);
    std::vector<uint32_t> indices(count);
    for (auto& idx : indices) idx = r32(buf, pos);
    return indices;
}

// Populates tree from cfg's row stream and builds it. With cfg.pkCols empty,
// this is the original single-pass hash bucketing. With cfg.pkCols set, rows
// are read in primary-key order and chunked by position into tree.b() fixed-
// size ranges instead — see the bucket-assignment note above.
static void buildTree(MBTTree& tree, const DbConfig& cfg) {
    if (cfg.pkCols.empty()) {
        auto stream = makeRowStream(cfg);
        stream->forEach([&](const Row& row) {
            tree.insert(rowKey(row));
        });
        tree.build();
        return;
    }

    DbConfig ordered = cfg;
    if (cfg.kind != SourceKind::Csv) {
        ordered.query += " ORDER BY ";
        for (size_t i = 0; i < cfg.pkCols.size(); i++) {
            if (i) ordered.query += ", ";
            ordered.query += cfg.pkCols[i];
        }
    }

    std::vector<std::string> keys;
    auto stream = makeRowStream(ordered);
    stream->forEach([&](const Row& row) {
        keys.push_back(rowKey(row));
    });

    const uint32_t b = tree.b();
    const size_t   n = keys.size();
    for (size_t i = 0; i < n; i++) {
        uint32_t bkt = static_cast<uint32_t>((static_cast<uint64_t>(i) * b) / n);
        if (bkt >= b) bkt = b - 1;  // guard the i == n-1 rounding edge case
        tree.insertAt(std::move(keys[i]), bkt);
    }
    tree.build();
}

// ── Source ────────────────────────────────────────────────────────────────

void MBTSource::init(const DbConfig& cfg) {
    buildTree(tree_, cfg);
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
    buildTree(tree_, cfg);
}

std::optional<Message> MBTVerifier::process(const Message& msg) {
    if (awaiting_keys_) {
        // Final round: receive differing bucket keys and report all of them
        // as differences — no sorted merge against the local bucket.
        size_t pos = 1;  // skip message-type byte

        const auto& local_buckets = tree_.buckets();

        uint32_t count = r32(msg, pos);
        for (uint32_t b = 0; b < count; b++) {
            uint32_t idx       = r32(msg, pos);
            uint32_t key_count = r32(msg, pos);

            for (uint32_t k = 0; k < key_count; k++)
                differences_.push_back(rStr(msg, pos));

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
