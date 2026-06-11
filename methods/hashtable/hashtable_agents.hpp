// methods/hashtable/hashtable_agents.hpp
#pragma once
#include <unordered_map>
#include <vector>
#include <string>
#include <optional>
#include <cstdint>
#include "../../core_code/agent.hpp"

class HashTableSource : public SourceAgent {
public:
    void    init(const DbConfig& cfg)               override;
    Message nextMessage()                           override;
    void    handleResponse(const Message& feedback) override;
    bool    done()          const                   override;

private:
    std::unordered_map<uint64_t, int>         hashTable_;   // hash(rowKey) → count
    std::unordered_map<uint64_t, std::string> hashToRow_;   // hash(rowKey) → rowKey string
    Message round2Msg_;
    bool    sentRound1_ = false;
    bool    done_       = false;
};

class HashTableVerifier : public VerifierAgent {
public:
    void                     init(const DbConfig& cfg)   override;
    std::optional<Message>   process(const Message& msg) override;
    bool                     done()    const             override;
    ReconciliationResult     result()  const             override;

private:
    std::unordered_map<uint64_t, int>         localHashTable_;   // hash(rowKey) → count
    std::unordered_map<uint64_t, std::string> hashToRow_;       // hash(rowKey) → rowKey string
    std::unordered_map<uint64_t, int>         sourceOnlyCounts_; // source count for hashes absent from target
    std::vector<std::string>                  differences_;
    int  round_ = 0;
    bool done_  = false;
};
