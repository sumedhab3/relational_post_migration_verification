import os
import re
import sys

import numpy as np
import pandas as pd
import matplotlib.pyplot as plt
import matplotlib.ticker as mtick

# Parses ./post_migration_data_integrity_verification/logs/<algo> (algo is
# 'mbt' or 'mbt_rlh'), or the directory set in LOGS_DIR_OVERRIDE, where each subdirectory is one run at a fixed bucket
# count (e.g. TR_vs_TR_C_trunc_size5_1M_b_mbt -> bucket category "1M_b", the
# second and third to last underscore-separated tokens in the directory name)
# and holds several repeated-run log files. Plots cpu time and heap growth
# (source and verifier) plus total communication bytes against the number of
# buckets.

ALGO = sys.argv[1] if len(sys.argv) > 1 else 'mbt'
assert ALGO in ('mbt', 'mbt_rlh'), f"unknown algorithm '{ALGO}', expected 'mbt' or 'mbt_rlh'"

# Path to the directory holding the per-bucket-count run subdirectories.
# Leave as None to use ../logs/<ALGO> relative to this script. Relative paths
# are resolved against this script's directory.
LOGS_DIR_OVERRIDE = '../logs_U_bucket/mbt'

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
LOGS_DIR = os.path.normpath(os.path.join(SCRIPT_DIR, LOGS_DIR_OVERRIDE) if LOGS_DIR_OVERRIDE
                            else os.path.join(SCRIPT_DIR, '..', 'logs', ALGO))
assert os.path.isdir(LOGS_DIR), f"logs directory not found: {LOGS_DIR}"

# x position (number of buckets) of the dotted vertical line labelled 'd' drawn
# on every graph; a second dotted line is drawn at 10d. Set to None to leave
# both lines out.
D = 320

# Horizontal reference lines on the communication cost graph:
# (label, total bytes, color).
COMM_REFERENCE_LINES = [
    ('RIBLT', 58417, '#d62728'),
    ('RLH', 13162086, '#7b3fbf'),
]

TABLE_DIR = os.path.join(SCRIPT_DIR, '..', 'log_tables', ALGO, 'bucket_scaling')
GRAPH_DIR = os.path.join(SCRIPT_DIR, '..', 'graphs', f'{ALGO}_bucket_scaling')

METRICS = ['source_cpu_time', 'source_heap_growth', 'verifier_cpu_time', 'verifier_heap_growth', 'comm_cost']


def category_label(dirname):
    """Bucket-size token, e.g. '..._1M_b_mbt' -> '1M_b', '..._100_b_mbt_rlh' -> '100_b'."""
    m = re.search(r'_(\d+[kM]?_b)_', dirname)
    return m.group(1) if m else dirname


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


# One graph per entry: (output name, title, [(metric, legend label, color)]).
# Source and verifier share a graph for cpu time and heap growth.
PLOTS = [
    ('cpu_time', 'CPU Time', [
        ('source_cpu_time', 'source', '#009bd0'),
        ('verifier_cpu_time', 'verifier', '#e8743b'),
    ]),
    ('heap_growth', 'Heap Growth', [
        ('source_heap_growth', 'source', '#009bd0'),
        ('verifier_heap_growth', 'verifier', '#e8743b'),
    ]),
    ('comm_cost', 'Communication Cost', [
        ('comm_cost', None, '#009bd0'),
    ]),
]


def plot_series(ax, df, metric, label, color):
    x = df['num_buckets'].to_numpy()
    y = df[f'{metric}_mean'].to_numpy()
    var = df[f'{metric}_var'].to_numpy()

    if 'cpu_time' in metric:
        y = y / 1000  # ms -> s
        var = var / 1000 ** 2
    elif metric == 'comm_cost':
        pass  # kept in bytes
    else:
        y = y / 1e6  # B -> MB
        var = var / 1e6 ** 2

    std = var ** 0.5
    coeff_of_var = np.divide(std, y, out=np.zeros_like(std), where=y != 0)
    yerr = np.where(coeff_of_var > 0.05, std, np.nan)

    ax.errorbar(x, y, yerr=yerr, marker='o', color=color, label=label,
                capsize=3, elinewidth=1, capthick=1)


def plot_panel(ax, df, title, series):
    for metric, label, color in series:
        plot_series(ax, df, metric, label, color)

    is_comm = series[0][0] == 'comm_cost'

    if D is not None:
        # On the comm graph the curve is still near the top just left of d,
        # so its label goes halfway down there, where the plot is empty.
        d_y = 0.5 if is_comm else 0.98
        for x_line, text, color, y_text in ((D, 'd', '0.3', d_y),
                                            (10 * D, '10d', '#1a9850', 0.98)):
            ax.axvline(x_line, linestyle=':', color=color, linewidth=1.5)
            # x in data coords, y in axes coords: just left of the line (clear
            # of the data and the upper-right legend)
            ax.annotate(text, xy=(x_line, y_text), xycoords=('data', 'axes fraction'),
                        xytext=(-3, 0), textcoords='offset points',
                        color=color, fontsize=11, ha='right', va='top')

    if is_comm:
        ax.set_yscale('log')
        for text, nbytes, color in COMM_REFERENCE_LINES:
            y_line = nbytes  # bytes, matching plot_series
            ax.axhline(y_line, linestyle='--', color=color, linewidth=1.5)
            # x in axes coords, y in data coords: left end of the line, just
            # above it (the data sits high on the left, so the bottom is clear)
            ax.annotate(text, xy=(0.02, y_line), xycoords=('axes fraction', 'data'),
                        xytext=(0, 2), textcoords='offset points',
                        color=color, fontsize=11, ha='left', va='bottom')

    x = df['num_buckets'].to_numpy()
    ax.set_xscale('log')
    lo = int(np.floor(np.log10(x.min())))
    hi = int(np.ceil(np.log10(x.max())))
    exps = range(lo, hi + 1, 2)  # every other power of 10
    ax.set_xticks([10 ** e for e in exps])
    ax.set_xticklabels([f'$10^{{{e}}}$' for e in exps])
    ax.xaxis.set_minor_locator(mtick.NullLocator())

    ax.set_box_aspect(1)
    ax.set_title(title)
    ax.set_xlabel('number of buckets')
    if 'cpu_time' in series[0][0]:
        ax.set_ylabel('time (s)')
    elif is_comm:
        ax.set_ylabel('size (bytes)')
    else:
        ax.set_ylabel('size (MB)')
    if len(series) > 1:
        ax.legend(fontsize=11)


def make_plots(df):
    os.makedirs(GRAPH_DIR, exist_ok=True)

    fig, axes = plt.subplots(nrows=1, ncols=len(PLOTS), figsize=(4 * len(PLOTS), 4))
    for ax, (name, title, series) in zip(axes, PLOTS):
        plot_panel(ax, df, title, series)

        single_fig, single_ax = plt.subplots(figsize=(5, 4))
        plot_panel(single_ax, df, title, series)
        single_fig.savefig(os.path.join(GRAPH_DIR, f'{name}.png'), dpi=300, bbox_inches='tight')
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
