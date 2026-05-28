// harness.cpp
#include "harness.hpp"
#include "measure.hpp"
#include <unordered_set>
#include <algorithm>

BenchmarkResult Harness::run(SourceAgent& src, VerifierAgent& ver,
                              const DatasetConfig& cfg)
{
    BenchmarkResult result;

    // ── Phase 1: Init ─────────────────────────────────────────────────────
    // Each agent opens its own RowStream internally.
    // The harness just wraps the call in a MeasureScope and records cost.
    // It has no visibility into what the agent does with the rows.
    {
        MeasureScope m;
        src.init(cfg.source);
        auto r = m.stop();
        result.source.record(r);
    }

    {
        MeasureScope m;
        ver.init(cfg.verifier);
        auto r = m.stop();
        result.verifier.record(r);
    }

    // ── Phase 2: Protocol rounds ──────────────────────────────────────────
    // Identical to before — nothing here touches rows or DbConfig.
    // The verifier drives completion — it decides when reconciliation is done.
    // src.done() is still respected implicitly: once the source is done it
    // stops producing messages, so the protocol naturally winds down.
    int roundIdx = 0;
    while (!ver.done()) {
        RoundRecord rr;
        rr.roundIndex = roundIdx++;

        Message srcMsg;
        {
            MeasureScope m;
            srcMsg = src.nextMessage();
            auto r = m.stop();
            result.source.record(r);
        }
        rr.srcToVerBytes = srcMsg.size();

        std::optional<Message> feedback;
        {
            MeasureScope m;
            feedback = ver.process(srcMsg);
            auto r = m.stop();
            result.verifier.record(r);
        }

        if (feedback) {
            rr.verToSrcBytes = feedback->size();
            {
                MeasureScope m;
                src.handleResponse(*feedback);
                auto r = m.stop();
                result.source.record(r);
            }
        }

        result.rounds.push_back(rr);
    }

    // if (1 == 1) return result;

    // ── Phase 3: Correctness evaluation ──────────────────────────────────
    // We can't do set operations on in-memory datasets anymore — the harness
    // never held them. Instead we run two fresh ground-truth queries here,
    // OUTSIDE any MeasureScope (this cost is bookkeeping, not method cost).
    //
    // groundTruthSource and groundTruthVerifier should select exactly the
    // columns that rowKey() uses, so the keys are comparable.
    auto srcCounts = loadKeyCounts(cfg.groundTruthSource);
    auto verCounts = loadKeyCounts(cfg.groundTruthVerifier);

    // A key is differing if its occurrence count differs between the two sides.
    std::unordered_set<std::string> groundTruth;
    for (const auto& [k, cnt] : srcCounts)
        if (verCounts[k] != cnt) groundTruth.insert(k);
    for (const auto& [k, cnt] : verCounts)
        if (srcCounts[k] != cnt) groundTruth.insert(k);

    // Compare against what the verifier actually reported
    const auto& reported = ver.result().reportedKeys;
    std::unordered_set<std::string> repSet(reported.begin(), reported.end());

    int tp = 0;
    for (const auto& k : repSet)
        if (groundTruth.count(k)) tp++;

    result.truePositives  = tp;
    result.falsePositives = static_cast<int>(repSet.size()) - tp;
    result.falseNegatives = static_cast<int>(groundTruth.size()) - tp;
    result.differingKeys  = reported;

    return result;
}

std::unordered_map<std::string, int> Harness::loadKeyCounts(const DbConfig& cfg) {
    std::unordered_map<std::string, int> counts;
    RowStream stream(cfg.connStr, cfg.query);
    stream.forEach([&](const Row& row) {
        counts[rowKey(row)]++;
    });
    return counts;
}