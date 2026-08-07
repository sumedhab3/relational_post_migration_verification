// core_code/agent.hpp
//
// Public interface for reconciliation method agents.
// Every method must provide exactly two concrete classes:
//   - a SourceAgent subclass  (builds + sends a representation of its dataset)
//   - a VerifierAgent subclass (receives that representation, compares it
//     against its own dataset, and reports differences)
//
// See DEVELOPING.md for a step-by-step guide to implementing a new method.
#pragma once
#include <vector>
#include <cstddef>
#include <optional>
#include <string>
#include "result.hpp"
#include "datasource.hpp"
#include <type_traits>
#include <typeinfo>

/// A serialized message exchanged between source and verifier.
using Message = std::vector<std::byte>;

/// Connection + query for one agent's dataset. `kind` selects which backend
/// `connStr`/`query` are interpreted for — see makeRowStream() in datasource.hpp.
struct DbConfig {
    std::string connStr;  ///< e.g. "host=localhost dbname=mydb user=… password=…" (Postgres/MySQL) or a file path (Csv)
    std::string query;    ///< SQL query — must return the same columns on both sides; ignored for Csv
    bool bad = false;     ///< when true, the row stream corrupts values to simulate migration errors
    SourceKind kind = SourceKind::Postgres;

    /// Primary-key column name(s), if known. Empty (the default) means "no
    /// primary key configured" — methods that can bucket rows by primary key
    /// instead of full row content fall back to full-row hashing when this
    /// is empty. When set, the row stream is queried ordered by these
    /// columns (see makeRowStream()/ordered query construction in the
    /// methods that use this), so rows arrive in primary-key order and can
    /// be bucketed by position instead of by hash.
    std::vector<std::string> pkCols;
};

/// Convenience overload: builds the right IRowStream for a DbConfig's `kind`.
inline std::unique_ptr<IRowStream> makeRowStream(const DbConfig& cfg) {
    return makeRowStream(cfg.connStr, cfg.query, cfg.bad, cfg.kind);
}

/// Returned by VerifierAgent::result() after the protocol completes.
struct ReconciliationResult {
    /// rowKey() values of every row the verifier believes differs between
    /// the two datasets.  The harness uses this to compute TP/FP/FN.
    std::vector<std::string> reportedKeys;
};

// ── Source agent ──────────────────────────────────────────────────────────

/// The source-side participant in the reconciliation protocol.
///
/// Lifecycle (called by the harness in this order):
///   1. init()         — load dataset, build internal structure
///   2. nextMessage()  — encode + return the next outbound message
///   3. handleResponse() — (optional) process verifier feedback
///   4. done()         — return true once no more messages are needed
///
/// Each method call is wrapped in a MeasureScope by the harness, so CPU
/// time and memory are attributed correctly.
class SourceAgent {
public:
    virtual ~SourceAgent() = default;

    /// Load the dataset and build whatever internal structure the method needs.
    /// Open a row stream here (makeRowStream(cfg)) — its construction cost will be included in the
    /// measured init time.
    virtual void init(const DbConfig& cfg) = 0;

    /// Return the next outbound message (serialised representation fragment).
    /// Called repeatedly until done() returns true.
    virtual Message nextMessage() = 0;

    /// Process a feedback message from the verifier (e.g. IBLT sketch delta).
    /// Default implementation is a no-op — override only for multi-round methods.
    virtual void handleResponse(const Message& /*feedback*/) {}

    /// Return true when the source has no more messages to send.
    virtual bool done() const = 0;
};

// ── Verifier agent ────────────────────────────────────────────────────────

/// The verifier-side participant in the reconciliation protocol.
///
/// Lifecycle (called by the harness in this order):
///   1. init()     — load dataset, build internal structure
///   2. process()  — receive source message, compare, optionally reply
///   3. done()     — return true when reconciliation is complete
///   4. result()   — return the set of detected differing row keys
class VerifierAgent {
public:
    virtual ~VerifierAgent() = default;

    /// Load the dataset and build whatever internal structure the method needs.
    virtual void init(const DbConfig& cfg) = 0;

    /// Receive a message from the source and reconcile it against local data.
    /// Return a feedback Message if the protocol requires a reply (multi-round),
    /// or std::nullopt for one-shot methods.
    virtual std::optional<Message> process(const Message& msg) = 0;

    /// Return true when the verifier considers reconciliation complete.
    virtual bool done() const = 0;

    /// Return the reconciliation outcome: which row keys were found to differ.
    /// Called exactly once by the harness after done() returns true.
    virtual ReconciliationResult result() const = 0;
};
