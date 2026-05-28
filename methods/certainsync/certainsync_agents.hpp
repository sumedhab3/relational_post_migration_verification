// methods/certainsync/certainsync_agents.hpp
#pragma once
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
#include "../../core_code/agent.hpp"
#include "../../include/certainsync/certainsync.hpp"

// CertainSync OLS set-reconciliation — multi-round rateless IBF protocol.
//
// Protocol overview:
//   Round k (expansion phase):
//     Source calls add_symbols() for iteration k and sends the new delta
//     (exactly `order` cells).  The verifier builds its own iteration-k cells,
//     computes diff_cells = src_delta - ver_delta for that iteration, appends to
//     its running diff accumulator, and attempts to peel the full diff.
//     If peeling succeeds the verifier enters the key-resolution phase;
//     otherwise it returns a 1-byte "need more" feedback.
//
//   Key-resolution phase (phase 2):
//     Decoded source-only symbols (uint64_t) cannot be looked up in the
//     verifier's local key map because those rows only exist on the source.
//     The verifier sends a query message listing those symbol values; the
//     source looks them up in its symToKey_ map and replies with the key strings.
//     Both sides then declare done.
//
//   Failure:
//     If maxIter rounds pass without a successful decode the verifier appends
//     "__CS_OLS_PEELING_FAILED__" and signals done without a phase-2 query.
//
// Parameters:
//   order   : OLS order (prime).  Cells per iteration = order.
//             Symbols are hashed to [1, order²]; expected collision pairs in
//             the diff ≈ d²/(2·order²).  order=65537 (F4 prime) gives <0.03%
//             collisions for d≤1.3M.
//   maxIter : Hard cap on expansion rounds before declaring failure.

enum class CSPhase { EXPANSION, KEY_RESOLUTION };

class CertainSyncOLSSource : public SourceAgent {
public:
    explicit CertainSyncOLSSource(uint64_t order = 65537, uint64_t maxIter = 200);

    void    init(const DbConfig& cfg) override;
    Message nextMessage()             override;
    void    handleResponse(const Message& feedback) override;
    bool    done() const              override;

private:
    uint64_t                              order_;
    uint64_t                              maxIter_;
    std::vector<uint256_t>                symbols_;
    std::unordered_map<uint64_t, std::string> symToKey_;
    InvertibleBloomFilter                 ibf_;
    uint64_t                              iteration_ = 0;
    CSPhase                               phase_     = CSPhase::EXPANSION;
    bool                                  done_      = false;
    Message                               keyReply_; // pre-built phase-2 reply
};

class CertainSyncOLSVerifier : public VerifierAgent {
public:
    explicit CertainSyncOLSVerifier(uint64_t order = 65537, uint64_t maxIter = 200);

    void                   init(const DbConfig& cfg)   override;
    std::optional<Message> process(const Message& msg) override;
    bool                   done() const                override;
    ReconciliationResult   result() const              override;

private:
    uint64_t                              order_;
    uint64_t                              maxIter_;
    std::vector<uint256_t>                symbols_;
    std::unordered_map<uint64_t, std::string> symToKey_;
    std::vector<IBFCell>                  diffCells_; // accumulated src-ver diff
    uint64_t                              iteration_ = 0;
    OLSMapping                            mapping_;
    XXHash64Hash                          hasher_;
    std::vector<std::string>              differences_;
    CSPhase                               phase_     = CSPhase::EXPANSION;
    bool                                  done_      = false;
};
