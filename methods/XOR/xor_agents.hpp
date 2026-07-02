// methods/XOR/xor_agents.hpp
#pragma once
#include <optional>
#include <string>
#include <vector>
#include "../../core_code/agent.hpp"

// Two-round XOR filter reconciliation (same protocol shape as Bloom):
//   Round 1 — source builds an xor8 filter over its keys and sends it;
//             verifier finds keys absent from the filter (verifier-only diffs)
//             and replies with its own xor8 filter.
//   Round 2 — source checks its keys against the verifier filter, sends the
//             missing ones (source-only diffs); verifier appends them and done.
//
// xor8 has ~0.3% false-positive rate (vs ~1% for a 10-bit Bloom filter) and
// uses exactly 9.84 bits/key, making it more space-efficient than Bloom.
// False positives suppress true differences → expect non-zero FP at very high d.

class XorFilterSource : public SourceAgent {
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

class XorFilterVerifier : public VerifierAgent {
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
