#!/usr/bin/env bash
set -e

cd "$(dirname "${BASH_SOURCE[0]}")"

python3 parse_data/parse_log.py
python3 parse_data/graph_results.py
