# User Guide — `list_datasets.sh`

`list_datasets.sh` is a convenience wrapper that runs the `bench` binary once per
**(method, dataset)** pair for every dataset defined in `config.json`. This guide
covers what the script does, and documents every underlying `bench` parameter
(defined in [`core_code/main.cpp`](core_code/main.cpp)) that governs its behavior.

---

## Prerequisites

- `bench` must be built (see `README.md` — native or Docker build). The script
  expects a `./build/bench` executable in the current working directory.
- A `config.json` file must exist in the current working directory (or be
  pointed to via `PMDIV_CONFIG` — see [Config path resolution](#config-path-resolution)).
- Run the script from the repo root, alongside `bench` and `config.json`:

  ```bash
  ./list_datasets.sh
  ```

---

## What the script does

1. **Discovers datasets** by grep/sed-parsing every `"name"` field out of
   `config.json` — it does not require `jq`, but it also means dataset names
   must appear as `"name": "..."` on their own line to be picked up.
2. **Loops over every discovered dataset**, and for each one runs a fixed list
   of methods:

   ```
   aggregate  checksum  iblt  bloom  riblt  xor
   rlh  merkle  mbt_rlh  hashtable  rbsr  certainsync
   ```

   Three methods are present in `main.cpp` but commented out in the script —
   `pinsketch`, `pbs`, `psr` — because they are slower/experimental. Uncomment
   the corresponding `run_bench` lines in `list_datasets.sh` to include them.
3. **Invokes `bench`** for each pair as:

   ```bash
   ./bench -m <method> -d <dataset> -s
   ```

   `-s` (`--skip-correctness`) is hard-coded on every call — see below.
4. **Reports failures** without stopping the batch: if a `bench` invocation
   exits non-zero, the script prints `FAILED: bench -m <method> -d <dataset>
   (exit <code>)` to stderr and continues to the next run.
5. Each `bench` run writes its own log file under `logs/` (one per method/dataset
   run) — the script itself does not aggregate or summarize results.

---

## `bench` parameters (defined in `main.cpp`)

`list_datasets.sh` only ever passes `-m`, `-d`, and `-s` to `bench`, but the
binary understands the full set below. You can invoke `./bench` directly with
any of these for finer control than the script offers.

| Flag | Long form | Argument | Default | Meaning |
|---|---|---|---|---|
| `-c` | `--config` | path | `config.json` | Path to the JSON config file to load. |
| `-m` | `--method` | method name | *(unset = run all methods)* | Restrict the run to a single method. Must be one of the [valid methods](#valid-methods) below. |
| `-d` | `--dataset` | dataset name | *(unset = run all datasets)* | Restrict the run to a single dataset (must match a `"name"` in `config.json`). |
| `-s` | `--skip-correctness` | *(flag)* | off | Skip the ground-truth TP/FP/FN correctness check; only performance/cost is measured. `list_datasets.sh` always sets this. |
| `-b` | `--bad-kappa` | *(flag)* | off | Deliberately corrupts the verifier's standardization function, used to test/validate failure-detection behavior rather than a normal benchmark run. |

Any unrecognized argument causes `bench` to print usage and exit with status `1`.

### Valid methods

```
iblt  rbsr  bloom  riblt  xor  pinsketch  aggregate  checksum
rlh  certainsync  merkle  mbt_rlh  mbt  pbs  hashtable  cpi  cuckoo  old_riblt  psr
```

### Config path resolution

Priority order, highest first:

1. `--config <path>` / `-c <path>` passed on the command line.
2. `PMDIV_CONFIG` environment variable.
3. `config.json` in the current directory (the default).

`list_datasets.sh` never passes `-c`, so to point the whole batch at a
different config file without editing the script, export `PMDIV_CONFIG`
before running it:

```bash
PMDIV_CONFIG=/path/to/other_config.json ./list_datasets.sh
```

### Connection overrides

Fields under `"connection"` in `config.json` (`host`, `dbname`, `user`,
`password`, `port`) can each be overridden at runtime by the standard
PostgreSQL environment variables, which take precedence over the JSON values:

```bash
export PGHOST=localhost PGDATABASE=databasename PGUSER=myuser PGPASSWORD=secret PGPORT=5432
./list_datasets.sh
```

---

## Examples

Run the full batch (all datasets in `config.json`, all methods the script lists, correctness checks skipped):

```bash
./list_datasets.sh
```

Run a single method/dataset combination directly with `bench` (bypassing the script), including the correctness check:

```bash
./bench -m iblt -d TR_vs_TR_R_trunc_size2
```

Run everything for one dataset only, using a non-default config file:

```bash
./bench -d TR_vs_TR_R_trunc_size2 -c staging_config.json
```

Run the batch script against a different database without touching `config.json`:

```bash
PGHOST=staging-db PGDATABASE=stagingdb ./list_datasets.sh
```

Test kappa-corruption failure handling for one method:

```bash
./bench -m certainsync -d TR_vs_TR_R_trunc_size2 -b
```

---

## Customizing the script

`list_datasets.sh` has no CLI flags of its own — to change its behavior, edit
the file directly:

- **Add/remove methods**: add or comment out `run_bench <method> $name` lines
  inside the `for name in "${datasets[@]}"` loop.
- **Include correctness checks**: remove the `-s` flag from the `run_bench`
  function's `./bench` call (this will slow down every run since it re-queries
  ground truth).
- **Run against a subset of datasets**: either trim `config.json` temporarily,
  or replace the `mapfile` line with a hard-coded array of the dataset names
  you want.

---

## Output

Each `bench` invocation writes a timestamped log to `logs/<datasetName>_*.log`
containing costs, communication breakdown, and (unless `-s` is set) correctness
metrics. `list_datasets.sh` itself only prints failures to stderr — check
`logs/` for full results of a batch run.
