// methods/cpi/cpi_agents.hpp
//
// Characteristic Polynomial Interpolation (CPI) set-reconciliation method.
// Based on: Minsky, Trachtenberg, Zippel — "Set Reconciliation With Nearly
// Optimal Communication Complexity", IEEE Transactions on Information Theory,
// 2003 (STOC 2001).
//
// Protocol outline (two rounds):
//   Round 1  src → ver : 2·maxDiff+1 evaluations of χ_src at fixed points
//            ver → src : coefficients of the reduced numerator polynomial N(x)
//   Round 2  src → ver : row keys of elements in src \ ver
//                        (found by evaluating N at each src element)
//
// The verifier finds ver \ src locally (roots of the reduced denominator D(x)
// by testing every element it holds) and receives src \ ver in round 2.
#pragma once
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "../../core_code/agent.hpp"

class CPISource : public SourceAgent {
public:
    // maxDiff: upper bound on |src △ ver|.  Must be ≥ true symmetric-diff size.
    explicit CPISource(int maxDiff = 50);

    void    init(const DbConfig& cfg) override;
    Message nextMessage()             override;
    void    handleResponse(const Message& feedback) override;
    bool    done() const              override;

private:
    int      maxDiff_;
    int      round_ = 0;

    std::vector<uint64_t>                  elements_;    // hashed row keys
    std::unordered_map<uint64_t,std::string> hashToKey_; // hash → original key
    Message  round2Msg_;                                 // pre-built in handleResponse
};

class CPIVerifier : public VerifierAgent {
public:
    explicit CPIVerifier();

    void                   init(const DbConfig& cfg)   override;
    std::optional<Message> process(const Message& msg) override;
    bool                   done() const                override;
    ReconciliationResult   result() const              override;

private:
    int      round_ = 0;
    bool     done_  = false;

    std::vector<uint64_t>                   elements_;   // hashed row keys
    std::unordered_map<uint64_t,std::string> hashToKey_;
    std::unordered_set<std::string>          localKeySet_; // for round-2 dedup check

    std::vector<std::string> differences_;

    std::optional<Message> processRound1(const Message& msg);
    std::optional<Message> processRound2(const Message& msg);
};
