// methods/hashtable/hashtable_agents.hpp
#pragma once
#include <unordered_set>
#include <unordered_map>
#include <vector>
#include <string>
#include <optional>
#include "../../core_code/agent.hpp"

// Forward-declares the two classes so main.cpp can instantiate them.
// The actual implementations stay in hashtable_source.cpp.

class HashTableSource : public SourceAgent {
public:
    void    init(const DbConfig& cfg)              override;
    Message nextMessage()                          override;
    bool    done()          const                  override;


private:
    std::unordered_map<std::string, int> table_;
    Message msg_;
    bool done_ = false;
};

class HashTableVerifier : public VerifierAgent {
public:
    void                     init(const DbConfig& cfg)       override;
    std::optional<Message>   process(const Message& msg)     override;
    bool                     done()    const                 override;
    ReconciliationResult     result()  const                 override;

private:
    std::unordered_map<std::string, int> localTable_;
    std::vector<std::string> differences_;
    bool done_ = false;
};