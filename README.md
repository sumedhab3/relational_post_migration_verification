# Relational Post-Migration Verification

The source code and data for **From Row Counts to Set Reconciliation: An Empirical Study of Relational Post-Migration Verification**, SIGMOD 2027. Link: [Paper](https://doi.org/10.1145/XXXXXXX)

## Quickstart

[Look Here.](QUICKSTART.md)

## Build

### Prerequisites

| Dependency | Ubuntu/Debian | macOS |
|---|---|---|
| CMake ≥ 3.16 | `sudo apt install cmake` | `brew install cmake` |
| C++20 compiler (g++ or clang++) | `sudo apt install g++` | Xcode Command Line Tools |
| libpq (PostgreSQL client) | `sudo apt install libpq-dev` | `brew install libpq` |
| OpenSSL | `sudo apt install libssl-dev` | `brew install openssl` |
| libmysqlclient (optional) | `sudo apt install libmysqlclient-dev` | `brew install mysql-client` |

> **macOS note:** Homebrew's `libpq`, `openssl` and `mysql-client` are keg-only,
> and `CMakeLists.txt` only adds `/opt/homebrew/opt/postgresql@14` to the search
> path. If CMake can't find them, pass their prefixes explicitly, e.g.
> `cmake -S . -B build -DCMAKE_PREFIX_PATH="$(brew --prefix libpq);$(brew --prefix openssl);$(brew --prefix mysql-client)"`.

### Native build

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

- `cmake -S . -B build` configures the project (see `CMakeLists.txt`) into a fresh
  `build/` directory, locating `libpq` and `OpenSSL` via `find_package` and
  registering two targets: `bench` (every method source under `methods/` plus
  `core_code/`) and `repair_bench` (the detect-and-repair experiment in
  `repair/`, built from a subset of the methods).
- `cmake --build build --parallel` compiles and links both targets, using all
  available cores.
- Compilation uses `-O3 -march=native -Wall -Wextra` (set per target in
  `CMakeLists.txt`). `-march=native` tunes codegen for the exact CPU you build
  on, so the binary is **not portable** to other machines.

The binaries are written to `build/bench` and `build/repair_bench`. At runtime
they need the bundled pre-built libraries in `lib/` (`minisketch`, `xxhash`).
CMake writes the absolute path of the repo's `lib/` directory into the
binary's RUNPATH, so a binary built in place finds them without
`LD_LIBRARY_PATH`, whatever directory you run it from. The binary also carries
an `$ORIGIN/lib` entry, but that resolves to `build/lib/`, which doesn't exist.
If you move or copy the repo after building, either rebuild or set
`LD_LIBRARY_PATH=<repo>/lib`.

Once built, see [`LIST_DATASETS_GUIDE.md`](LIST_DATASETS_GUIDE.md) for how to
run `bench` across every dataset in a config file (via the `list_datasets.sh`
wrapper) or invoke it directly for a single method/dataset combination. Note
that `list_datasets.sh` defaults to `config_csv_mixed.json` when no config path
is given, and as shipped only the `bloom` method is enabled. Uncomment the
other `run_bench` lines in the script to run more methods.

### Docker build

Docker is the recommended path — it pins the toolchain and avoids dependency conflicts.

```bash
docker build -t pmdiv .
```

The image uses a two-stage build: the builder stage compiles `bench` (with
MySQL support, since it installs `libmysqlclient-dev`), and the runtime stage
copies only `build/bench`, `lib/`, `list_datasets.sh` and `config.json`.

> **Portability caveat:** the Dockerfile passes
> `-DCMAKE_CXX_FLAGS="-march=x86-64-v2"`, intending a portable binary, but
> `CMakeLists.txt` adds `-march=native` per target. That flag appears later on
> the compiler command line and wins. **The image is currently tuned to the CPU
> of the machine that built it** and may crash with "illegal instruction" on
> older CPUs. Build the image on the host (or the same CPU family) you will run
> it on.

The container's entrypoint is `list_datasets.sh`, and any arguments after the
image name are passed to it. Pass the config path explicitly, because the
script otherwise defaults to `config_csv_mixed.json`, which is not in the image.
To run with persistent logs and your own config file:

```bash
docker run --rm \
  -v $(pwd)/config.json:/app/config.json \
  -v $(pwd)/logs:/app/logs \
  pmdiv config.json
```

Config files that use `"type": "csv"` connections also need the CSV files
mounted into the container at the paths the config names.

## Input Data
To input data, create a ```config.json``` file of the following format:

```json
{
    "source_connection": {
        "type":     "postgres",
        "host":     "hostname",
        "dbname":   "dbname",
        "user":     "user",
        "password": "pw",
        "port":     "5432"
    },
    "target_connection": {
        "type":     "postgres",
        "host":     "hostname",
        "dbname":   "dbname",
        "user":     "user",
        "password": "pw",
        "port":     "5432"
    },
    "datasets": [
        {
            "name":                        "log_name1",
            "d":                           1000,
            "source_query":                "SELECT * FROM source_table",
            "verifier_query":              "SELECT * FROM target_table",
            "ground_truth_source_query":   "SELECT * FROM source_table",
            "ground_truth_verifier_query": "SELECT * FROM target_table"
        },
        {
            "name":                        "log_name2",
            "d":                           1000,
            "source_query":                "SELECT * FROM source_table",
            "verifier_query":              "SELECT * FROM target_table",
            "ground_truth_source_query":   "SELECT * FROM source_table",
            "ground_truth_verifier_query": "SELECT * FROM target_table"
        },
        ...
    ]
}
```

Every dataset's `source_query`/`ground_truth_source_query` runs against
`source_connection`, and its `verifier_query`/`ground_truth_verifier_query`
runs against `target_connection`.

### Comparing across backends (Postgres, MySQL, CSV)

`source_connection` and `target_connection` don't have to be the same engine
— this is the actual "post-migration" case: verify a table against wherever
it landed, whether that's a different Postgres instance, a different engine
entirely, or a flat-file export. Each connection has a `"type"`:

- **`"postgres"` / `"mysql"`**: needs `host`/`dbname`/`user`/`password`/`port`.
- **`"csv"`**: needs a `"path"` to a CSV file (first line = header row) instead
  of connection fields. The corresponding `*_query` fields are ignored for
  that side — CSV has no query engine, it's just streamed line by line.

```json
{
    "source_connection": {
        "type": "postgres",
        "host": "old-host", 
        "dbname": "olddb", 
        "user": "user", 
        "password": "pw", 
        "port": "5432"
    },
    "target_connection": {
        "type": "mysql",
        "host": "new-host", 
        "dbname": "newdb", 
        "user": "user", 
        "password": "pw", 
        "port": "3306"
    },
    "datasets": [
        {
            "name":                        "orders_pg_to_mysql",
            "d":                           1000,
            "source_query":                "SELECT * FROM orders",
            "verifier_query":              "SELECT * FROM orders",
            "ground_truth_source_query":   "SELECT * FROM orders",
            "ground_truth_verifier_query": "SELECT * FROM orders"
        }
    ]
}
```

MySQL support is optional at build time — CMake looks for `libmysqlclient`
and, if it isn't found, the build still succeeds with Postgres + CSV support;
a dataset referencing a `"type": "mysql"` connection will fail at run time
with a clear message instead. Install `libmysqlclient-dev` (Ubuntu/Debian) or
`mysql-client` (macOS/Homebrew) and reconfigure with `cmake` to enable it.

## Generating test datasets with `set_db.py`

If you don't already have a source/verifier table pair with known discrepancies,
[`error_introduction/set_db.py`](error_introduction/set_db.py) generates them:
for a given source table it creates many copies and deliberately corrupts each
copy with a specific error type, size, and distribution, so you have
ground-truth-labeled "target" tables to point `bench` at.

### Prerequisites

- The source table must already exist in a reachable Postgres database.
- Set connection credentials in [`error_introduction/db_utils.py`](error_introduction/db_utils.py)
  (`username`, `pw`, `host`, `port` at the top of the file) — `set_db.py` has
  no CLI flags; everything is configured by editing module-level variables.

### Configuring a run

Edit the variables at the top of `set_db.py`:

| Variable | Meaning |
|---|---|
| `db_name` | Database containing the source table. |
| `source_name` | Name of the source table to copy and corrupt. |
| `pk_col` | Tuple of primary-key column name(s), e.g. `('id',)`. |
| `replace_val` | The value to replace in the bad rows |
| `db_size` | Approximate row count of `source_name`, used to scale error sizes. |
| `sizes` | Fractions of `db_size` (currently `1E-6, 1E-5, 1E-4, 1E-2, 0.1, 0.3`) that determine how many rows are corrupted in each generated table. The index in this list becomes the `size<n>` suffix. |
| `error_col` | Column to target for value-level errors (truncate, wrong value, bad case). |
| `length` | Truncation length used by the `trunc` error type. |
| `isErrorColNumeric` | Whether `error_col` should be treated as numeric when truncating. |

Each error type is also gated by a boolean flag at the top of the file. Only
the blocks whose flag is `True` run:

| Flag | Error type (table-name token) |
|---|---|
| `trunc` | `trunc` |
| `mr` | `missingrow` |
| `dr1` / `dr2` / `dr3` / `dr4` | `duprows` / `pairduprows` / `tripleduprows` / `quadduprows` |
| `ove` | `wrongval` |
| `bce` | `badcase` |
| `agvd` | `colshift` |
| `scaling` | single `<source_name>_rand_scaling` table with 1000 random `replace_val` replacements |
| `mixed` | single `<source_name>_rand_mixed` table (see below) |

Set the flags you need before running.

### What it does

For each enabled per-size error type, and for each entry in `sizes`, the script:

1. Copies `source_name` into a new table via `DBCopy` (drop-and-recreate),
   named `<source_name>_<rand|clustered>_<error_type>_size<n>`.
2. Corrupts a subset of rows in the copy, leaving the original `source_name`
   untouched. The `rand` table uses a **random** sample (rows chosen by
   `ORDER BY RANDOM()` with `SETSEED(0.5)`), and the `clustered` table uses a
   **clustered** sample (a contiguous block of primary keys starting at
   offset 10).

Error types (see [`error.py`](error_introduction/error.py) for
implementations): `trunc` (truncate a column's value to `length` characters),
`missingrow` (delete rows), `duprows`/`pairduprows`/`tripleduprows`/`quadduprows`
(insert 1–4 extra copies of each chosen row), `wrongval` (replace a column's
value with `replace_val`: OVE), `badcase` (uppercase a string column: emulates
BCE), `colshift` (shift a column's values down one row: AGVD).

`mixed` applies three errors to one copy: 1000 random `replace_val`
replacements, 1000 clustered deleted rows (offset 2000), and 1000 clustered
rows duplicated twice (offset 500).

### Running

```bash
cd error_introduction
python3 set_db.py
```

This can take a while for large `db_size`/`sizes` values, since every error
type × size combination copies the full source table. Progress is printed to
stdout with timestamps as each copy/corruption step completes.

### Using the generated tables

Each generated `<source_name>_..._size<n>` table can be referenced as the
`verifier_query` (and, since the corruption is known, as
`ground_truth_verifier_query`) target in `config.json`, with `source_query`
pointing back at the original `source_name` table — see [Input Data](#input-data) above.

## Running the repair experiment with `repair_test.sh`

[`repair_test.sh`](repair_test.sh) is a batch wrapper around `build/repair_bench`
(the detect-and-repair binary, documented in [`repair/README.md`](repair/README.md)).
It runs every repair mode against every repairable dataset in a config file.

```bash
cmake --build build --target repair_bench   # if not already built
./repair_test.sh [config.json]
```

- **Config path.** The optional argument is the config file to read. When it
  is omitted, the script defaults to `config_repair.json`, which is not
  shipped in the repo, so either create that file or pass a path explicitly
  (e.g. `./repair_test.sh config.json`).
- **Which datasets run.** Only datasets that set `"repair_target_table"` are
  run; the rest are skipped. If none do, the script exits with an error. See
  the [Config section of `repair/README.md`](repair/README.md#config) for the
  extra fields (`repair_target_table`, `repair_key_columns`) and the
  requirement that both connections be Postgres.
- **What runs.** For each dataset, the script runs each mode below, and
  repeats the whole set `REPEATS` times (2 by default):

  | Mode | What it does |
  |---|---|
  | `rlh`, `riblt`, `mbt`, `bloom` | The method detects the differences, then each reported row is deleted from or inserted into T. `mbt` here is bench's `mbt_rlh` variant. |
  | `t1` | Baseline: AGG detects a mismatch, then T is truncated and fully reloaded from S. |
  | `t2a` | Baseline: MBT flags buckets, then each flagged bucket's rows at T are replaced with the source's. |

- **Work table.** Every run drops and recreates the scratch table
  `pmdiv_repair_work` on `target_connection` and repairs that copy, so the
  original `repair_target_table` is never modified. To use a different name,
  edit `WORK_TABLE` at the top of the script.
- **Failures.** A failing run prints
  `FAILED: repair_bench -m <mode> -d <dataset> (exit <code>)` to stderr, and
  the script carries on with the next run.

Settings such as `REPEATS`, `WORK_TABLE` and the list of modes are variables or
lines in the script; edit them to change what runs.

### Output

- Per-run logs: `logs/repair_<mode>/<dataset>_repair_<mode>/`.
- Summary: one line per run is appended to `logs/repair_summary.csv` (the
  header is written only when the file is new). Re-running the script adds
  more lines rather than overwriting, so delete or move the file to start a
  fresh summary. The columns are listed in
  [`repair/README.md`](repair/README.md#run).

## Raw Data
The `raw_data` directory contains logs from benchmark runs made by the author,
the results behind this project's analysis and graphs. They are included for
reference and reproducibility. They are not produced by running the code
yourself.

Your own runs are written by `bench` to `logs/<method>/<dataset>/<dataset>_<timestamp>.log`
(relative to the working directory, or `/app/logs` in Docker).
