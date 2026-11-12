// methods/iblt/iblt_source.cpp
//
// Invertible Bloom Lookup Table (IBLT) set-reconciliation method.
// Based on: Eppstein, Goodrich, Uyeda & Varghese, "What's the Difference?
// Efficient Set Reconciliation without Prior Context", SIGCOMM 2011.
//
// Protocol (one-shot):
//   1. Source builds an IBLT over its row keys and sends it.
//   2. Verifier builds its own IBLT, subtracts (source − verifier), then
//      peels until either the whole difference is decoded or no more pure
//      cells remain (failure).  On failure the sentinel string
//      "__IBLT_PEELING_FAILED__" is appended to the reported keys.

#include "agent.hpp"
#include "datasource.hpp"
#include "iblt.hpp"
#include "iblt_agents.hpp"

#include <iostream>

// ── Source ────────────────────────────────────────────────────────────────

IBLTSource::IBLTSource(size_t numCells, int numHashes, const CellSeeds& cellSeeds)
    : numCells_(numCells), numHashes_(numHashes), cellSeeds_(cellSeeds) {}

void IBLTSource::init(const DbConfig& cfg) {
    IBLT iblt(numCells_, numHashes_, cellSeeds_);
    auto stream = makeRowStream(cfg);
    stream->forEach([&](const Row& row) { iblt.insert(rowKey(row)); });
    msg_ = iblt.serialize();
}

Message IBLTSource::nextMessage() {
    done_ = true;
    return msg_;
}

bool IBLTSource::done() const { return done_; }

// ── Verifier ──────────────────────────────────────────────────────────────

IBLTVerifier::IBLTVerifier(size_t numCells, int numHashes, const CellSeeds& cellSeeds)
    : numCells_(numCells), numHashes_(numHashes), cellSeeds_(cellSeeds) {}

void IBLTVerifier::init(const DbConfig& cfg) {
    IBLT iblt(numCells_, numHashes_, cellSeeds_);
    auto stream = makeRowStream(cfg);
    stream->forEach([&](const Row& row) { iblt.insert(rowKey(row)); });
    localIBLT_ = iblt.serialize();
}

std::optional<Message> IBLTVerifier::process(const Message& msg) {
    IBLT srcIBLT = IBLT::deserialize(msg, cellSeeds_);
    IBLT verIBLT = IBLT::deserialize(localIBLT_, cellSeeds_);

    // src − ver: cells with count=+1 hold keys only in source;
    //            cells with count=−1 hold keys only in verifier.
    srcIBLT.subtract(verIBLT);
    auto lr = srcIBLT.list();

    for (auto& k : lr.onlyInFirst)  differences_.push_back(std::move(k));
    for (auto& k : lr.onlyInSecond) differences_.push_back(std::move(k));

    if (!lr.complete) {
        std::cerr << "[IBLT] Peeling failed: decoded " << differences_.size()
                  << " differing keys; some cells remain non-decodable.\n"
                  << "       Increase numCells (current=" << numCells_
                  << ") to handle a larger difference set.\n";
        differences_.emplace_back("__IBLT_PEELING_FAILED__");
    }

    done_ = true;
    return std::nullopt;
}

bool IBLTVerifier::done() const { return done_; }

ReconciliationResult IBLTVerifier::result() const { return {differences_}; }
