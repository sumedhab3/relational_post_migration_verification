#!/usr/bin/env bash

for i in 11620 13944 17430 23240 34860; do
    ./build/iblt_peel_test \
        --source-file hashes/C_vs_C_source.txt \
        --verifier-file hashes/C_vs_C_trunc_size3.txt \
        --cells "$i" --cell-seeds-file example_seeds.txt --trials 100
done
