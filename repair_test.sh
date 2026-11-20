#!/usr/bin/env bash
# Runs ./build/repair_bench (see repair/README.md) over the datasets in config.json.
#
#   Usage: ./repair_test.sh [config.json]
#
# Only datasets with "repair_target_table" are run (repair_bench skips the rest).
# Logs:    logs/repair_<mode>/<dataset>_repair_<mode>/
# Summary: logs/repair_summary.csv (appended per run)

CONFIG=${1:-config_repair.json}
BIN=./build/repair_bench
WORK_TABLE=pmdiv_repair_work   # repair_bench default; override with -w
REPEATS=2

if [ ! -x "$BIN" ]; then
    echo "Missing $BIN, build it first (cd build && make repair_bench)" >&2
    exit 1
fi

run_repair() {
    local mode=$1 dataset=$2
    "$BIN" -c "$CONFIG" -d "$dataset" -m "$mode" -w "$WORK_TABLE"
    local rc=$?
    if [ $rc -ne 0 ]; then
        echo "FAILED: repair_bench -m $mode -d $dataset (exit $rc)" >&2
    fi
}

# Names of datasets that have "repair_target_table" set.
mapfile -t datasets < <(python3 -I -c '
import json, sys
for ds in json.load(open(sys.argv[1])).get("datasets", []):
    if "repair_target_table" in ds:
        print(ds["name"])
' "$CONFIG")

if [ ${#datasets[@]} -eq 0 ]; then
    echo "No datasets in $CONFIG have repair_target_table set (see repair/README.md, Config)." >&2
    exit 1
fi

for name in "${datasets[@]}"; do
    for ((i = 1; i <= REPEATS; i++)); do
        # Diff modes: method detects, then reported rows are deleted/inserted at T
        run_repair rlh    "$name"
        run_repair riblt  "$name"
        run_repair mbt    "$name"   # bench's mbt_rlh variant
        run_repair bloom  "$name"
        # Baselines
        run_repair t1     "$name"   # AGG detect, then TRUNCATE + full reload
        run_repair t2a    "$name"   # MBT buckets, replace flagged buckets
    done
done
