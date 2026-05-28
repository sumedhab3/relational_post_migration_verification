// methods/PBS/pbs_source.cpp
//
// PBS (Partition-Based Set Reconciliation) implementation.
//
// Protocol (multi-round):
//   1. Source and verifier split items into groupNum partitions via a shared hash.
//   2. Each round, source encodes a BCH sketch per active group and sends it.
//   3. Verifier decodes (merging its own sketch), returns XOR-sum results.
//   4. Source reconciles; groups that overflow (t_+1) are split into sub-groups.
//      New group IDs are communicated to the verifier in the next sketch header.
//   5. When all groups reconcile, source sends a final message with
//      source-unique string keys and verifier-unique uint64 hashes.
//   6. Verifier maps those hashes to its keys and reports all differences.
//
// Memory measurement correctness:
//   The harness resets currentBytes=0 at the start of each MeasureScope. Freeing
//   memory allocated in a prior scope produces underflow (size_t wraps to ~2^64).
//   We avoid this by deferring all non-trivial destructions to class destructors,
//   which run after all measurement scopes have ended.

#include "pbs_agents.hpp"
#include "agent.hpp"
#include "datasource.hpp"
#include <algorithm>
#include <cstring>
#include <iostream>

// ── Serialization helpers ─────────────────────────────────────────────────────

static void w8(Message& buf, uint8_t v) {
    buf.push_back(std::byte(v));
}

static void w32(Message& buf, uint32_t v) {
    for (int i = 0; i < 4; ++i)
        buf.push_back(std::byte((v >> (8 * i)) & 0xFF));
}

static void w64(Message& buf, uint64_t v) {
    for (int i = 0; i < 8; ++i)
        buf.push_back(std::byte((v >> (8 * i)) & 0xFF));
}

static void wStr(Message& buf, const std::string& s) {
    w32(buf, static_cast<uint32_t>(s.size()));
    for (char c : s) buf.push_back(std::byte(static_cast<uint8_t>(c)));
}

static void wRaw(Message& buf, const unsigned char* data, size_t n) {
    for (size_t i = 0; i < n; ++i) buf.push_back(std::byte(data[i]));
}

struct Reader {
    const Message& buf;
    size_t pos = 0;

    uint8_t r8() { return static_cast<uint8_t>(buf[pos++]); }

    uint32_t r32() {
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i)
            v |= (static_cast<uint32_t>(buf[pos++]) << (8 * i));
        return v;
    }

    uint64_t r64() {
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i)
            v |= (static_cast<uint64_t>(buf[pos++]) << (8 * i));
        return v;
    }

    std::string rStr() {
        uint32_t len = r32();
        std::string s(len, '\0');
        for (uint32_t i = 0; i < len; ++i) s[i] = static_cast<char>(buf[pos++]);
        return s;
    }

    // Returns a heap-allocated buffer; caller is responsible (or passes to decode()).
    unsigned char* rBytes(uint32_t n) {
        auto* out = new unsigned char[n];
        std::memcpy(out, reinterpret_cast<const uint8_t*>(&buf[pos]), n);
        pos += n;
        return out;
    }
};

// ── Item hash ─────────────────────────────────────────────────────────────────

// Hash a row key to a 64-bit item for PBS. XXH64 is available via PBS.hpp.
static uint64_t itemHash(const std::string& key) {
    return XXH64(key.data(), key.size(), 0xDEADBEEFDEADBEEFULL);
}

// ── Disposition wire helpers ──────────────────────────────────────────────────

static void writeDoneAndSplits(Message& msg,
                                const std::vector<uint32_t>& doneIds,
                                const std::vector<PBSSplitEvent>& splitEvents) {
    w32(msg, static_cast<uint32_t>(doneIds.size()));
    for (uint32_t id : doneIds) w32(msg, id);

    w32(msg, static_cast<uint32_t>(splitEvents.size()));
    for (const auto& se : splitEvents) {
        w32(msg, se.oldId);
        w32(msg, se.splitSeed);
        w32(msg, static_cast<uint32_t>(se.newIds.size()));
        for (uint32_t nid : se.newIds) w32(msg, nid);
    }
}

// Read disposition header and update the verifier's remotes map.
// Done IDs are added to doneIds (not erased) to avoid cross-scope frees.
// Split events create new sub-remotes in remotes.
static void applyDoneAndSplits(Reader& r,
                                std::unordered_map<uint32_t, Remote>& remotes,
                                std::unordered_set<uint32_t>& doneIds,
                                uint32_t logn, uint32_t t) {
    (void)logn; (void)t;

    uint32_t numDone = r.r32();
    for (uint32_t i = 0; i < numDone; ++i)
        doneIds.insert(r.r32());

    uint32_t numSplits = r.r32();
    for (uint32_t i = 0; i < numSplits; ++i) {
        uint32_t oldId     = r.r32();
        uint32_t splitSeed = r.r32();
        uint32_t numNew    = r.r32();
        std::vector<uint32_t> newIds(numNew);
        for (uint32_t j = 0; j < numNew; ++j) newIds[j] = r.r32();

        auto it = remotes.find(oldId);
        if (it != remotes.end()) {
            auto subs = it->second.split(numNew, splitSeed);
            for (uint32_t j = 0; j < numNew && j < subs.size(); ++j)
                remotes.emplace(newIds[j], std::move(subs[j]));
        }
        // Mark old remote as retired; never erase (avoids cross-scope free).
        doneIds.insert(oldId);
    }
}

// ── PBSSource ─────────────────────────────────────────────────────────────────

PBSSource::PBSSource(uint32_t logn, uint32_t t,
                     uint32_t groupNum, uint32_t splitNum, uint32_t seed)
    : logn_(logn), t_(t), groupNum_(groupNum), splitNum_(splitNum), seed_(seed) {}

void PBSSource::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        std::string key = rowKey(row);
        uint64_t h      = itemHash(key);
        hashToKey_[h]   = key;
    });

    // Reserve small vectors now so they won't reallocate across scopes later.
    doneIds_.reserve(groupNum_ * 4);
    splitEvents_.reserve(groupNum_);

    // Build initial host groups. Keep a vector of iterators for O(1) lookup by
    // group index — std::list iterators stay valid across splices.
    std::vector<std::list<PBSHostEntry>::iterator> groupIters;
    groupIters.reserve(groupNum_);
    for (uint32_t i = 0; i < groupNum_; ++i) {
        active_.emplace_back(nextId_++, logn_, t_);
        groupIters.push_back(std::prev(active_.end()));
    }

    for (const auto& [h, _] : hashToKey_) {
        uint32_t gi = myhash(h, seed_) % groupNum_;
        groupIters[gi]->host.items_.insert(h);
    }
    for (auto& ge : active_)
        ge.host.init_checksum();
}

Message PBSSource::nextMessage() {
    Message msg;

    if (!sketchPhase_) {
        // Final message (type 1): last-round dispositions + unique items.
        w8(msg, 0x01);
        writeDoneAndSplits(msg, doneIds_, splitEvents_);
        doneIds_.clear();
        splitEvents_.clear();

        w32(msg, static_cast<uint32_t>(mineHashes_.size()));
        for (uint64_t h : mineHashes_) {
            auto it = hashToKey_.find(h);
            wStr(msg, it != hashToKey_.end() ? it->second : std::string{});
        }
        w32(msg, static_cast<uint32_t>(otherHashes_.size()));
        for (uint64_t h : otherHashes_) w64(msg, h);

        done_ = true;
        return msg;
    }

    // Sketch round (type 0).
    w8(msg, 0x00);
    w32(msg, round_);

    writeDoneAndSplits(msg, doneIds_, splitEvents_);
    doneIds_.clear();
    splitEvents_.clear();

    // splice() transfers all nodes from active_ to pending_ in O(1) with zero
    // allocation or deallocation — the only correct cross-scope list operation.
    pending_.splice(pending_.end(), active_);

    w32(msg, static_cast<uint32_t>(pending_.size()));
    for (auto& ge : pending_) {
        ge.host.create_sketch(seed_ + round_);
        size_t sketchSize = minisketch_serialized_size(ge.host.sketch_);
        unsigned char* buf = ge.host.encode();  // destroys sketch_, allocs buf

        w32(msg, ge.id);
        w32(msg, static_cast<uint32_t>(sketchSize));
        wRaw(msg, buf, sketchSize);
        delete[] buf;
    }

    ++round_;
    return msg;
}

void PBSSource::handleResponse(const Message& feedback) {
    Reader r{feedback};
    uint32_t numGroups = r.r32();

    for (uint32_t gi = 0; gi < numGroups; ++gi) {
        uint32_t gid        = r.r32();
        uint32_t numResults = r.r32();
        std::vector<uint64_t> results(numResults);
        for (uint32_t i = 0; i < numResults; ++i)
            results[i] = r.r64();

        auto jt = std::find_if(pending_.begin(), pending_.end(),
                               [gid](const PBSHostEntry& e) { return e.id == gid; });
        if (jt == pending_.end()) continue;

        if (results[0] == t_ + 1) {
            // Group overflowed: split, then defer destruction of the parent entry.
            uint32_t splitSeed = seed_ + (round_ - 1);
            auto subs = jt->host.split(splitNum_, splitSeed);

            PBSSplitEvent se{jt->id, splitSeed, {}};
            for (auto& sh : subs) {
                uint32_t newId = nextId_++;
                se.newIds.push_back(newId);
                active_.emplace_back(newId, std::move(sh));
            }
            splitEvents_.push_back(std::move(se));

            // splice() removes the node from pending_ and appends it to graveyard_
            // in O(1) with no allocation or deallocation.  The node (and its Host's
            // init()-scope items_) will be freed only when ~PBSSource() runs, at
            // which point g_allocState.active == false — no underflow.
            graveyard_.splice(graveyard_.end(), pending_, jt);

        } else {
            int ret = jt->host.reconcile(results);
            if (ret == 0) {
                for (uint64_t h : jt->host.mines_)  mineHashes_.push_back(h);
                for (uint64_t h : jt->host.others_) otherHashes_.push_back(h);
                doneIds_.push_back(jt->id);
                graveyard_.splice(graveyard_.end(), pending_, jt);
            } else {
                // Checksum mismatch: retry. splice() avoids alloc/free.
                active_.splice(active_.end(), pending_, jt);
            }
        }
    }

    // Safety: move any unmatched pending entries to graveyard rather than freeing.
    graveyard_.splice(graveyard_.end(), pending_);

    if (active_.empty()) {
        sketchPhase_ = false;
    }
}

bool PBSSource::done() const { return done_; }

// ── PBSVerifier ───────────────────────────────────────────────────────────────

PBSVerifier::PBSVerifier(uint32_t logn, uint32_t t,
                         uint32_t groupNum, uint32_t splitNum, uint32_t seed)
    : logn_(logn), t_(t), groupNum_(groupNum), splitNum_(splitNum), seed_(seed) {}

void PBSVerifier::init(const DbConfig& cfg) {
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        std::string key = rowKey(row);
        uint64_t h      = itemHash(key);
        hashToKey_[h]   = key;
    });

    // Reserve remotes_ with ample bucket capacity so the map never rehashes
    // during measurement (a rehash would free the init()-scope bucket array
    // in a later scope, causing underflow).
    remotes_.reserve(groupNum_ * 1024);

    // Build initial remote groups using the same partition as source.
    for (uint32_t i = 0; i < groupNum_; ++i)
        remotes_.emplace(i, Remote(logn_, t_));

    for (const auto& [h, _] : hashToKey_) {
        uint32_t gi = myhash(h, seed_) % groupNum_;
        remotes_.at(gi).items_.insert(h);
    }
    for (auto& [id, remote] : remotes_)
        remote.init_checksum();
}

std::optional<Message> PBSVerifier::process(const Message& msg) {
    Reader r{msg};
    uint8_t type = r.r8();

    if (type == 0x01) {
        // Final message: apply last-round dispositions (informational only),
        // then collect all unique-item keys.
        applyDoneAndSplits(r, remotes_, doneIds_, logn_, t_);

        uint32_t numMines = r.r32();
        for (uint32_t i = 0; i < numMines; ++i) {
            std::string key = r.rStr();
            if (!key.empty()) differences_.push_back(std::move(key));
        }
        uint32_t numOthers = r.r32();
        for (uint32_t i = 0; i < numOthers; ++i) {
            uint64_t h  = r.r64();
            auto it = hashToKey_.find(h);
            if (it != hashToKey_.end())
                differences_.push_back(it->second);
            else
                std::cerr << "[PBS] unknown other hash 0x" << std::hex << h << "\n";
        }
        done_ = true;
        return std::nullopt;
    }

    // Sketch round (type 0).
    uint32_t round = r.r32();

    // Apply dispositions from the previous round.
    // Never erases from remotes_ — done/split IDs are added to doneIds_ so
    // they are skipped below without freeing any init()-scope Remote storage.
    applyDoneAndSplits(r, remotes_, doneIds_, logn_, t_);

    uint32_t numGroups = r.r32();
    Message reply;
    w32(reply, numGroups);

    for (uint32_t gi = 0; gi < numGroups; ++gi) {
        uint32_t gid      = r.r32();
        uint32_t sketchSz = r.r32();
        unsigned char* buf = r.rBytes(sketchSz);  // decode() will delete[] this

        w32(reply, gid);

        auto it = remotes_.find(gid);
        if (it == remotes_.end() || doneIds_.count(gid)) {
            delete[] buf;
            w32(reply, 1);
            w64(reply, static_cast<uint64_t>(t_) + 1);
            continue;
        }
        Remote& remote = it->second;
        remote.create_sketch(seed_ + round);
        auto results = remote.decode(buf);  // buf deleted inside decode()

        w32(reply, static_cast<uint32_t>(results.size()));
        for (uint64_t v : results) w64(reply, v);
    }

    return reply;
}

bool PBSVerifier::done() const { return done_; }

ReconciliationResult PBSVerifier::result() const { return {differences_}; }
