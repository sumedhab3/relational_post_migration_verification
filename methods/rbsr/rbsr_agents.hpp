// methods/rbsr/rbsr_agents.hpp
#pragma once
#include <optional>
#include <string>
#include <vector>
#include "../../core_code/agent.hpp"

// Range-Based Set Reconciliation (RBSR).
// Based on: Aljoscha Meyer, "Range-Based Set Reconciliation", arXiv:2212.13567
//
// Protocol (multi-round, interactive):
//   1. Source sends a fingerprint for its full element range.
//   2. Verifier compares fingerprints.  On a match the range is resolved.
//      On a mismatch the verifier either:
//        a. Requests the source's element list (range is small), or
//        b. Splits the range into sub-ranges and sends its own fingerprints.
//   3. Source compares received sub-fingerprints against its own; mismatching
//      sub-ranges become new pending work (fingerprint or element send).
//   4. Repeat until all ranges are resolved.  The verifier computes the
//      symmetric difference from the element lists it receives.
//
// Parameters:
//   splitFactor    - number of sub-ranges created at each mismatch (default 16)
//   leafThreshold  - max range size (by element count) before switching to
//                    direct element transmission (default 16)

class RBSRSource : public SourceAgent {
public:
    // splitFactor is accepted for API symmetry but the source does not split;
    // splitting is driven by the verifier.  Only leafThreshold is used.
    explicit RBSRSource(int splitFactor = 16, int leafThreshold = 16);

    void    init(const DbConfig& cfg)               override;
    Message nextMessage()                            override;
    void    handleResponse(const Message& feedback)  override;
    bool    done() const                             override;

private:
    int leafThreshold_;

    std::vector<std::string> elements_;   // sorted lexicographically
    std::vector<uint64_t>    prefix_lo_;  // prefix XOR of fnv(elem, SEED1); size = N+1
    std::vector<uint64_t>    prefix_hi_;  // prefix XOR of fnv(elem, SEED2); size = N+1

    struct PendingRange {
        std::string lo, hi;   // "" = start-of-set / end-of-set sentinel
        bool sendElements;    // false = send fingerprint, true = send element list
    };
    std::vector<PendingRange> pending_;
    bool done_ = false;
};

class RBSRVerifier : public VerifierAgent {
public:
    explicit RBSRVerifier(int splitFactor = 16, int leafThreshold = 16);

    void                   init(const DbConfig& cfg)   override;
    std::optional<Message> process(const Message& msg) override;
    bool                   done() const                override;
    ReconciliationResult   result() const              override;

private:
    int splitFactor_;
    int leafThreshold_;

    std::vector<std::string> elements_;   // sorted lexicographically
    std::vector<uint64_t>    prefix_lo_;  // prefix XOR of fnv(elem, SEED1); size = N+1
    std::vector<uint64_t>    prefix_hi_;  // prefix XOR of fnv(elem, SEED2); size = N+1

    std::vector<std::string> differences_;   // symmetric difference found so far
    bool done_ = false;
};
