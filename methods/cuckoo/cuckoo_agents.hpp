// methods/cuckoo/cuckoo_agents.hpp
#pragma once
#include <optional>
#include <string>
#include <vector>
#include "../../core_code/agent.hpp"

// Cuckoo Filter Set Reconciliation — symmetric, streaming design
//
// Both agents build a cuckoo filter over their own dataset during init().
// Keys are never held in memory beyond that construction pass; only the
// compact filter (~n * bitsPerFP / 8 bytes) is kept.  For 6 M rows at
// 16-bit fingerprints that is ~16 MB vs ~1.2 GB for a full in-memory key set.
//
// Protocol (2 rounds, 3 messages):
//
//   Round 1 — Source → Verifier:  CF(S)
//     Source sends its serialised cuckoo filter.
//
//   Round 1 reply — Verifier → Source:  CF(V)
//     Verifier re-streams its dataset, tests every key against CF(S), and
//     accumulates V \ S (lookup = false → definitely not in S).  It then
//     replies with its own filter CF(V).
//
//   Round 2 — Source → Verifier:  S \ V keys
//     Source re-streams its dataset, tests every key against CF(V), and
//     sends the keys where lookup = false (S \ V).
//
//   Final result:
//     Verifier holds V \ S (from its own re-stream) and receives S \ V from
//     source.  Their union is the reported symmetric difference.
//
// Accuracy:
//   Zero false positives — a key is only reported as a difference when it
//   definitively fails a filter lookup (cuckoo filters have zero false
//   negatives, so no in-set element is ever missed by the lookup).
//   False negative rate ≈ FPR of the filter ≈ 2 * bucketSize / 2^bitsPerFP.
//   With the defaults (16 bits, 4 slots) FPR ≈ 0.006 %.
//
// Parameters:
//   bitsPerFP  — fingerprint length in bits (4–31; more → lower FPR and
//                larger filter).  Default 16 gives FPR ≈ 0.006 %.
//   bucketSize — slots per bucket (1–8; 4 is standard).

class CuckooFilterSource : public SourceAgent {
public:
    explicit CuckooFilterSource(int bitsPerFP = 16, int bucketSize = 4);

    void    init(const DbConfig& cfg)             override;
    Message nextMessage()                         override;
    void    handleResponse(const Message& reply)  override;
    bool    done() const                          override;

private:
    int bitsPerFP_;
    int bucketSize_;

    DbConfig cfg_;          // saved for the round-2 re-stream
    Message  filterMsg_;    // serialised CF(S)
    Message  cfvMsg_;       // received CF(V), used in round-2 re-stream

    enum class State { SEND_FILTER, SEND_SDIFF, DONE };
    State state_ = State::SEND_FILTER;
};

class CuckooFilterVerifier : public VerifierAgent {
public:
    explicit CuckooFilterVerifier(int bitsPerFP = 16, int bucketSize = 4);

    void                   init(const DbConfig& cfg)   override;
    std::optional<Message> process(const Message& msg) override;
    bool                   done() const                override;
    ReconciliationResult   result() const              override;

private:
    int bitsPerFP_;
    int bucketSize_;

    DbConfig cfg_;          // saved for the round-1 re-stream
    Message  cfvMsg_;       // serialised CF(V), returned as round-1 reply

    std::vector<std::string> differences_; // V \ S (local) + S \ V (from source)
    int  round_ = 0;
    bool done_  = false;
};
