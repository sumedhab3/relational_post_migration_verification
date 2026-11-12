// methods/iblt/iblt_agents.hpp
#pragma once
#include <optional>
#include <string>
#include <vector>
#include "../../core_code/agent.hpp"
#include "iblt.hpp"

// IBLTSource builds an IBLT over its dataset and sends it in one message.
// IBLTVerifier builds its own IBLT, subtracts, then peels to find differences.
//
// numCells controls the table size.  For reliable decoding you need roughly
// numCells >= 1.5 * d where d is the expected symmetric-difference size.
// If d is large relative to numCells the peeling will fail — the verifier
// then emits a warning to stderr and appends "__IBLT_PEELING_FAILED__" as the
// last entry in its reported keys.
//
// cellSeeds sets the seeds of the cell-index hashes (default CELL_SEEDS).
// Source and verifier must be constructed with the same seeds.

class IBLTSource : public SourceAgent {
public:
    explicit IBLTSource(size_t numCells = 200, int numHashes = 3,
                        const CellSeeds& cellSeeds = CELL_SEEDS);

    void    init(const DbConfig& cfg) override;
    Message nextMessage()             override;
    bool    done() const              override;

private:
    size_t  numCells_;
    int     numHashes_;
    CellSeeds cellSeeds_;
    Message msg_;         // pre-serialised IBLT, built during init()
    bool    done_ = false;
};

class IBLTVerifier : public VerifierAgent {
public:
    explicit IBLTVerifier(size_t numCells = 200, int numHashes = 3,
                          const CellSeeds& cellSeeds = CELL_SEEDS);

    void                   init(const DbConfig& cfg)   override;
    std::optional<Message> process(const Message& msg) override;
    bool                   done() const                override;
    ReconciliationResult   result() const              override;

private:
    size_t  numCells_;
    int     numHashes_;
    CellSeeds cellSeeds_;
    Message localIBLT_;    // serialised verifier IBLT, built during init()
    std::vector<std::string> differences_;
    bool    done_ = false;
};
