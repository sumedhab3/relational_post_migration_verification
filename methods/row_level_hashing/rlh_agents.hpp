// methods/row_level_hashing/rlh_agents.hpp
#pragma once
#include <optional>
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <cstdint>
#include "../../core_code/agent.hpp"

// Two-round row-level hashing reconciliation:
//   Round 1 — source hashes all row keys (XXH64) and sends the full hash set.
//   Verifier hashes its own rows, identifies:
//     - verifier-only hashes (not in source set) → already known as diffs
//     - source-only hashes (in source set but not local) → sends these back to source
//   Round 2 — source maps the requested hashes back to actual row keys and sends them.
//   Verifier appends those source-only keys to its diff list and is done.

class RLHSource : public SourceAgent {
public:
    void    init(const DbConfig& cfg)               override;
    Message nextMessage()                           override;
    void    handleResponse(const Message& feedback) override;
    bool    done()          const                   override;

private:
    // hash → {rowKey, occurrence count}
    std::unordered_map<uint64_t, std::pair<std::string, int>> hashData_;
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
    // hash → {rowKey, occurrence count}
    std::unordered_map<uint64_t, std::pair<std::string, int>> hashData_;
    std::vector<std::string> differences_;
    int  round_ = 0;
    bool done_  = false;
};
