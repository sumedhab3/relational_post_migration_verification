// methods/pinsketch/pinsketch_agents.hpp
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
#include "../../core_code/agent.hpp"
#include "minisketch.h"

// PinSketch set-reconciliation using the minisketch library.
//
// Protocol (two rounds):
//   Round 1 — Source sends a serialized BCH sketch of its row-key hashes.
//             Verifier merges, decodes the symmetric difference, and resolves
//             verifier-only hashes locally.  Source-only hashes (not in the
//             verifier's map) are returned as a feedback message.
//   Round 2 — Source looks up the requested hashes and sends back the actual
//             row-key strings.  Verifier appends them and finishes.
//
//   If all differences are verifier-side, round 2 is skipped (no feedback).
//
// Parameters:
//   bits     — GF(2^bits) field size; 32–64 recommended for large datasets
//   capacity — maximum number of differences decodable (set to expected d)

class PinsketchSource : public SourceAgent {
public:
    explicit PinsketchSource(uint32_t bits = 32, size_t capacity = 4);

    void    init(const DbConfig& cfg)              override;
    Message nextMessage()                          override;
    void    handleResponse(const Message& msg)     override;
    bool    done() const                           override;

private:
    uint32_t bits_;
    size_t   capacity_;

    std::unordered_map<uint64_t, std::string> hashToKey_;
    Message                                   sketchMsg_;
    std::vector<uint64_t>                     unknownHashes_;

    bool sentSketch_ = false;
    bool done_       = false;
};

class PinsketchVerifier : public VerifierAgent {
public:
    explicit PinsketchVerifier(uint32_t bits = 32, size_t capacity = 4);

    void                   init(const DbConfig& cfg)   override;
    std::optional<Message> process(const Message& msg) override;
    bool                   done() const                override;
    ReconciliationResult   result() const              override;

private:
    uint32_t  bits_;
    size_t    capacity_;

    Minisketch                                localSketch_;
    std::unordered_map<uint64_t, std::string> hashToKey_;
    std::vector<std::string>                  differences_;

    bool receivedSketch_ = false;
    bool done_           = false;
};
