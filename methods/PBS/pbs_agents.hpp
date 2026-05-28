// methods/PBS/pbs_agents.hpp
//
// Partition-Based Set Reconciliation (PBS) agents.
// Based on: "PBS: A Practical Algorithm for Optimal Set Reconciliation"
// (Gao, Gauthier, Yun, 2022).
//
// Protocol (multi-round):
//   Both sides split their items into groups via a shared hash.
//   Each round, Source encodes a BCH sketch per active group and sends it.
//   Verifier decodes (merging its own sketch), returns XOR-sum results.
//   Source reconciles; groups that overflow are split into sub-groups and new
//   group IDs are communicated to the verifier in the next sketch message.
//   When all groups reconcile, Source sends a final message with
//   source-unique string keys and verifier-unique uint32 hashes.
//   Verifier maps those hashes to its own keys and reports all differences.
//
// ── Memory measurement note ───────────────────────────────────────────────
// The harness resets currentBytes=0 at the start of every scope. Freeing
// memory allocated in a prior scope underflows the size_t counter, producing
// astronomically large "peak heap" readings. To avoid this:
//
//   Source: active_ and pending_ are std::list, moved via splice() (zero
//     alloc/free). Done and split entries are moved into graveyard_ (also a
//     list). graveyard_ is only destroyed in the PBSSource destructor, which
//     runs outside all MeasureScope windows (g_allocState.active == false).
//
//   Verifier: remotes_ is never erased during measurement. Done/split IDs
//     are added to doneIds_ so they are skipped without freeing their storage.
//     The map is reserved at init() time to prevent mid-measurement rehashing.
//
// Parameters:
//   logn:     sketch bits — universe = 2^logn−1 positions
//   t:        sketch capacity per group (max decodable diffs per round)
//   groupNum: initial partition count
//   splitNum: sub-partition count when a group overflows
//   seed:     base hash seed (governs partitioning and per-round sketch seeds)
#pragma once
#include <list>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <set>
#include <vector>
#include "../../core_code/agent.hpp"
#include "../../include/PBS.hpp"

// ── Shared types ──────────────────────────────────────────────────────────────

struct PBSSplitEvent {
    uint32_t              oldId;
    uint32_t              splitSeed;
    std::vector<uint32_t> newIds;
};

struct PBSHostEntry {
    uint32_t id;
    Host     host;

    PBSHostEntry(uint32_t id_, uint32_t logn, uint32_t t)
        : id(id_), host(logn, t) {}

    PBSHostEntry(uint32_t id_, Host h)
        : id(id_), host(std::move(h)) {}
};

// ── PBSSource ─────────────────────────────────────────────────────────────────

class PBSSource : public SourceAgent {
public:
    explicit PBSSource(uint32_t logn     = 8,
                       uint32_t t        = 10,
                       uint32_t groupNum = 4,
                       uint32_t splitNum = 2,
                       uint32_t seed     = 42);

    void    init(const DbConfig& cfg)               override;
    Message nextMessage()                            override;
    void    handleResponse(const Message& feedback) override;
    bool    done() const                             override;

private:
    uint32_t logn_, t_, groupNum_, splitNum_, seed_;
    uint32_t round_       = 0;
    bool     done_        = false;
    bool     sketchPhase_ = true;

    std::unordered_map<uint64_t, std::string> hashToKey_;

    uint32_t nextId_ = 0;

    // std::list avoids reallocation — nodes are moved via splice() at zero cost.
    // All three lists are only destroyed in the PBSSource destructor, which runs
    // outside any MeasureScope, so their deferred frees never trigger underflow.
    std::list<PBSHostEntry> active_;    // groups queued for the next round
    std::list<PBSHostEntry> pending_;   // groups sent this round, awaiting results
    std::list<PBSHostEntry> graveyard_; // done/split entries deferred until ~PBSSource

    // Small vectors reserved at init() time so they don't cross-scope reallocate.
    std::vector<uint32_t>    doneIds_;
    std::vector<PBSSplitEvent> splitEvents_;

    // Lists so each push_back is one new node — no reallocation across scopes.
    std::list<uint64_t> mineHashes_;
    std::list<uint64_t> otherHashes_;
};

// ── PBSVerifier ───────────────────────────────────────────────────────────────

class PBSVerifier : public VerifierAgent {
public:
    explicit PBSVerifier(uint32_t logn     = 8,
                         uint32_t t        = 10,
                         uint32_t groupNum = 4,
                         uint32_t splitNum = 2,
                         uint32_t seed     = 42);

    void                   init(const DbConfig& cfg)   override;
    std::optional<Message> process(const Message& msg) override;
    bool                   done() const                override;
    ReconciliationResult   result() const              override;

private:
    uint32_t logn_, t_, groupNum_, splitNum_, seed_;
    bool     done_ = false;

    std::unordered_map<uint64_t, std::string> hashToKey_;

    // remotes_ is reserved at init() and NEVER erased during measurement.
    // Done and split IDs are tracked in doneIds_ so they are skipped without
    // freeing any init()-scope storage mid-measurement.
    std::unordered_map<uint32_t, Remote> remotes_;
    std::unordered_set<uint32_t>         doneIds_;

    std::vector<std::string> differences_;
};
