# IBLT peeling test

`iblt_peel_test` checks whether an IBLT can be fully peeled for a given pair of
integer lists. It uses the same `IBLT` class as the `iblt` method
(`methods/iblt/iblt.hpp`):

1. The **source** list and the **verifier** list each go into their own IBLT.
   Each integer is inserted as its decimal string.
2. The verifier IBLT is subtracted from the source IBLT.
3. The result is peeled. The test reports **PEELED** if every cell ends up
   empty, or **FAILED** if peeling gets stuck.

It doesn't report which values differ or how many there are, only whether
peeling finished.

## Building

The test has its own CMake project, separate from the main benchmark build. It
uses headers and libraries from the parent directory (`core_code/`,
`include/`, `lib/`) and needs the same dependencies, libpq and xxhash.

```bash
cd test_iblt
cmake -S . -B build && cmake --build build
```

This produces `test_iblt/build/iblt_peel_test`.

## Input sources

You must use exactly one of these two input modes.

### 1. Integer files

```bash
./build/iblt_peel_test --source-file a.txt --verifier-file b.txt --cells 1200
```

Each file holds unsigned 64-bit integers separated by whitespace (one per line
is the format this tool writes). Values can be decimal or `0x` hex. Lines that
start with `#` are ignored. Anything else that isn't an integer is an error.

### 2. Database rows

```bash
./build/iblt_peel_test --config ../config.json --dataset LI_vs_LI_R_trunc_size0
```

Rows are fetched the same way as in `core_code/main.cpp`:

- The config's `source_connection` and `target_connection` set the connections
  (`postgres`, `mysql` or `csv`).
- The named dataset's `source_query` and `verifier_query` select the rows.

Each row becomes one integer, `XXH64(rowKey(row), 0)`, which is the same row
hash the rlh, hashtable and merkle methods use. The dataset's ground-truth
queries are not used.

### Saving fetched data to files

Fetching from the database can be slow. Save the hashes once and rerun from
the files afterwards:

```bash
# Fetch and save without running the test
./build/iblt_peel_test --config ../config.json --dataset NAME \
    --write-source-file a.txt --write-verifier-file b.txt --generate-only

# Run the test as many times as you like from the saved files
./build/iblt_peel_test --source-file a.txt --verifier-file b.txt --cells 1200
```

Without `--generate-only`, the files are written and the test runs in the
same command.

## Command-line arguments

### Input

| Argument | Description |
|---|---|
| `--source-file PATH` | File of source integers. Must be used with `--verifier-file`. |
| `--verifier-file PATH` | File of verifier integers. Must be used with `--source-file`. |
| `--dataset NAME`, `-d NAME` | Fetch rows for this dataset from the config. Can't be combined with the file options. |
| `--config PATH`, `-c PATH` | Config file used with `--dataset`. Default is `config.json` in the **current directory**, or the `PMDIV_CONFIG` environment variable if set. When you run from `test_iblt/`, pass `--config ../config.json`. |
| `--bad-kappa`, `-b` | Corrupt the verifier rows as they are read (the same simulated migration error as `bench --bad-kappa`). Only used with `--dataset`. |

### Output files

| Argument | Description |
|---|---|
| `--write-source-file PATH` | Write the source integers to this file, one per line in decimal. |
| `--write-verifier-file PATH` | Write the verifier integers to this file. |
| `--generate-only` | Write the files and exit without running the test. Requires both `--write-*-file` options. |

The `--write-*-file` options work in either input mode, but they're mainly for
saving database hashes.

### IBLT parameters

| Argument | Default | Description |
|---|---|---|
| `--cells N` | 2 × `d` with `--dataset`; **required** with files | Number of IBLT cells. The default is 2 × the dataset's `d` from the config, the same sizing `core_code/main.cpp` uses for the iblt method. If you use files, or the dataset has no positive `d`, you must give `--cells`. |
| `--hashes K` | `3` | Number of cell-index hash functions per value, from 1 to 8. |
| `--cell-seeds S0,S1,...` | `CELL_SEEDS` | Comma-separated seeds for the cell-index hashes (`CellSeeds` in `methods/iblt/iblt.hpp`), in decimal or `0x` hex. You can give up to 8. Seed *i* is used by hash function *i*, so only the first `K` matter. Any seeds you leave out keep their `CELL_SEEDS` defaults. Can't be combined with `--cell-seeds-file`. |
| `--cell-seeds-file PATH` | `CELL_SEEDS` | Read the cell seeds from a file instead. The file uses the same format as the integer files: whitespace-separated, decimal or `0x` hex, `#` comment lines. Up to 8 seeds, in hash-function order; seeds left out keep their `CELL_SEEDS` defaults. Can't be combined with `--cell-seeds`. See [example_seeds.txt](example_seeds.txt). |
| `--trials T` | `1` | Run the test `T` times. Trial 0 uses exactly the given (or default) seeds; each later trial derives a fresh, well-mixed set of seeds from them and the trial number (splitmix64), so every trial hashes differently. Use this to estimate how often a given cell count peels. |

Any other argument prints a usage message and exits with status 1.

## Output

```
Source file:       a.txt
Verifier file:     b.txt
Source integers:   100300
Verifier integers: 99900
IBLT:              cells=740 hashes=3
  Trial 0 (seeds=0x9e3779b97f4a7c15,0x6c62272e07bb0142,0x94d049bb133111eb): FAILED
  Trial 1 (seeds=0x4c3ddb8aef3de402,0x8bcb0a61a4f004ac,0xce9a53adf764df8c): FAILED
  Trial 2 (seeds=0xce9587b1e283ef72,0x66d0f6a0327ce258,0x63a5db26add1ab9): FAILED
  Trial 3 (seeds=0x4465e1f7c9d96732,0xacc889c9c066cb2,0xd63e1bedee1da197): PEELED
Peeling succeeded in 1/4 trial(s) (25.00%)
Log written to logs/iblt_peel_test/a_vs_b/
```

Each trial line shows the seeds of the hash functions in use and the result.
The last line gives the number of trials that peeled and the percentage.

### Log file

Every run also writes its results to a log file:

```
logs/iblt_peel_test/<label>/<label>_<YYYYMMDD_HHMMSS>.log
```

- `logs/` is relative to the **directory you run the command from**, and is
  created if it doesn't exist. This uses the same `Logger` as `bench`, so
  running from the project root puts these logs next to the benchmark logs.
- `<label>` is the dataset name with `--dataset`, or
  `<source file name>_vs_<verifier file name>` (without extensions) with
  file input. For example, `a.txt` and `b.txt` give `a_vs_b`.
- The log holds the same lines as the terminal output, except the final
  "Log written to" line: the input, the IBLT parameters, every trial's
  seeds and result, and the summary line with the success count and
  percentage.
- Nothing is logged if the run stops early because of an argument, input or
  database error. With `--generate-only`, no test runs and no log is written.

### Exit status

| Code | Meaning |
|---|---|
| `0` | Every trial peeled completely. |
| `2` | At least one trial failed to peel. |
| `1` | Bad arguments, an unreadable or invalid input file, or a config or database error. |

## Notes on peeling

- With 3 hash functions, peeling usually succeeds when the cell count is
  comfortably above about 1.22 × the number of differing values. Below that,
  it usually fails. The 2 × `d` default leaves room above that threshold.
- If a value appears two or more extra times on one side (for example three
  times in the source and once in the verifier), its cells hold a count of
  ±2 or more and can never be peeled. Peeling will fail even with plenty of
  cells.
- Peeling depends on the seeds. A cell count close to the threshold can peel
  with one set of seeds and fail with another, so use `--trials` to get a
  success rate rather than a single result.
