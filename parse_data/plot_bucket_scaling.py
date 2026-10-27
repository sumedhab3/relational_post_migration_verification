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
# second and third to last underscore-separated tokens in the directory name)
# and holds several repeated-run log files. Plots cpu time and heap growth
# (source and verifier) plus total communication bytes against the number of
# buckets.

ALGO = sys.argv[1] if len(sys.argv) > 1 else 'mbt'
assert ALGO in ('mbt', 'mbt_rlh'), f"unknown algorithm '{ALGO}', expected 'mbt' or 'mbt_rlh'"

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
LOGS_DIR = os.path.normpath(os.path.join(SCRIPT_DIR, '..', 'logs', ALGO))
TABLE_DIR = os.path.join(SCRIPT_DIR, '..', 'log_tables', ALGO, 'bucket_scaling')
GRAPH_DIR = os.path.join(SCRIPT_DIR, '..', 'graphs', f'{ALGO}_bucket_scaling')

METRICS = ['source_cpu_time', 'source_heap_growth', 'verifier_cpu_time', 'verifier_heap_growth', 'comm_cost']
METRIC_TITLES = {
    'source_cpu_time': 'Source CPU Time',
    'source_heap_growth': 'Source Heap Growth',
    'verifier_cpu_time': 'Verifier CPU Time',
    'verifier_heap_growth': 'Verifier Heap Growth',
    'comm_cost': 'Communication Cost',
}


def category_label(dirname):
    """Second and third to last underscore tokens, e.g. '..._1M_b_mbt' -> '1M_b'."""
    tokens = dirname.split('_')
    return '_'.join(tokens[-3:-1])


def parse_log(path):
    with open(path) as f:
        text = f.read()

    buckets = int(re.search(r'b=(\d+)', text).group(1))

    def section(name):
        m = re.search(rf'=== {name} ===\n(.*?)(?=\n===|\Z)', text, re.S)
        return m.group(1) if m else ''

    src = section('SOURCE COST')
    ver = section('VERIFIER COST')
    comm = section('COMMUNICATION')

    src_cpu = float(re.search(r'CPU time\s*:\s*([\d.]+)', src).group(1))
    src_heap = float(re.search(r'Heap growth\s*:\s*([\d.]+)', src).group(1))
    ver_cpu = float(re.search(r'CPU time\s*:\s*([\d.]+)', ver).group(1))
    ver_heap = float(re.search(r'Heap growth\s*:\s*([\d.]+)', ver).group(1))
    comm_bytes = float(re.search(r'Total bytes\s*:\s*([\d.]+)', comm).group(1))

    return buckets, [src_cpu, src_heap, ver_cpu, ver_heap, comm_bytes]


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
        run_stats = []
        for logfile in logfiles:
            buckets, stats = parse_log(os.path.join(dirpath, logfile))
            buckets_seen.add(buckets)
            run_stats.append(stats)

        if len(buckets_seen) != 1:
            raise ValueError(f"inconsistent bucket count within {dirname}: {buckets_seen}")

        run_stats = np.array(run_stats)
        mean = run_stats.mean(axis=0)
        var = run_stats.var(axis=0, ddof=1 if len(run_stats) > 1 else 0)

        rows.append({
            'category': category_label(dirname),
            'num_buckets': buckets_seen.pop(),
            **{f'{m}_mean': mean[i] for i, m in enumerate(METRICS)},
            **{f'{m}_var': var[i] for i, m in enumerate(METRICS)},
        })

    rows.sort(key=lambda r: r['num_buckets'])
    return pd.DataFrame(rows)


def save_tables(df):
    os.makedirs(TABLE_DIR, exist_ok=True)
    for metric in METRICS:
        out = df[['category', 'num_buckets', f'{metric}_mean', f'{metric}_var']].rename(
            columns={f'{metric}_mean': metric, f'{metric}_var': f'{metric}_variance'}
        )
        out.to_csv(os.path.join(TABLE_DIR, f'{metric}.dat'), sep='\t', index=False)


def plot_metric(ax, df, metric):
    x = df['num_buckets'].to_numpy()
    y = df[f'{metric}_mean'].to_numpy()
    var = df[f'{metric}_var'].to_numpy()

    if 'cpu_time' in metric:
        y = y / 1000  # ms -> s
        var = var / 1000 ** 2
    else:
        y = y / 1e6  # B -> MB
        var = var / 1e6 ** 2

    std = var ** 0.5
    coeff_of_var = np.divide(std, y, out=np.zeros_like(std), where=y != 0)
    yerr = np.where(coeff_of_var > 0.05, std, np.nan)

    ax.errorbar(x, y, yerr=yerr, marker='o', color='#009bd0', capsize=3, elinewidth=1, capthick=1)

    ax.set_xscale('log')
    xticks = [10 ** e for e in range(4, 9)]
    ax.set_xticks(xticks)
    ax.set_xticklabels([f'$10^{e}$' for e in range(4, 9)])
    ax.xaxis.set_minor_locator(mtick.NullLocator())

    ax.set_box_aspect(1)
    ax.set_title(METRIC_TITLES[metric])
    ax.set_xlabel('number of buckets')
    ax.set_ylabel('time (s)' if 'cpu_time' in metric else 'size (MB)')


def make_plots(df):
    os.makedirs(GRAPH_DIR, exist_ok=True)

    fig, axes = plt.subplots(nrows=1, ncols=len(METRICS), figsize=(4 * len(METRICS), 4))
    for ax, metric in zip(axes, METRICS):
        plot_metric(ax, df, metric)

        single_fig, single_ax = plt.subplots(figsize=(5, 4))
        plot_metric(single_ax, df, metric)
        single_fig.savefig(os.path.join(GRAPH_DIR, f'{metric}.png'), dpi=300, bbox_inches='tight')
        plt.close(single_fig)

    fig.subplots_adjust(wspace=0.5)
    fig.savefig(os.path.join(GRAPH_DIR, 'all.png'), dpi=300, bbox_inches='tight')
    plt.close(fig)


if __name__ == '__main__':
    plt.close('all')
    plt.rcParams.update({'font.size': 14})

    df = collect_categories()
    save_tables(df)
    make_plots(df)

    print(f"[{ALGO}]")
    print(df[['category', 'num_buckets']].to_string(index=False))
    print(f"\nTables written to {os.path.normpath(TABLE_DIR)}")
    print(f"Graphs written to {os.path.normpath(GRAPH_DIR)}")
