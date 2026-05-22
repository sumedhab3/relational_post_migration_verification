// PUT DOCS HERE

#pragma once
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "../../core_code/agent.hpp"
#include "minisketch.h"

class PinsketchSource : public SourceAgent {
public:
    explicit PinsketchSource(uint32_t bits = 12, size_t capacity = 4);

    void    init(const DbConfig& cfg)              override;
    Message nextMessage()                          override;
    bool    done()          const                  override;


private:
    uint32_t bits_; 
    size_t capacity_;
    std::unordered_map<uint64_t,std::string> hashToKey_;
    Message msg_; // serialized sketch 
    bool done_ = false;    
};

class PinsketchVerifier : public VerifierAgent {
public:
    explicit PinsketchVerifier(uint32_t bits = 12, size_t capacity = 4);

    void                     init(const DbConfig& cfg)       override;
    std::optional<Message>   process(const Message& msg)     override;
    bool                     done()    const                 override;
    ReconciliationResult     result()  const                 override;

private:
    uint32_t bits_; 
    size_t capacity_;
    Minisketch localSketch_;  // verifier sketch, built during init()
    std::unordered_map<uint64_t,std::string> hashToKey_;
    std::vector<std::string> differences_;
    bool done_ = false;
};