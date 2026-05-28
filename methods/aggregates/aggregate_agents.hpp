// methods/aggregates/aggregate_agents.hpp
#pragma once
#include <vector>
#include <string>
#include <optional>
#include "../../core_code/agent.hpp"

// One-shot protocol: source computes and sends table aggregates (row count,
// per-column count/nulls/min/max/sum); verifier computes its own and compares.
// Returns empty reportedKeys when tables are equal, or a sentinel key when any
// aggregate differs.  No row-level identification — detection only.

class AggregateSource : public SourceAgent {
public:
    void    init(const DbConfig& cfg) override;
    Message nextMessage()             override;
    bool    done() const              override;

private:
    Message msg_;
    bool    done_ = false;
};

class AggregateVerifier : public VerifierAgent {
public:
    void                   init(const DbConfig& cfg)   override;
    std::optional<Message> process(const Message& msg) override;
    bool                   done() const                override;
    ReconciliationResult   result() const              override;

private:
    Message                  localMsg_;
    std::vector<std::string> mismatches_;
    bool                     done_ = false;
};
