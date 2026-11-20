#!/usr/bin/env bash

run_bench() {
    local method=$1 dataset=$2
    ./build/bench -c "$config" -m $method -d $dataset
    local rc=$?
    if [ $rc -ne 0 ]; then
        echo "FAILED: bench -c $config -m $method -d $dataset (exit $rc)" >&2
    fi
}

config=${1:-test_run_resources/configs/config_csv_VT_er3.json}

mapfile -t datasets < <(grep '"name"' "$config" | sed 's/.*"name":[[:space:]]*"\([^"]*\)".*/\1/') # regex parse for name

for i in {1..1}; do
    for name in "${datasets[@]}"; do
        run_bench aggregate    $name
        # run_bench checksum     $name
        # run_bench iblt         $name
        # run_bench bloom        $name
        # run_bench riblt        $name
        # run_bench xor          $name
        # run_bench rlh          $name
        # run_bench merkle       $name
        # run_bench mbt          $name
        # run_bench mbt_rlh      $name
        # run_bench hashtable    $name
        # run_bench rbsr         $name
        # run_bench certainsync  $name
        # run_bench pinsketch    $name
        # run_bench pbs    $name
    done
done
