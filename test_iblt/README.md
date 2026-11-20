# IBLT peeling test

`iblt_peel_test` checks whether an IBLT can be fully peeled for a given pair of
integer lists. It uses the same `IBLT` class as the `iblt` method
(`methods/iblt/iblt.hpp`):

1. The **source** list and the **verifier** list each go into their own IBLT.
   Each integer is inserted directly as a 64-bit value (`IBLT::insert(uint64_t)`).
2. The verifier IBLT is subtracted from the source IBLT.
3. The result is peeled. The test reports **PEELED** if every cell ends up
   empty, or **FAILED** if peeling gets stuck.

The IBLT is sized from the true difference `d` between the two lists (by
default 1.2d, 1.5d, 2d and 3d cells), and the trials are repeated at each
size. The tool reports `d`, but not which values differ.

## Building

The test has its own CMake project, separate from the main benchmark build. It
uses headers and libraries from the parent directory (`core_code/`,
`include/`, `lib/`) and needs the same dependencies: libpq and xxhash are
required. The MySQL client library (`mysqlclient`) is optional. If CMake
doesn't find it, the tool builds without MySQL support and `mysql`
connections fail at runtime.

```bash
cd test_iblt
cmake -S . -B build && cmake --build build
```

This produces `test_iblt/build/iblt_peel_test`.

## Input sources

You must use exactly one of these two input modes.

### 1. Integer files

```bash
./build/iblt_peel_test --source-file a.txt --verifier-file b.txt
```

Each file holds unsigned 64-bit integers separated by whitespace (one per line
is the format this tool writes). Values are parsed with `strtoull(..., 0)`:

- Values can be decimal or `0x` hex.
- A leading `0` means **octal**, so `0123` reads as 83 and `089` is an error.
  Don't zero-pad decimal values.
- A leading `-` is accepted and wraps around (for example, `-1` becomes
  2⁶⁴−1).

A line whose **first character** is `#` is ignored. Indented comments and
trailing comments (`123 # note`) are not supported. Any other token that isn't
an integer is an error.

### 2. Database rows

```bash
./build/iblt_peel_test --config config_TR.json --dataset TR_vs_TR --bad-kappa
```

[config_TR.json](config_TR.json) is an example config with one dataset,
`TR_vs_TR`. Fill in its connection details before you use it. Its source and
verifier queries both read `title_ratings`, so without `--bad-kappa` the two
lists are identical (`d` = 0) and the test stops with an error unless you give
`--cells`. `--bad-kappa` corrupts the verifier rows so that there is a
difference to peel.

Rows are fetched the same way as in `core_code/main.cpp`:

- The config's `source_connection` and `target_connection` set the connections
  (`postgres`, `mysql` or `csv`). `mysql` works only if the MySQL client
  library was found at build time (see [Building](#building)).
- The named dataset's `source_query` and `verifier_query` select the rows.
- A relative CSV `path` is resolved against the config file's directory, not
  the current directory.

Each row becomes one integer, `XXH64(rowKey(row), 0)`, which is the same row
hash the rlh, hashtable and merkle methods use. The dataset's `d`, `pk` and
ground-truth queries are not used.

### Saving fetched data to files

Fetching from the database can be slow. Save the hashes once and rerun from
the files afterwards:

```bash
# Fetch and save without running the test
./build/iblt_peel_test --config config_TR.json --dataset TR_vs_TR --bad-kappa \
    --write-source-file a.txt --write-verifier-file b.txt --generate-only

# Run the test as many times as you like from the saved files
./build/iblt_peel_test --source-file a.txt --verifier-file b.txt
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
| `--config PATH`, `-c PATH` | Config file used with `--dataset`. Default is `config.json` in the **current directory**, or the `PMDIV_CONFIG` environment variable if set. `PMDIV_CONFIG` also wins over an explicit `--config config.json`, because the check compares the path string. When you run from `test_iblt/`, the default is `test_iblt/config.json`, not the project's `config.json`. For the example config, pass `--config config_TR.json`. |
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
| `--cell-factors F1,F2,...` | `1.2,1.5,2,3` | Run the trials once per factor, with `ceil(F × d)` cells, where `d` is the **true difference** between the two lists: the number of values only in the source plus the number only in the verifier (counting repeats), computed from the inputs themselves. The config's `d` is not used. Applies whenever `--cells` is not given. |
| `--cells N` | — | Run with exactly `N` cells instead of the factors. Can't be combined with `--cell-factors`. Required if the two lists are identical (`d` = 0). |
| `--hashes K` | `3` | Number of cell-index hash functions per value, from 1 to 8. |
| `--cell-seeds S0,S1,...` | `CELL_SEEDS` | Comma-separated seeds for the cell-index hashes (`CellSeeds` in `methods/iblt/iblt.hpp`), in decimal or `0x` hex. You can give up to 8. Seed *i* is used by hash function *i*, so only the first `K` matter. Any seeds you leave out keep their `CELL_SEEDS` defaults. Can't be combined with `--cell-seeds-file`. |
| `--cell-seeds-file PATH` | `CELL_SEEDS` | Read the cell seeds from a file instead. The file uses the same format as the integer files: whitespace-separated, decimal or `0x` hex, `#` comment lines. Up to 8 seeds, in hash-function order; seeds left out keep their `CELL_SEEDS` defaults. Can't be combined with `--cell-seeds`. See [example_seeds.txt](example_seeds.txt). |
| `--trials T` | `1` | Run the test `T` times. Trial 0 uses exactly the given (or default) seeds; each later trial derives a fresh, well-mixed set of seeds from them and the trial number (splitmix64), so every trial hashes differently. Use this to estimate how often a given cell count peels. The same seeds are used at every cell count. |

Any other argument prints a usage message and exits with status 1.

## Output

The example below comes from file input with `--trials 10000`, as in
[do_test.sh](do_test.sh). The `hashes/` files are not in the repository.
Create them first with `--write-source-file`/`--write-verifier-file` (see
[Saving fetched data to files](#saving-fetched-data-to-files)). The output is
trimmed where it shows `...`.

```
Source file:       hashes/C_vs_C_source.txt
Verifier file:     hashes/C_vs_C_trunc_size3.txt
Source integers:   581012
Verifier integers: 581012
Difference:        5586 only in source, 5586 only in verifier
True difference d: 11172

IBLT:              1.2d -> cells=13407 hashes=3
  Trial 0 (seeds=...): FAILED
  ...
  ... 9995 further trial(s) not shown (only the first 5 are logged)
1.2d (cells=13407): peeling succeeded in 1/10000 trial(s) (0.01%)

IBLT:              1.5d -> cells=16758 hashes=3
  ...
1.5d (cells=16758): peeling succeeded in 10000/10000 trial(s) (100.00%)

  ... (2d and 3d blocks) ...

Summary (d = 11172):
  1.2d (cells=13407): peeling succeeded in 1/10000 trial(s) (0.01%)
  1.5d (cells=16758): peeling succeeded in 10000/10000 trial(s) (100.00%)
  2d (cells=22344): peeling succeeded in 10000/10000 trial(s) (100.00%)
  3d (cells=33516): peeling succeeded in 10000/10000 trial(s) (100.00%)
Log written to logs/iblt_peel_test/C_vs_C_source_vs_C_vs_C_trunc_size3/
```

The header gives the input sizes and the true difference `d`. Then there is
one block per cell count: each trial line shows the seeds of the hash
functions in use and the result (only the first 5 trials are listed), and
the block ends with the number of trials that peeled and the percentage. The
final summary repeats those lines for all cell counts.

### Speed

Values that appear in both lists cancel exactly when the two IBLTs are
subtracted, so the tool removes them up front and inserts only the
difference (bit-identical results, but `d` inserts per trial instead of
the full list sizes). Trials run in parallel on all available cores.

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
- The log holds the test results: the input, `d`, each cell count's IBLT
  parameters, trial lines and success line, and the final summary. The
  progress lines (`Fetching ... rows`, `Wrote N ... integers`) and the final
  "Log written to" line appear only in the terminal.
- No log is written if the run stops because of an argument, input or
  database error, or with `--generate-only`. One exception: if the lists are
  identical (`d` = 0) and `--cells` isn't given, the log file has already been
  created, so it holds the header lines before the error.

### Exit status

| Code | Meaning |
|---|---|
| `0` | Every trial at every cell count peeled completely. |
| `2` | At least one trial failed to peel (at any cell count). |
| `1` | Bad arguments, an unreadable or invalid input file, a config or database error, or identical lists (`d` = 0) without `--cells`. |

## Notes on peeling

- With 3 hash functions, peeling usually succeeds when the cell count is
  comfortably above about 1.22 × the number of differing values (`d`). Below
  that, it usually fails. The default factors bracket that threshold: 1.2d is
  just below it, and 1.5d, 2d and 3d are above it.
- If a value appears two or more extra times on one side (for example three
  times in the source and once in the verifier), its cells hold a count of
  ±2 or more and can never be peeled. Peeling will fail even with plenty of
  cells.
- Peeling depends on the seeds. A cell count close to the threshold can peel
  with one set of seeds and fail with another, so use `--trials` to get a
  success rate rather than a single result.
