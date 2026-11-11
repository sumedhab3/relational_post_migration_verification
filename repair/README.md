# Detect-and-repair experiment (`repair_bench`)

A separate binary that runs a method through the unchanged `Harness`, then
applies what it reported to a scratch copy of the target table and measures
what is left.

## Modes

| `-m` | Detection | Repair applied at T | Repair messages |
|---|---|---|---|
| `rlh`, `riblt`, `mbt`, `bloom` | that method (T2b) | for each reported row: if present at T, delete one copy per report; otherwise insert it | none (S-only rows already reached T during detection) |
| `t1` | AGG | if AGG signals a mismatch: `TRUNCATE`, then load every source row | 1 round, S→T: all source rows |
| `t2a` | MBT | delete every T row in each flagged bucket, insert the bucket's source rows | none (MBT's last round already ships those rows) |

Method parameters are the ones in `core_code/main.cpp`.

**MBT is bench's `mbt_rlh`** (`methods/mbt_rlh/`). It reconciles each
flagged bucket with a sorted merge, so only differing rows are reported.
Bench's `mbt` (`methods/mbt/`) is a different variant: it reports every row of
a flagged bucket, including rows both sides agree on, and `applyDiff` would
delete those from T. Compare `repair_mbt` / `repair_t2a` logs with bench's
`logs/mbt_rlh/`, not `logs/mbt/`.

## Per run

1. **Setup (untimed).** Drop and recreate the work table (default
   `pmdiv_repair_work`, override with `-w`) as `CREATE TABLE AS` of the injected
   table, then build a non-unique index on `repair_key_columns`.
2. **Detection.** `Harness::run` with `skipCorrectness = true`. The log's
   cost, communication and correctness blocks, including per-agent CPU time,
   come from `Logger::logResult`, as in `bench`.
3. **Repair.** Applied in one transaction. CPU time is measured per side with
   `MeasureScope`, the way the harness measures each agent call. The source
   side is T1's read-and-serialize of S; the target side is connecting,
   applying and committing. Like detection, this counts client work only: the
   DELETE/INSERT execution inside Postgres is not included. Wall-clock time is
   also recorded: on the target side from opening the connection to `COMMIT`
   returning (so it does include the database's work), and for T1 on the
   source side for reading S and building the resend message. For T1, rows
   deleted is the work table's row count, taken inside the transaction just
   before `TRUNCATE`.
4. **Residual (untimed).** |S Δ T| from the harness's rowKey multiset
   comparison, cross-checked with `EXCEPT ALL` when `source_connection` and
   `target_connection` are the same database (otherwise `NA`).

The T2a run rebuilds both sides' MBT trees outside the measured scope, because
the agents keep them private. It uses `mbt_rlh`'s own `MerkleBucketTree` and
bucketing (hash of the rowKey, or primary-key position when `pk` is set), and
takes the buckets the verifier's descent flags. Before applying anything, the
rebuild is checked against the detection run: the round count, the key-request
and key-message byte sizes, and the reported keys (which must equal S Δ T
within the flagged buckets). If any check fails, the run stops with nothing
applied. The log lists each check as `OK` or `MISMATCH`.

## Config

`repair_bench` reads the same `config.json` as `bench`. It uses
`source_connection` and `target_connection` (both must be `"type": "postgres"`),
plus each dataset's `pk` if set. The work table is created and repaired through
`target_connection`, and S is read through `source_connection`.

Add these fields to each dataset you want to repair. Datasets without
`repair_target_table` are skipped.

```json
"repair_target_table": "title_ratings_rand_trunc_size0",
"repair_key_columns":  ["tconst"]
```

`repair_key_columns` defaults to the dataset's `pk`. `source_query` and
`ground_truth_source_query` are used as given. The target-side queries are
replaced by `SELECT * FROM <work table>`.

## Preconditions (checked at start)

- The source query and the target table have no NULLs and no `|` in any
  value. Otherwise `rowKey()` strings can't be turned back into rows.
- The source has no duplicate rows. The diff modes need this, because they
  decide which side a reported row came from by whether it is present at T.

## Run

```bash
./build/repair_bench -c config.json -d <dataset> [-m <mode>]
```

Logs go to `logs/repair_<mode>/<dataset>_repair_<mode>/`. Each run also
appends one line to `logs/repair_summary.csv`. The header is written when the
file is new, and repeated runs add lines. Columns: dataset, mode, detection
bytes, detection rounds, detection CPU (src, ver), repair bytes, repair
rounds, repair CPU (src, ver), repair wall-clock (src, ver), rows deleted,
rows inserted, residual (rowKey), residual (`EXCEPT ALL`, or `NA`). Times are
in ms.
