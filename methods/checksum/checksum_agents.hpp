// methods/checksum/checksum_agents.hpp
#pragma once
#include <optional>
#include <string>
#include "../../core_code/agent.hpp"

// One-shot protocol: source XORs XXH64(rowKey(row)) for every row into a
// single 64-bit fingerprint and sends it.  Verifier computes its own
// fingerprint and compares.  Detection-only: returns empty reportedKeys when
// tables are equal, or "__CHECKSUM_MISMATCH__" when they differ.
//
// The fingerprint is order-independent (XOR is commutative/associative) so
// no ORDER BY is required on either side.  Collision probability is 1/2^64.

class ChecksumSource : public SourceAgent {
public:
    void    init(const DbConfig& cfg) override;
    Message nextMessage()             override;
    bool    done() const              override;
    double  pgLoadNs() const          override { return pgLoadNs_; }

private:
    Message msg_;
    bool    done_     = false;
    double  pgLoadNs_ = 0.0;
};

class ChecksumVerifier : public VerifierAgent {
public:
    void                   init(const DbConfig& cfg)   override;
    std::optional<Message> process(const Message& msg) override;
    bool                   done() const                override;
    ReconciliationResult   result() const              override;
    double                 pgLoadNs() const            override { return pgLoadNs_; }

private:
    uint64_t localChecksum_ = 0;
    bool     equal_         = true;
    bool     done_          = false;
    double   pgLoadNs_      = 0.0;
};
