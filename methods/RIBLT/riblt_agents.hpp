// methods/RIBLT/riblt_agents.hpp
#pragma once
#include <optional>
#include <string>
#include <vector>
#include "../../core_code/agent.hpp"

// RIBLTSource builds a Rateless IBLT over its dataset and sends the coded
// symbols in one message.  RIBLTVerifier loads those symbols, subtracts its
// own keys, and peels the difference.
//
// numSymbols controls sketch size.  For reliable decoding you need roughly
// numSymbols >= 1.5 * d where d is the expected symmetric-difference size.
// If peeling fails, "__RIBLT_PEELING_FAILED__" is appended to reported keys.

class RIBLTSource : public SourceAgent {
public:
    explicit RIBLTSource(size_t numSymbols = 300);

    void    init(const DbConfig& cfg) override;
    Message nextMessage()             override;
    bool    done() const              override;

private:
    size_t  numSymbols_;
    Message msg_;
    bool    done_ = false;
};

class RIBLTVerifier : public VerifierAgent {
public:
    explicit RIBLTVerifier(size_t numSymbols = 300);

    void                   init(const DbConfig& cfg)   override;
    std::optional<Message> process(const Message& msg) override;
    bool                   done() const                override;
    ReconciliationResult   result() const              override;

private:
    size_t                   numSymbols_;
    std::vector<std::string> localKeys_;
    std::vector<std::string> differences_;
    bool                     done_ = false;
};
