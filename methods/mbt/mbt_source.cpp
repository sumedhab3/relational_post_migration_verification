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
// adjacent primary keys can land in unrelated buckets, AND unstable under
// non-key edits, since corrupting one column changes rowKey(row) and can
// move the row to a different bucket on just one side.
//
// If DbConfig::pkCols is set, a row's bucket is instead computed straight
// from its primary key's own bytes, with no hashing: pkKey(row, pkCols) —
// see row.hpp — formats each column as "col=val|", and keyToOrderedU64
// below strips every "col=" prefix and "|" delimiter, keeping just the
// concatenated value bytes (so a long or multi-column pkCols name never
// eats into the budget below), then reads the last 8 of those value bytes
// as a big-endian integer. That's divided by a fixed width = 2^64/b, so
// bucket boundaries are the b-1 evenly spaced cut points i*width, a pure
// function of b alone. Skipping the hash means byte order is preserved, so
// unlike hashing, keys whose values are lexicographically close near the
// end usually land in the same or a neighboring bucket. Three properties
// fall out of this:
//   - Per-row invariance: a row's bucket depends only on its own primary
//     key. Inserting or deleting any other row never moves it — unlike the
//     position-based chunking this replaced (row i of n -> bucket
//     floor(i*b/n)), where every row after an insert/delete shifts by one
//     position and can cross into a different bucket even though its own
//     key was untouched.
//   - Content-change stability: a row whose non-key columns changed still
//     lands in the same bucket on both sides (only pkCols feed the bucket
//     computation), so only that bucket's hash mismatches — the row never
//     scatters to an unrelated bucket on just one side.
//   - No coordination needed: both sides derive identical boundaries from
//     b alone, so this needs no new DbConfig field, no query change (the
//     "ORDER BY <pkCols>" this replaced, and the Csv must-be-presorted
//     requirement that came with it, are both gone — buildTree is now a
//     single streaming pass), and no data-dependent setup like sampling
//     the actual min/max primary key.
// Caveat: keyToOrderedU64 only looks at a key's last 8 value bytes (column
// names and delimiters stripped first, but not counted against that
// budget), so two keys whose values share an 8-byte suffix collapse to the
// same value, and — since the tail holds the least-significant end of a
// numeric value — ordering runs by trailing digits first, not overall
// magnitude (e.g. id=101 and id=201 compare by "101" vs "201", not by the
// numeric value).

#include <limits>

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

// Reads a pkKey()-formatted key's trailing value bytes as a big-endian
// magnitude, so that byte-wise (lexicographic) suffix order of the values
// matches numeric order of the result — unlike a hash, which scrambles it.
// pkKey() formats each column as "col=val|"; only the "val" between each
// '=' and '|' feeds v, so column names and delimiters never displace actual
// value bytes out of the window. Shifting every value byte through v and
// keeping only the low 64 bits both zero-pads short values (on the left, so
// the last byte always lands in v's lowest-order position) and truncates
// long ones to their last 8 bytes (see caveat above) — no length checks
// needed.
static uint64_t keyToOrderedU64(const std::string& key) {
    uint64_t v = 0;
    size_t pos = 0;
    while (true) {
        size_t eq = key.find('=', pos);
        if (eq == std::string::npos) break;
        size_t bar = key.find('|', eq + 1);
        if (bar == std::string::npos) break;
        for (size_t i = eq + 1; i < bar; i++)
            v = (v << 8) | static_cast<unsigned char>(key[i]);
        pos = bar + 1;
    }
    return v;
}

// Populates tree from cfg's row stream and builds it. With cfg.pkCols empty,
// this is the original hash bucketing. With cfg.pkCols set, each row's
// bucket is a fixed range partition over its primary key's own byte order
// instead — see the bucket-assignment note above.
static void buildTree(MBTTree& tree, const DbConfig& cfg) {
    auto stream = makeRowStream(cfg);

    if (cfg.pkCols.empty()) {
        stream->forEach([&](const Row& row) {
            tree.insert(rowKey(row));
        });
        tree.build();
        return;
    }

    const uint32_t b     = tree.b();
    const uint64_t width = (std::numeric_limits<uint64_t>::max() / b) + 1;
    stream->forEach([&](const Row& row) {
        uint32_t bkt = static_cast<uint32_t>(keyToOrderedU64(pkKey(row, cfg.pkCols)) / width);
        if (bkt >= b) bkt = b - 1;  // guard the top edge, since width was rounded up
        tree.insertAt(rowKey(row), bkt);
    });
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
