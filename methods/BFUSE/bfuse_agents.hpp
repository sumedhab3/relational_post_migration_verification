// methods/BFUSE/bfuse_agents.hpp
#pragma once
#include <optional>
#include <string>
#include <vector>
#include "../../core_code/agent.hpp"

// Two-round binary fuse filter reconciliation (same protocol shape as XOR):
//   Round 1 — source builds a binary_fuse8 filter over its keys and sends it;
//             verifier finds keys absent from the filter (verifier-only diffs)
//             and replies with its own binary_fuse8 filter.
//   Round 2 — source checks its keys against the verifier filter, sends the
//             missing ones (source-only diffs); verifier appends them and done.
//
// binary_fuse8 has ~0.4% false-positive rate and uses ~9-9.9 bits/key
// (fewer than xor8's 1.23x space overhead in the worst case, smaller
// static overhead for larger key counts). False positives suppress true
// differences → expect non-zero FN at very high d.

class BFuseSource : public SourceAgent {
public:
    void    init(const DbConfig& cfg)               override;
    Message nextMessage()                           override;
    void    handleResponse(const Message& feedback) override;
    bool    done()          const                   override;

private:
    std::vector<std::string> keys_;
    Message round2Msg_;
    bool    sentRound1_ = false;
    bool    done_       = false;
};

class BFuseVerifier : public VerifierAgent {
public:
    void                   init(const DbConfig& cfg)   override;
    std::optional<Message> process(const Message& msg) override;
    bool                   done()    const             override;
    ReconciliationResult   result()  const             override;

private:
    std::vector<std::string> localKeys_;
    std::vector<std::string> differences_;
    int    round_ = 0;
    bool   done_  = false;
};
