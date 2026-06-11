// methods/PSR/psr_agents.hpp
//
// Practical Set Reconciliation (PSR) method.
// Reference: Minsky & Trachtenberg, "Practical Set Reconciliation",
//            40th Allerton Conference on Communication, Control, and Computing, 2002.
//
// PSR extends CPI (Characteristic Polynomial Interpolation) by partitioning the
// element space into groups such that each partition has at most `mbar` differences.
// CPI is then applied independently to each partition, reducing the per-partition
// polynomial degree from O(d) to O(mbar) and total computation from O(d^2) to O(d√d).
//
// Protocol (three rounds):
//   Round 1  src→ver : per-partition set sizes and 2·mbar+1 characteristic polynomial
//                      evaluations at fixed sample points {1, …, 2·mbar+1}
//   Round 2  ver→src : per-partition numerator polynomial N_p whose roots are the
//                      elements in src\ver within that partition; verifier finds
//                      ver\src locally as roots of the denominator polynomial D_p
//   Round 3  src→ver : row keys for the src\ver hashes found in round 2
#pragma once
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "../../core_code/agent.hpp"

class PSRSource : public SourceAgent {
public:
    // maxDiff: upper bound on |src △ ver|
    // mbar:    max differences per partition (degree bound for per-partition CPI)
    explicit PSRSource(int maxDiff = 100, int mbar = 20);

    void    init(const DbConfig& cfg) override;
    Message nextMessage()             override;
    void    handleResponse(const Message& feedback) override;
    bool    done() const              override;

private:
    int maxDiff_, mbar_;
    int numPartitions_ = 0;
    int round_ = 0;

    std::vector<uint64_t>                    elements_;
    std::unordered_map<uint64_t,std::string> hashToKey_;
    Message  round2Msg_;
};

class PSRVerifier : public VerifierAgent {
public:
    explicit PSRVerifier();

    void                   init(const DbConfig& cfg)   override;
    std::optional<Message> process(const Message& msg) override;
    bool                   done() const                override;
    ReconciliationResult   result() const              override;

private:
    int      round_ = 0;
    bool     done_  = false;

    std::vector<uint64_t>                    elements_;
    std::unordered_map<uint64_t,std::string> hashToKey_;
    std::unordered_set<std::string>          localKeySet_;

    std::vector<std::string> differences_;

    std::optional<Message> processRound1(const Message& msg);
    std::optional<Message> processRound2(const Message& msg);
};
