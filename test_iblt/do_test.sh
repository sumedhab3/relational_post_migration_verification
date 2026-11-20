#!/usr/bin/env bash

# Source vs each truncated verifier (sizes 1-4).
# Cells = 1.2d, 1.5d, 2d, 3d, where d is the true difference between the lists.
for size in 1 2 3 4; do
    ./build/iblt_peel_test \
        --source-file hashes/C_vs_C_source.txt \
        --verifier-file "hashes/C_vs_C_trunc_size${size}.txt" \
        --cell-factors 1.2,1.5,2,3 --cell-seeds-file example_seeds.txt --trials 10000
done
