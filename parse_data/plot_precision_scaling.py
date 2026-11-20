import os
import re
import sys

import numpy as np
import pandas as pd
import matplotlib.pyplot as plt
import matplotlib.ticker as mtick

# Parses ./post_migration_data_integrity_verification/logs/<algo> (algo is
# 'mbt' or 'mbt_rlh'), where each subdirectory is one run at a fixed bucket
# count (e.g. TR_vs_TR_C_trunc_size5_1M_b_mbt -> bucket category "1M_b", the
# '<n>[k|M]_b' token in the directory name)
# and holds several repeated-run log files. Plots precision (from the
# CORRECTNESS section) against the number of buckets.

ALGO = sys.argv[1] if len(sys.argv) > 1 else 'mbt'
assert ALGO in ('mbt', 'mbt_rlh'), f"unknown algorithm '{ALGO}', expected 'mbt' or 'mbt_rlh'"

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
LOGS_DIR = os.path.normpath(os.path.join(SCRIPT_DIR, '..', 'logs', ALGO))
TABLE_DIR = os.path.join(SCRIPT_DIR, '..', 'log_tables', ALGO, 'precision_scaling')
GRAPH_DIR = os.path.join(SCRIPT_DIR, '..', 'graphs', f'{ALGO}_precision_scaling')


def category_label(dirname):
    """Bucket-size token, e.g. '..._1M_b_mbt' -> '1M_b', '..._100_b_mbt_rlh' -> '100_b'."""
    m = re.search(r'_(\d+[kM]?_b)_', dirname)
    return m.group(1) if m else dirname


def parse_log(path):
    with open(path) as f:
        text = f.read()

    buckets = int(re.search(r'b=(\d+)', text).group(1))

    m = re.search(r'=== CORRECTNESS ===\n(.*?)(?=\n===|\Z)', text, re.S)
    correctness = m.group(1) if m else ''

    precision = float(re.search(r'Precision\s*:\s*([\d.]+)%', correctness).group(1))

    return buckets, precision


def collect_categories():
    rows = []  # one dict per category directory
    for dirname in sorted(os.listdir(LOGS_DIR)):
        dirpath = os.path.join(LOGS_DIR, dirname)
        if not os.path.isdir(dirpath):
            continue

        logfiles = [f for f in os.listdir(dirpath) if f.endswith('.log')]
        if not logfiles:
            continue

        buckets_seen = set()
        precisions = []
        for logfile in logfiles:
            buckets, precision = parse_log(os.path.join(dirpath, logfile))
            buckets_seen.add(buckets)
            precisions.append(precision)

        if len(buckets_seen) != 1:
            raise ValueError(f"inconsistent bucket count within {dirname}: {buckets_seen}")

        precisions = np.array(precisions)
        mean = precisions.mean()
        var = precisions.var(ddof=1 if len(precisions) > 1 else 0)

        rows.append({
            'category': category_label(dirname),
            'num_buckets': buckets_seen.pop(),
            'precision_mean': mean,
            'precision_var': var,
        })

    rows.sort(key=lambda r: r['num_buckets'])
    return pd.DataFrame(rows)


def save_table(df):
    os.makedirs(TABLE_DIR, exist_ok=True)
    out = df[['category', 'num_buckets', 'precision_mean', 'precision_var']].rename(
        columns={'precision_mean': 'precision', 'precision_var': 'precision_variance'}
    )
    out.to_csv(os.path.join(TABLE_DIR, 'precision.dat'), sep='\t', index=False)


def make_plot(df):
    os.makedirs(GRAPH_DIR, exist_ok=True)

    x = df['num_buckets'].to_numpy()
    y = df['precision_mean'].to_numpy()
    var = df['precision_var'].to_numpy()

    std = var ** 0.5
    coeff_of_var = np.divide(std, y, out=np.zeros_like(std), where=y != 0)
    yerr = np.where(coeff_of_var > 0.05, std, np.nan)

    fig, ax = plt.subplots(figsize=(5, 4))
    ax.errorbar(x, y, yerr=yerr, marker='o', color='#009bd0', capsize=3, elinewidth=1, capthick=1)

    ax.set_xscale('log')
    lo = int(np.floor(np.log10(x.min())))
    hi = int(np.ceil(np.log10(x.max())))
    exps = range(lo, hi + 1)
    ax.set_xticks([10 ** e for e in exps])
    ax.set_xticklabels([f'$10^{{{e}}}$' for e in exps])
    ax.xaxis.set_minor_locator(mtick.NullLocator())

    ax.set_ylim(0, 100)
    ax.yaxis.set_major_formatter(mtick.PercentFormatter())

    ax.set_box_aspect(1)
    ax.set_title('Precision')
    ax.set_xlabel('number of buckets')
    ax.set_ylabel('precision (%)')

    fig.savefig(os.path.join(GRAPH_DIR, 'precision.png'), dpi=300, bbox_inches='tight')
    plt.close(fig)


if __name__ == '__main__':
    plt.close('all')
    plt.rcParams.update({'font.size': 14})

    df = collect_categories()
    save_table(df)
    make_plot(df)

    print(f"[{ALGO}]")
    print(df[['category', 'num_buckets', 'precision_mean']].to_string(index=False))
    print(f"\nTable written to {os.path.normpath(TABLE_DIR)}")
    print(f"Graph written to {os.path.normpath(GRAPH_DIR)}")
