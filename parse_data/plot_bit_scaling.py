import os
import re

import numpy as np
import pandas as pd
import matplotlib.pyplot as plt

# Parses ./post_migration_data_integrity_verification/logs/bloom, where each
# subdirectory is one run at a fixed Bloom filter bits-per-entry setting
# (e.g. TR_vs_TR_C_trunc_size5_2_bit_bloom -> category "2_bit", the second
# and third to last underscore-separated tokens in the directory name) and
# holds several repeated-run log files. Plots cpu time and heap growth
# (source and verifier) plus total communication bytes against the number of
# bits per entry.

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
LOGS_DIR = os.path.normpath(os.path.join(SCRIPT_DIR, '..', 'logs', 'bloom'))
TABLE_DIR = os.path.join(SCRIPT_DIR, '..', 'log_tables', 'bloom', 'bit_scaling')
GRAPH_DIR = os.path.join(SCRIPT_DIR, '..', 'graphs', 'bloom_bit_scaling')

METRICS = ['source_cpu_time', 'source_heap_growth', 'verifier_cpu_time', 'verifier_heap_growth', 'comm_cost', 'recall']
METRIC_TITLES = {
    'source_cpu_time': 'Source CPU Time',
    'source_heap_growth': 'Source Heap Growth',
    'verifier_cpu_time': 'Verifier CPU Time',
    'verifier_heap_growth': 'Verifier Heap Growth',
    'comm_cost': 'Communication Cost',
    'recall': 'Recall',
}


def category_label(dirname):
    """Second and third to last underscore tokens, e.g. '..._2_bit_bloom' -> '2_bit'."""
    tokens = dirname.split('_')
    return '_'.join(tokens[-3:-1])


def parse_log(path):
    with open(path) as f:
        text = f.read()

    bits_per_entry = int(re.search(r'bitsPerEntry=(\d+)', text).group(1))

    def section(name):
        m = re.search(rf'=== {name} ===\n(.*?)(?=\n===|\Z)', text, re.S)
        return m.group(1) if m else ''

    src = section('SOURCE COST')
    ver = section('VERIFIER COST')
    comm = section('COMMUNICATION')
    correctness = section('CORRECTNESS')

    src_cpu = float(re.search(r'CPU time\s*:\s*([\d.]+)', src).group(1))
    src_heap = float(re.search(r'Heap growth\s*:\s*([\d.]+)', src).group(1))
    ver_cpu = float(re.search(r'CPU time\s*:\s*([\d.]+)', ver).group(1))
    ver_heap = float(re.search(r'Heap growth\s*:\s*([\d.]+)', ver).group(1))
    comm_bytes = float(re.search(r'Total bytes\s*:\s*([\d.]+)', comm).group(1))
    recall = float(re.search(r'Recall\s*:\s*([\d.]+)%', correctness).group(1))

    return bits_per_entry, [src_cpu, src_heap, ver_cpu, ver_heap, comm_bytes, recall]


def collect_categories():
    rows = []  # one dict per category directory
    for dirname in sorted(os.listdir(LOGS_DIR)):
        dirpath = os.path.join(LOGS_DIR, dirname)
        if not os.path.isdir(dirpath):
            continue

        logfiles = [f for f in os.listdir(dirpath) if f.endswith('.log')]
        if not logfiles:
            continue

        bits_seen = set()
        run_stats = []
        for logfile in logfiles:
            bits, stats = parse_log(os.path.join(dirpath, logfile))
            bits_seen.add(bits)
            run_stats.append(stats)

        if len(bits_seen) != 1:
            raise ValueError(f"inconsistent bitsPerEntry within {dirname}: {bits_seen}")

        run_stats = np.array(run_stats)
        mean = run_stats.mean(axis=0)
        var = run_stats.var(axis=0, ddof=1 if len(run_stats) > 1 else 0)

        rows.append({
            'category': category_label(dirname),
            'bits_per_entry': bits_seen.pop(),
            **{f'{m}_mean': mean[i] for i, m in enumerate(METRICS)},
            **{f'{m}_var': var[i] for i, m in enumerate(METRICS)},
        })

    rows.sort(key=lambda r: r['bits_per_entry'])
    return pd.DataFrame(rows)


def save_tables(df):
    os.makedirs(TABLE_DIR, exist_ok=True)
    for metric in METRICS:
        out = df[['category', 'bits_per_entry', f'{metric}_mean', f'{metric}_var']].rename(
            columns={f'{metric}_mean': metric, f'{metric}_var': f'{metric}_variance'}
        )
        out.to_csv(os.path.join(TABLE_DIR, f'{metric}.dat'), sep='\t', index=False)


def plot_metric(ax, df, metric):
    x = df['bits_per_entry'].to_numpy()
    y = df[f'{metric}_mean'].to_numpy()
    var = df[f'{metric}_var'].to_numpy()

    if metric == 'recall':
        pass  # already a percentage
    elif 'cpu_time' in metric:
        y = y / 1000  # ms -> s
        var = var / 1000 ** 2
    else:
        y = y / 1e6  # B -> MB
        var = var / 1e6 ** 2

    std = var ** 0.5
    coeff_of_var = np.divide(std, y, out=np.zeros_like(std), where=y != 0)
    yerr = np.where(coeff_of_var > 0.05, std, np.nan)

    ax.errorbar(x, y, yerr=yerr, marker='o', color='#009bd0', capsize=3, elinewidth=1, capthick=1)

    ax.set_xticks(range(0, 71, 10))
    if metric == 'recall':
        ax.set_ylim(0, 105)

    ax.set_box_aspect(1)
    ax.set_title(METRIC_TITLES[metric])
    ax.set_xlabel('bits per entry')
    if metric == 'recall':
        ax.set_ylabel('recall (%)')
    else:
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

    print(df[['category', 'bits_per_entry']].to_string(index=False))
    print(f"\nTables written to {os.path.normpath(TABLE_DIR)}")
    print(f"Graphs written to {os.path.normpath(GRAPH_DIR)}")
