// methods/bloom/bloom_agents.hpp
#pragma once
#include <optional>
#include <string>
#include <vector>
#include "../../core_code/agent.hpp"

// Two-round Bloom filter reconciliation:
//   Round 1 — source sends BF of its keys; verifier finds keys absent from the
//             filter (verifier-only diffs) and replies with its own BF.
//   Round 2 — source checks its keys against the verifier BF, sends the missing
//             ones (source-only diffs); verifier appends them and is done.
//
// False positives in a BF suppress true differences → expect non-zero FN.
// bitsPerEntry ≈ 10 gives ~1 % FP rate with numHashes = 7 (optimal for that m/n).

class BloomSource : public SourceAgent {
public:
    explicit BloomSource(size_t bitsPerEntry = 10, int numHashes = 7);

    void    init(const DbConfig& cfg)               override;
    Message nextMessage()                           override;
    void    handleResponse(const Message& feedback) override;
    bool    done()          const                   override;
    double  pgLoadNs()      const                   override { return pgLoadNs_; }

private:
    size_t bitsPerEntry_;
    int    numHashes_;
    std::vector<std::string> keys_;
    Message round2Msg_;
    bool    sentRound1_ = false;
    bool    done_       = false;
    double  pgLoadNs_   = 0.0;
};

class BloomVerifier : public VerifierAgent {
public:
    explicit BloomVerifier(size_t bitsPerEntry = 10, int numHashes = 7);

    void                   init(const DbConfig& cfg)   override;
    std::optional<Message> process(const Message& msg) override;
    bool                   done()    const             override;
    ReconciliationResult   result()  const             override;
    double                 pgLoadNs() const            override { return pgLoadNs_; }

private:
    size_t bitsPerEntry_;
    int    numHashes_;
    std::vector<std::string> localKeys_;
    std::vector<std::string> differences_;
    int    round_     = 0;
    bool   done_      = false;
    double pgLoadNs_  = 0.0;
};
