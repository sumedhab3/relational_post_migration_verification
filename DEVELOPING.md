# Developer Guide — Reconciliation Benchmark Harness

This document explains the architecture of the harness and how to add new reconciliation methods and datasets.

---

## Architecture Overview

```
evaluations/
├── core_code/
│   ├── agent.hpp        # SourceAgent / VerifierAgent interface (start here)
│   ├── harness.hpp/.cpp # Orchestrates a run; measures time + memory; computes TP/FP/FN
│   ├── datasource.hpp   # RowStream — streaming PostgreSQL row iterator
│   ├── measure.hpp/.cpp # MeasureScope — CPU time + heap + RSS tracking
│   ├── result.hpp       # BenchmarkResult, AgentCost, RoundRecord structs
│   ├── logger.hpp/.cpp  # Logger — writes per-dataset log files to logs/
│   └── main.cpp         # Entry point; defines datasets; runs the loop
└── methods/
    └── hashtable/       # Example method — full hash-set exchange
        ├── hashtable_agents.hpp
        └── hashtable_source.cpp
```

### Component roles

**`agent.hpp`** — The contract every method must implement. Two abstract classes: `SourceAgent` and `VerifierAgent`. This is the only file a method developer needs to read to understand what to implement.

**`Harness`** — Calls `init()`, then drives the round loop (`nextMessage` / `process` / `handleResponse`), wrapping each call in a `MeasureScope`. After the protocol finishes it queries ground-truth sets from PostgreSQL and computes TP/FP/FN by comparing them against `VerifierAgent::result()`.

**`RowStream`** — Thin wrapper around libpq single-row mode. Use it inside `init()` to stream rows one at a time without loading the full result into memory.

**`MeasureScope`** — RAII timer. The harness creates one around every agent call; you don't call it directly.

**`Logger`** — One instance per dataset run. Writes `logs/<datasetName>_YYYYMMDD_HHMMSS.log` containing costs, communication breakdown, correctness metrics, and the list of differing row keys.

---

## Implementing a New Method

### 1. Create the method directory

```
methods/<your_method>/
    <your_method>_agents.hpp   # class declarations (include path: ../../core_code/agent.hpp)
    <your_method>_source.cpp   # implementations of both agents
```

### 2. Subclass SourceAgent and VerifierAgent

```cpp
// methods/mymethod/mymethod_agents.hpp
#pragma once
#include "../../core_code/agent.hpp"

class MySource : public SourceAgent {
public:
    void    init(const DbConfig& cfg) override;
    Message nextMessage()             override;
    bool    done()          const     override;
    // override handleResponse() only if your protocol has feedback rounds
private:
    // your data structure here
};

class MyVerifier : public VerifierAgent {
public:
    void                   init(const DbConfig& cfg)   override;
    std::optional<Message> process(const Message& msg) override;
    bool                   done()  const               override;
    ReconciliationResult   result() const              override;
private:
    // your data structure here
    std::vector<std::string> differences_;
};
```

### 3. Implement the required methods

| Method | Who calls it | What to do |
|--------|-------------|------------|
| `init(cfg)` | Harness (measured) | Open a `RowStream`, iterate rows, build your data structure |
| `nextMessage()` | Harness (measured) | Serialize your structure into a `Message`; set `done_ = true` for one-shot |
| `handleResponse(msg)` | Harness (measured) | Decode verifier feedback; update internal state (multi-round only) |
| `done()` | Harness loop condition | Return `true` when source has nothing more to send |
| `process(msg)` | Harness (measured) | Deserialize source message; diff against local data; populate `differences_` |
| `result()` | Harness after loop | Return `ReconciliationResult{differences_}` |

**Important**: `result()` must list every row key the verifier **believes** differs. The harness independently re-queries the database to compute ground truth and scores your reported keys as TP/FP/FN.  Row keys are produced by `rowKey(row)` from `datasource.hpp` — use the same function so keys are comparable to ground truth.

### 4. Register in CMakeLists.txt

```cmake
add_executable(bench
    core_code/main.cpp
    core_code/harness.cpp
    core_code/measure.cpp
    core_code/logger.cpp
    methods/hashtable/hashtable_source.cpp
    methods/mymethod/mymethod_source.cpp   # ← add this
)
```

### 5. Instantiate in main.cpp

```cpp
#include "../methods/mymethod/mymethod_agents.hpp"

// Inside the dataset loop:
MySource   src;
MyVerifier ver;
BenchmarkResult r = harness.run(src, ver, ds);
```

Or add a second loop / switch if you want to compare multiple methods on the same dataset.

---

## Adding a New Dataset

Open [`core_code/main.cpp`](core_code/main.cpp) and add an entry to the `datasets` vector:

```cpp
{
    .name             = "my_dataset",
    .source           = { conn, "SELECT col1, col2 FROM source_table ORDER BY col1" },
    .verifier         = { conn, "SELECT col1, col2 FROM verifier_table ORDER BY col1" },
    .groundTruthSource   = { conn, "SELECT col1, col2 FROM source_table ORDER BY col1" },
    .groundTruthVerifier = { conn, "SELECT col1, col2 FROM verifier_table ORDER BY col1" },
},
```

**Rules:**
- Both queries must return the same columns, but column order in the SELECT clause does not matter — `rowKey()` sorts by column name before concatenating, so `SELECT a, b` and `SELECT b, a` produce identical keys for the same row.
- Use `ORDER BY` only for methods whose algorithm requires sorted input (e.g. sorted-merge). Hash-based and sketch-based methods should omit it — the sort cost shows up as init time and inflates the benchmark unfairly.
- `groundTruth*` queries can differ from `source`/`verifier` only if your agents transform rows (e.g. hashing) before storing — in that case, ground truth queries should select the pre-transformation columns.

---

## Build and Run

### Prerequisites

- CMake ≥ 3.16, a C++20 compiler (clang++ or g++)
- PostgreSQL client library: `brew install libpq` (macOS) or `sudo apt install libpq-dev` (Linux)
- A running PostgreSQL instance accessible via the connection string in `main.cpp`

### Build

```bash
cmake -S . -B build
cmake --build build
```

### Run

```bash
export PGHOST=localhost PGDATABASE=tpchnew PGUSER=myuser PGPASSWORD=secret
./build/bench
```

Results are written to `logs/` (one file per dataset run, created automatically).
`PGPASSWORD` is read automatically by libpq — it should never appear in source code.

---

## Output Glossary

| Metric | Meaning |
|--------|---------|
| **CPU time** | Thread-local CPU nanoseconds — unaffected by OS scheduling |
| **Peak C++ heap** | Highest live bytes from `operator new` during this agent's calls |
| **RSS growth** | Additional physical memory (kB pages) the process acquired — includes libpq and other C library allocations that bypass `operator new` |
| **Rounds** | Number of message exchanges (src→ver + optional ver→src feedback) |
| **Total bytes** | Sum of all bytes transferred in both directions across all rounds |
| **True positives (TP)** | Differing rows correctly identified by the verifier |
| **False positives (FP)** | Rows the verifier flagged as different that are actually identical |
| **False negatives (FN)** | Differing rows the verifier missed |
| **Precision** | TP / (TP + FP) — fraction of reported differences that are real |
| **Recall** | TP / (TP + FN) — fraction of real differences that were found |

---

## Known Measurement Caveats

These are intentional design trade-offs, not bugs. Be aware of them when interpreting results or citing numbers.

### Peak C++ heap is per-scope, not simultaneous

`AgentCost::peakCppBytes` is the highest peak recorded within a single harness-measured call (`init`, `nextMessage`, `process`, etc.). It is **not** the true peak of all live memory at any one moment across calls.

Example: if `init()` builds a 200 MB hash table and `nextMessage()` serialises it into a 150 MB message, both are live simultaneously during serialisation, but the reported peak is `max(200 MB, 150 MB) = 200 MB`, not 350 MB.

RSS growth partially compensates — it is a whole-process snapshot and will reflect the combined footprint — but it is noisier. If true simultaneous peak matters for your analysis, use an external profiler (Instruments, Valgrind massif).

### CPU time excludes I/O wait

The harness uses `CLOCK_THREAD_CPUTIME_ID`, which counts only CPU cycles consumed on the calling thread. Time spent blocked waiting for PostgreSQL to return rows over a socket is not counted.

For large datasets, `init()` CPU time can be substantially smaller than wall-clock time (e.g. 200 ms CPU vs. 4 s wall for a 10M-row stream). This is intentional — it isolates your method's computation cost from network/IPC latency — but do not interpret CPU time as a proxy for how long the run took. Wall time = CPU time + I/O wait.

### Ground-truth timing race

The harness computes TP/FP/FN by re-querying the database with `loadKeys()` after the protocol finishes. If rows are inserted or deleted between an agent's `init()` call and that ground-truth query, the correctness metrics will be wrong.

**Assumption**: the dataset is static for the full duration of a benchmark run. Do not run benchmarks against a live, actively-modified database.

### `differences_` must be deduplicated by method implementations

The harness counts every key in `ver.result().reportedKeys` as a reported difference. If a method implementation populates `differences_` using a `std::vector` and the same key is added more than once, it will appear multiple times in `reportedKeys`, inflating false-positive counts.

The hashtable method avoids this by using `std::unordered_set` internally before converting to a vector. Any method that accumulates differences across multiple rounds using a plain vector must deduplicate before returning from `result()`.
