// methods/RIBLT/old_riblt_agents.hpp
#pragma once
#include <optional>
#include <string>
#include <vector>
#include "../../core_code/agent.hpp"
#include <riblt/old_RIBLT.h>

// Multi-round rateless IBLT reconciliation.
//
// Each round the source sends the next chunkSize coded symbols (a delta).
// The verifier accumulates them, applies local-key cancellation incrementally,
// and attempts to peel the difference IBLT from a read-only copy.
// If peeling succeeds the verifier signals done; otherwise it returns a 1-byte
// "need more" feedback and the source expands for the next round.
// Reconciliation fails (and "__RIBLT_PEELING_FAILED__" is appended) only when
// the total symbols sent reaches maxSymbols without a successful decode.

struct RIBLTLocalEntry {
    old_RIBLT::CodedSymbol      negSym;
    old_RIBLT::IndexGenerator   gen;
};

class OldRIBLTSource : public SourceAgent {
public:
    explicit OldRIBLTSource(size_t chunkSize = 100, size_t maxSymbols = 10000);

    void    init(const DbConfig& cfg) override;
    Message nextMessage()             override;
    void    handleResponse(const Message& feedback) override;
    bool    done() const              override;

private:
    size_t  chunkSize_;
    size_t  maxSymbols_;
    old_RIBLT::old_RIBLT   riblt_;
    size_t  totalExpanded_ = 0;
    size_t  symbolsSent_   = 0;
    bool    done_          = false;
};

class OldRIBLTVerifier : public VerifierAgent {
public:
    explicit OldRIBLTVerifier(size_t chunkSize = 100, size_t maxSymbols = 10000);

    void                   init(const DbConfig& cfg)   override;
    std::optional<Message> process(const Message& msg) override;
    bool                   done() const                override;
    ReconciliationResult   result() const              override;

private:
    size_t                             chunkSize_;
    size_t                             maxSymbols_;
    std::vector<RIBLTLocalEntry>       localEntries_;
    std::vector<old_RIBLT::CodedSymbol>   diffSymbols_;
    std::vector<std::string>           differences_;
    bool                               done_ = false;
};