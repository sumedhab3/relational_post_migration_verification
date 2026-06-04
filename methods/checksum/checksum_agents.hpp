// methods/checksum/checksum_agents.hpp
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "../../core_code/agent.hpp"

// One-shot protocol: source computes one XXH64 fingerprint per column
// (XOR of each cell's hash across all rows) and sends all fingerprints.
// Verifier does the same and compares column by column.
// Detection-only: returns empty reportedKeys when tables agree, or
// "__CHECKSUM_MISMATCH__:<col>" for each mismatched column.
//
// Per-column XOR is order-independent so no ORDER BY is required.
// Collision probability is 1/2^64 per column.  Collision probability is 1/2^64.

class ChecksumSource : public SourceAgent {
public:
    void    init(const DbConfig& cfg) override;
    Message nextMessage()             override;
    bool    done() const              override;

private:
    Message msg_;
    bool    done_     = false;
};

class ChecksumVerifier : public VerifierAgent {
public:
    void                   init(const DbConfig& cfg)   override;
    std::optional<Message> process(const Message& msg) override;
    bool                   done() const                override;
    ReconciliationResult   result() const              override;

private:
    std::vector<std::pair<std::string, uint64_t>> localChecksums_;
    std::vector<std::string>                       mismatchedCols_;
    bool                                           done_ = false;
};
