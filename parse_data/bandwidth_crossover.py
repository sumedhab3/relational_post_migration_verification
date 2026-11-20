import os
import numpy as np
import pandas as pd
import matplotlib.pyplot as plt
import matplotlib.ticker as mtick

plt.close("all")

plt.rcParams.update({'font.size': 14})

# Same color / linestyle / label scheme as graph_results.py so each algorithm
# looks identical across every figure.
ALGORITHMS = [
    'aggregate', 'bloom', 'certainsync_ols', 'checksum', 'hash_table', 'iblt',
    'mbt', 'mbt_rlh', 'merkle_tree', 'pbs', 'pinsketch', 'psr', 'rbsr', 'riblt',
    'row_level_hashing', 'xor',
]
PALETTE = [
    '#59894f', '#9b5dd5', '#009bd0', '#575300', '#00a677', '#00a243',
    '#322fd5', '#d74e00', '#478a00', '#008075', '#7064a7', '#ad2290',
    '#004bcb', '#7a3061', '#8d443d', "#4b4b4b"
]
LINESTYLES = ['-', '--', '-.', ':']
COLOR_BY_ALGO = dict(zip(ALGORITHMS, PALETTE))
LINESTYLE_BY_ALGO = {algo: LINESTYLES[i % len(LINESTYLES)] for i, algo in enumerate(ALGORITHMS)}

ALGO_ABBREV = {
    'aggregate': 'AGG',
    'bloom': 'BLOOM',
    'certainsync_ols': 'CS-OLS',
    'checksum': 'DIG',
    'hash_table': 'HT',
    'iblt': 'IBLT',
    'mbt': 'MBT',
    'mbt_rlh': 'MBT + RLH',
    'merkle_tree': 'MERKLE',
    'pbs': 'PBS',
    'pinsketch': 'PS',
    'psr': 'PSR',
    'rbsr': 'RBSR',
    'riblt': 'RIBLT',
    'row_level_hashing': 'RLH',
    'xor': 'XOR',
}

#---------------------------------------------------------

table_folders = 'log_tables'

# bandwidth range (bits per second) searched for crossovers. Each panel's x
# axis is then trimmed to span only the crossovers found in it, padded by
# crossover_padding on each side (multiplicative, since the axis is log).
# Falls back to the full search range if a panel has no crossovers.
bandwidth_min_bps = 1e6     # 1 Mbps
bandwidth_max_bps = 1e11    # 100 Gbps
bandwidth_points = 400
crossover_padding = 2

round_cost = 12 # time cost per round (ms), same as graph_results.py

# datasets to graph; empty list for all
selected = ['lineitem1', ]

# rows of each table (error rate / num of rows) to plot, one panel each in a
# single image; empty list for all
selected_x = [1e-6, 0.01]

# fixed x axis range (bps) and y axis range (s) for specific rows, overriding
# the automatic ranges; {row value: (min, max)}. Each fixed range is widened
# by fixed_lim_padding on both ends (multiplicative, since the axes are log).
panel_xlim = {0.01: (1e7, 1e9)}
panel_ylim = {0.01: (100, 500)}
fixed_lim_padding = 1.15

# algorithms to include; empty list for all
selected_algos = ['row_level_hashing', 'hash_table', 'mbt', 'xor', 'bloom', 'riblt', 'iblt']

# error rates for which the RLH / RIBLT intersection bandwidth is printed
rlh_riblt_rates = [1e-6, 1e-5, 1e-4, 1e-2, 1e-1, 3e-1]

#----------------------------------------------------------

BW_UNITS = [(1e9, 'Gbps'), (1e6, 'Mbps'), (1e3, 'Kbps'), (1, 'bps')]


def format_bandwidth(bps):
    scale, unit = next(u for u in BW_UNITS if bps >= u[0])
    return f'{bps / scale:g} {unit}'


def format_x_value(x_col, x_val):
    if x_col == 'error rate (%)':
        return f'Error Rate {x_val:g}'
    return f'{x_val / 1e8:g}e8 rows'


def total_time(source_t, target_t, comm_mb, rounds, bandwidth_bps):
    # same formula as the total time figure in graph_results.py:
    # source_time + target_time + comm_cost_bits / B + rounds * round_cost
    comm_bits = comm_mb * 1e6 * 8
    return source_t + target_t + comm_bits / bandwidth_bps + rounds * round_cost / 1000


def find_crossovers(bandwidths, times_by_algo):
    """Return [(bandwidth, previous_best, new_best)] where the fastest algorithm changes."""
    algos = list(times_by_algo.keys())
    stacked = np.vstack([times_by_algo[a] for a in algos])
    best = np.argmin(stacked, axis=0)
    changes = []
    for i in range(1, len(best)):
        if best[i] != best[i - 1]:
            changes.append((bandwidths[i], algos[best[i - 1]], algos[best[i]]))
    return algos[best[0]], changes


def pairwise_crossings(bandwidths, times_by_algo):
    """Return the bandwidths at which any two algorithms' curves cross."""
    algos = list(times_by_algo.keys())
    crossings = []
    for i, a in enumerate(algos):
        for b in algos[i + 1:]:
            sign = np.sign(times_by_algo[a] - times_by_algo[b])
            for k in np.where(np.diff(sign) != 0)[0]:
                crossings.append(np.sqrt(bandwidths[k] * bandwidths[k + 1]))
    return crossings


def intersection_bandwidth(p1, p2):
    """Exact bandwidth (bps) where two algorithms' total_time curves meet, or None.

    total_time = fixed + comm_bits / B, so fixed1 + c1/B = fixed2 + c2/B
    gives B = (c1 - c2) / (fixed2 - fixed1).
    """
    def split(source_t, target_t, comm_mb, rounds):
        return source_t + target_t + rounds * round_cost / 1000, comm_mb * 1e6 * 8
    f1, c1 = split(*p1)
    f2, c2 = split(*p2)
    if f1 == f2:
        return None
    bw = (c1 - c2) / (f2 - f1)
    return bw if bw > 0 else None


def label_minor_ticks_if_narrow(axis, lo, hi):
    # when an axis spans little more than a decade, few or no decade ticks
    # fall inside (and matplotlib's fallback spacing is uneven), so place
    # labeled ticks at 1x, 1.5x, 2x, 3x, 5x and 7x of each decade instead
    axis.set_minor_formatter(mtick.NullFormatter())
    # (also applies when fewer than two decade ticks fall inside; for those
    # wider spans only 1x, 2x and 5x are labeled so the labels don't collide)
    decade_ticks = [10 ** k for k in range(int(np.ceil(np.log10(lo))), int(np.floor(np.log10(hi))) + 1)]
    if hi / lo < 30 or len(decade_ticks) < 2:
        ticks = [m * 10 ** k for k in range(int(np.floor(np.log10(lo))), int(np.ceil(np.log10(hi))) + 1)
                 for m in ((1, 1.5, 2, 3, 5, 7) if hi / lo < 30 else (1, 2, 5))]
        axis.set_major_locator(mtick.FixedLocator([t for t in ticks if lo <= t <= hi]))


def plot_crossover(ax, bandwidths, times_by_algo):
    for algo, times in times_by_algo.items():
        ax.plot(
            bandwidths, times, label=ALGO_ABBREV.get(algo, algo),
            color=COLOR_BY_ALGO.get(algo), linestyle=LINESTYLE_BY_ALGO.get(algo, '-'),
        )

    ax.set_xscale('log')
    ax.set_yscale('log')
    ax.xaxis.set_major_locator(mtick.LogLocator(base=10, numticks=15))
    ax.xaxis.set_major_formatter(mtick.FuncFormatter(lambda val, pos: format_bandwidth(val).replace(' ', '').replace('bps', '')))
    ax.xaxis.set_minor_locator(mtick.LogLocator(base=10, subs=range(2, 10), numticks=15))
    ax.set_xlim(bandwidths[0], bandwidths[-1])
    label_minor_ticks_if_narrow(ax.xaxis, bandwidths[0], bandwidths[-1])
    ax.yaxis.set_major_locator(mtick.LogLocator(base=10, numticks=15))
    ax.yaxis.set_major_formatter(mtick.FuncFormatter(lambda val, pos: f'{val:,g}'))
    ax.yaxis.set_minor_locator(mtick.LogLocator(base=10, subs=range(2, 10), numticks=15))
    all_times = np.concatenate(list(times_by_algo.values()))
    label_minor_ticks_if_narrow(ax.yaxis, all_times.min(), all_times.max())

    ax.set_box_aspect(1)
    ax.set_xlabel('Network Bandwidth (BPS)')
    ax.set_ylabel('Time (s)')


bandwidths = np.logspace(np.log10(bandwidth_min_bps), np.log10(bandwidth_max_bps), bandwidth_points)

datasets = [name for name in os.listdir(table_folders) if os.path.isdir(os.path.join(table_folders, name))]

for dataset in datasets:
    if dataset not in selected and len(selected) != 0:
        continue

    print(dataset)

    error_type = [name for name in os.listdir(f'{table_folders}/{dataset}') if os.path.isdir(os.path.join(f'{table_folders}/{dataset}', name))]
    for run in error_type:
        distributions = [name for name in os.listdir(f'{table_folders}/{dataset}/{run}') if os.path.isdir(os.path.join(f'{table_folders}/{dataset}/{run}', name))]
        for dist in distributions:
            file_location = f'{table_folders}/{dataset}/{run}/{dist}'

            out_dir = f'graphs/{dataset}_{run}_{dist}'
            os.makedirs(out_dir, exist_ok=True)

            source_df = pd.read_csv(f'{file_location}/source_time.dat', sep='\t')
            target_df = pd.read_csv(f'{file_location}/target_time.dat', sep='\t')
            comm_df = pd.read_csv(f'{file_location}/comm_cost.dat', sep='\t')
            rounds_df = pd.read_csv(f'{file_location}/rounds.dat', sep='\t')

            x_col = source_df.columns[0]

            # RLH / RIBLT intersection for each error rate in rlh_riblt_rates,
            # independent of selected_x / selected_algos
            if 'row_level_hashing' in source_df.columns and 'riblt' in source_df.columns:
                print(f'  {run}/{dist} RLH/RIBLT intersections:')
                for rate in rlh_riblt_rates:
                    matches = np.where(np.isclose(source_df[x_col], rate))[0]
                    if len(matches) == 0:
                        print(f'    {format_x_value(x_col, rate)}: no data')
                        continue
                    r = matches[0]
                    p_rlh, p_riblt = [(source_df[a].iloc[r], target_df[a].iloc[r],
                                       comm_df[a].iloc[r], rounds_df[a].iloc[r])
                                      for a in ('row_level_hashing', 'riblt')]
                    if pd.isna(list(p_rlh) + list(p_riblt)).any():
                        print(f'    {format_x_value(x_col, rate)}: missing data')
                        continue
                    bw = intersection_bandwidth(p_rlh, p_riblt)
                    if bw is None:
                        print(f'    {format_x_value(x_col, rate)}: no intersection')
                    else:
                        print(f'    {format_x_value(x_col, rate)}: {bw / 1e6:,.4g} Mbps')

            algos =[a for a in source_df.columns[1:] if not selected_algos or a in selected_algos]

            # rows of the table (error rate / row count) to plot, one panel each
            rows = [row for row in range(len(source_df))
                    if not selected_x or np.isclose(source_df[x_col].iloc[row], selected_x).any()]
            if not rows:
                continue

            fig, axes = plt.subplots(nrows=1, ncols=len(rows), figsize=(5 * len(rows), 4), squeeze=False)
            axes = axes[0]

            for ax, row in zip(axes, rows):
                x_val = source_df[x_col].iloc[row]

                params = {}
                for algo in algos:
                    p = (source_df[algo].iloc[row], target_df[algo].iloc[row],
                         comm_df[algo].iloc[row], rounds_df[algo].iloc[row])
                    if not pd.isna(list(p)).any():
                        params[algo] = p

                if not params:
                    continue

                times_by_algo = {algo: total_time(*p, bandwidths) for algo, p in params.items()}

                # trim the x axis to the span of the crossovers in this panel
                crossings = pairwise_crossings(bandwidths, times_by_algo)
                if crossings:
                    lo = max(min(crossings) / crossover_padding, bandwidth_min_bps)
                    hi = min(max(crossings) * crossover_padding, bandwidth_max_bps)
                else:
                    lo, hi = bandwidths[0], bandwidths[-1]

                # if the RLH / RIBLT intersection falls outside that window,
                # recenter the window on it (keeping the same log width so
                # the x scale matches the other panels) so its line is visible
                rlh_riblt_bw = None
                if 'row_level_hashing' in params and 'riblt' in params:
                    rlh_riblt_bw = intersection_bandwidth(params['row_level_hashing'], params['riblt'])
                fixed_xlim = next((v for k, v in panel_xlim.items() if np.isclose(k, x_val)), None)
                if fixed_xlim is not None:
                    lo, hi = fixed_xlim[0] / fixed_lim_padding, fixed_xlim[1] * fixed_lim_padding
                elif rlh_riblt_bw is not None and not lo <= rlh_riblt_bw <= hi:
                    half_width = np.sqrt(hi / lo)
                    lo, hi = rlh_riblt_bw / half_width, rlh_riblt_bw * half_width
                panel_bw = np.logspace(np.log10(lo), np.log10(hi), bandwidth_points)
                print(f'  {format_x_value(x_col, x_val)}: x axis {format_bandwidth(panel_bw[0])} - {format_bandwidth(panel_bw[-1])}')
                panel_times = {algo: total_time(*p, panel_bw) for algo, p in params.items()}

                first_best, changes = find_crossovers(bandwidths, times_by_algo)
                print(f'  {run}/{dist} {format_x_value(x_col, x_val)}: '
                      f'fastest at {format_bandwidth(bandwidths[0])} = {ALGO_ABBREV.get(first_best, first_best)}')
                for bw, prev, new in changes:
                    print(f'    ~{format_bandwidth(bw)}: {ALGO_ABBREV.get(prev, prev)} -> {ALGO_ABBREV.get(new, new)}')

                plot_crossover(ax, panel_bw, panel_times)

                fixed_ylim = next((v for k, v in panel_ylim.items() if np.isclose(k, x_val)), None)
                if fixed_ylim is not None:
                    y_lo, y_hi = fixed_ylim[0] / fixed_lim_padding, fixed_ylim[1] * fixed_lim_padding
                    ax.set_ylim(y_lo, y_hi)
                    label_minor_ticks_if_narrow(ax.yaxis, y_lo, y_hi)

                # vertical line where RLH and RIBLT intersect, labeled in Mbps
                if 'row_level_hashing' in params and 'riblt' in params:
                    bw = rlh_riblt_bw
                    if bw is None:
                        print('    RLH and RIBLT do not intersect')
                    elif not panel_bw[0] <= bw <= panel_bw[-1]:
                        print(f'    RLH/RIBLT intersect at {bw / 1e6:,.4g} Mbps (outside x axis, not drawn)')
                    else:
                        print(f'    RLH/RIBLT intersect at {bw / 1e6:,.4g} Mbps')
                        ax.axvline(bw, color='black', linestyle='--', linewidth=1, zorder=0)
                        ax.annotate(f'{bw / 1e6:,.4g} Mbps', xy=(bw, 1), xycoords=('data', 'axes fraction'),
                                    xytext=(4, -4), textcoords='offset points',
                                    ha='left', va='top', rotation=90, fontsize=10)

                ax.set_title(f'{format_x_value(x_col, x_val)}', fontsize=12)

            handles, labels = axes[0].get_legend_handles_labels()
            fig.legend(handles, labels, loc='center left', bbox_to_anchor=(0.9, 0.5), fontsize=10)
            fig.subplots_adjust(wspace=0.4)
            fig.savefig(f'{out_dir}/bandwidth_crossover.png', dpi=300, bbox_inches='tight')
            plt.close(fig)
