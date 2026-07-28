# post_migration_data_integrity_verification
## Build

### Prerequisites

| Dependency | Ubuntu/Debian | macOS |
|---|---|---|
| CMake ≥ 3.16 | `sudo apt install cmake` | `brew install cmake` |
| C++20 compiler (g++ or clang++) | `sudo apt install g++` | Xcode Command Line Tools |
| libpq (PostgreSQL client) | `sudo apt install libpq-dev` | `brew install libpq` |
| OpenSSL | `sudo apt install libssl-dev` | `brew install openssl` |

### Native build

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

- `cmake -S . -B build` configures the project (see `CMakeLists.txt`) into a fresh
  `build/` directory, locating `libpq` and `OpenSSL` via `find_package` and
  registering every method source under `methods/` and `core_code/` as part of
  the single `bench` target.
- `cmake --build build --parallel` compiles and links that target, using all
  available cores.
- Compilation uses `-O3 -march=native -Wall -Wextra` (set in `CMakeLists.txt`).
  `-march=native` tunes codegen for the exact CPU you build on — the binary is
  **not portable** to other machines; use the Docker build (which pins
  `-march=x86-64-v2`) if you need to ship a binary that runs elsewhere.

The binary is written to `build/bench`. It expects `lib/` (bundled pre-built
libraries, e.g. `minisketch`, `xxhash`) alongside it at runtime; the executable
is linked with an `-Wl,-rpath,$ORIGIN/lib` flag, so as long as you run it from
the repo root (where `lib/` lives next to `build/`), both paths resolve
automatically without needing `LD_LIBRARY_PATH`.

Once built, see [`LIST_DATASETS_GUIDE.md`](LIST_DATASETS_GUIDE.md) for how to
run `bench` across every dataset in `config.json` (via the `list_datasets.sh`
wrapper) or invoke it directly for a single method/dataset combination.

### Docker build

Docker is the recommended path — it pins the toolchain and avoids dependency conflicts.

```bash
docker build -t pmdiv .
```

The image uses a two-stage build: the builder stage compiles with `-march=x86-64-v2` (portable across modern x86-64 hosts) and the runtime stage copies only the binary and required shared libraries.

To run with persistent logs and a config file:

```bash
docker run --rm \
  -v $(pwd)/config.json:/app/config.json \
  -v $(pwd)/logs:/app/logs \
  pmdiv
```

> **Note:** If you are building for a fixed host and want maximum performance, remove `-DCMAKE_CXX_FLAGS="-march=x86-64-v2"` from the Dockerfile `RUN cmake` line. The native build already uses `-march=native`.

## Input Data
To input data, you need a postgres database. Then, create a ```config.json``` file of the following format:

```
{
    "connection": {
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

### Comparing across backends (Postgres, MySQL, CSV)

`"connection"` above is always registered as the default connection, used by
any dataset role that doesn't say otherwise. Each of the four roles per
dataset — `source`, `verifier`, `ground_truth_source`, `ground_truth_verifier`
— can independently be pointed elsewhere with two optional fields:

- **`<role>_connection`**: the name of an entry in a top-level `"connections"`
  map (instead of the default). Each entry needs a `"type"` of `"postgres"` or
  `"mysql"`, plus `host`/`dbname`/`user`/`password`/`port`.
- **`<role>_path`**: a path to a CSV file (first line = header row). When
  present, the corresponding `<role>_query` field is ignored — CSV has no
  query engine, it's just streamed line by line.

This is the actual "post-migration" case: verify a table against wherever it
landed, whether that's the same Postgres instance, a different engine, or a
flat-file export.

```json
{
    "connection": {
        "host": "old-host", "dbname": "olddb", "user": "user", "password": "pw", "port": "5432"
    },
    "connections": {
        "migrated_mysql": {
            "type": "mysql",
            "host": "new-host", "dbname": "newdb", "user": "user", "password": "pw", "port": "3306"
        }
    },
    "datasets": [
        {
            "name":                        "orders_pg_to_mysql",
            "d":                           1000,
            "source_query":                "SELECT * FROM orders",
            "verifier_connection":         "migrated_mysql",
            "verifier_query":              "SELECT * FROM orders",
            "ground_truth_source_query":   "SELECT * FROM orders",
            "ground_truth_verifier_query": "SELECT * FROM orders"
        },
        {
            "name":                        "orders_pg_to_csv_export",
            "d":                           1000,
            "source_query":                "SELECT * FROM orders",
            "verifier_path":               "/data/orders_export.csv",
            "ground_truth_source_query":   "SELECT * FROM orders",
            "ground_truth_verifier_path":  "/data/orders_export.csv"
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
| `sizes` | Fractions of `db_size` (e.g. `1E-4`, `0.05`, `0.3`) that determine how many rows are corrupted in each generated table. |
| `error_col` | Column to target for value-level errors (truncate, wrong value, bad case). |
| `length` | Truncation length used by the `trunc` error type. |
| `isErrorColNumeric` | Whether `error_col` should be treated as numeric when truncating. |

### What it does

For each entry in `sizes`, and for each error type below, the script:

1. Copies `source_name` into a new table via `DBCopy` (drop-and-recreate),
   named `<source_name>_<random|clustered>_<error_type>_size<n>`.
2. Corrupts a subset of rows in the copy — either a **random** sample (rows
   chosen uniformly) or a **clustered** sample (a contiguous block of
   primary keys, offset by 10) — leaving the original `source_name` untouched.

Error types generated (see [`error.py`](error_introduction/error.py) for
implementations): `trunc` (truncate a column's value), `missingrow` (delete
rows), `duprows`/`pairduprows`/`tripleduprows`/`quadduprows` (duplicate rows
1–4x), `wrongval` (replace a column's value: OVE), `badcase` (flip string case: emulates BCE),
`colshift` (shift a column's values across rows: AGVD).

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

## Raw Data
All runs done are stored in the `raw_data` directory.