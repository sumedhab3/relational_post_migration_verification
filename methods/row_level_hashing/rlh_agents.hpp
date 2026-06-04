// methods/row_level_hashing/rlh_agents.hpp
#pragma once
#include <optional>
#include <string>
#include <vector>
#include <unordered_map>
#include <cstdint>
#include "../../core_code/agent.hpp"

// Two-round row-level hashing reconciliation:
//   Round 1 — source hashes all rows (XXH64), stores them in a sorted array,
//   and serializes it to send to the verifier.  An unordered_map keeps the
//   hash→rowString mapping for round-2 lookups.
//   Verifier builds the same structures locally, then uses a two-pointer merge
//   on the two sorted arrays to find differences:
//     - verifier-only hashes → row string looked up in local hashToRow_ map
//     - source-only hashes   → hash list sent back to source as a request
//   Round 2 — source maps the requested hashes to row strings and sends them.
//   Verifier appends those strings to its diff list and is done.

class RLHSource : public SourceAgent {
public:
    void    init(const DbConfig& cfg)               override;
    Message nextMessage()                           override;
    void    handleResponse(const Message& feedback) override;
    bool    done()          const                   override;

private:
    std::vector<uint64_t>                    sortedHashes_;
    std::unordered_map<uint64_t, std::string> hashToRow_;
    Message round2Msg_;
    bool    sentRound1_ = false;
    bool    done_       = false;
};

class RLHVerifier : public VerifierAgent {
public:
    void                   init(const DbConfig& cfg)   override;
    std::optional<Message> process(const Message& msg) override;
    bool                   done()    const             override;
    ReconciliationResult   result()  const             override;

private:
    std::vector<uint64_t>                    sortedHashes_;
    std::unordered_map<uint64_t, std::string> hashToRow_;
    std::vector<std::string> differences_;
    int  round_ = 0;
    bool done_  = false;
};
