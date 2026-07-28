// harness.cpp
#include "harness.hpp"
#include "measure.hpp"
#include <algorithm>

BenchmarkResult Harness::run(SourceAgent& src, VerifierAgent& ver,
                              const DatasetConfig& cfg)
{
    BenchmarkResult result;

    // ── Phase 1: Init ─────────────────────────────────────────────────────
    // Each agent opens its own row stream internally (see makeRowStream()).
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

    if (skipCorrectness) return result;

    // ── Phase 3: Correctness evaluation ──────────────────────────────────
    // We can't do set operations on in-memory datasets anymore — the harness
    // never held them. Instead we run two fresh ground-truth queries here,
    // OUTSIDE any MeasureScope (this cost is bookkeeping, not method cost).
    //
    // groundTruthSource and groundTruthVerifier should select exactly the
    // columns that rowKey() uses, so the keys are comparable.
    auto srcCounts = loadKeyCounts(cfg.groundTruthSource);
    auto verCounts = loadKeyCounts(cfg.groundTruthVerifier);

    // Ground truth: number of row-level differences per key (|srcCount - verCount|).
    // Using counts rather than a set correctly handles duplicate rows — a key that
    // appears 3× on source and 1× on verifier contributes 2 to the total, not 1.
    std::unordered_map<std::string, int> gtCounts;
    for (const auto& [k, srcCnt] : srcCounts) {
        int verCnt = verCounts.count(k) ? verCounts.at(k) : 0;
        int diff = std::abs(srcCnt - verCnt);
        if (diff > 0) gtCounts[k] = diff;
    }
    for (const auto& [k, verCnt] : verCounts) {
        if (!srcCounts.count(k)) gtCounts[k] = verCnt;
    }

    // Count how many times each key appears in the reported list.
    const auto& reported = ver.result().reportedKeys;
    std::unordered_map<std::string, int> repCounts;
    for (const auto& k : reported) repCounts[k]++;

    // Compute TP, FP, FN at the row level so multiplicity is respected.
    int tp = 0, fp = 0, fn = 0;
    for (const auto& [k, gtCnt] : gtCounts) {
        int repCnt = repCounts.count(k) ? repCounts.at(k) : 0;
        int matched = std::min(gtCnt, repCnt);
        tp += matched;
        fn += gtCnt - matched;
    }
    for (const auto& [k, repCnt] : repCounts) {
        int gtCnt = gtCounts.count(k) ? gtCounts.at(k) : 0;
        if (repCnt > gtCnt) fp += repCnt - gtCnt;
    }

    result.truePositives  = tp;
    result.falsePositives = fp;
    result.falseNegatives = fn;
    result.differingKeys  = reported;

    return result;
}

std::unordered_map<std::string, int> Harness::loadKeyCounts(const DbConfig& cfg) {
    std::unordered_map<std::string, int> counts;
    auto stream = makeRowStream(cfg);
    stream->forEach([&](const Row& row) {
        counts[rowKey(row)]++;
    });
    return counts;
}