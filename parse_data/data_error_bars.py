import os
import pandas as pd
import matplotlib.pyplot as plt
import numpy as np

plt.close("all")

plt.rcParams.update({'font.size': 18})

# -------------------------------------------------------

file_path = './log_tables/IMDB_titleratings'
out_dir = 'graphs/IMDB_titleratings_error_bars'
ERROR_LEVEL = 0.01

# -------------------------------------------------------

data_errors = ['badcase', 'trunc', 'wrongval', 'colshift']
DATA_ERROR_ABBREV = {'badcase': 'BCE', 'trunc': 'VT', 'wrongval': 'OVE', 'colshift': 'AGVD'}

# Same identity mapping (color per algorithm) used elsewhere in this repo, so
# these algorithms read the same way across all charts.
ALGORITHMS = ['aggregate', 'xor', 'row_level_hashing']
ALGO_ABBREV = {'aggregate': 'AGG', 'xor': 'XOR', 'row_level_hashing': 'RLH'}
COLOR_BY_ALGO = {
    'aggregate': '#59894f',
    'xor': '#7a3061',
    'row_level_hashing': '#004bcb',
}

measured_metrics = ['source_time', 'target_time']
metric_ylabel = {'source_time': 'time (s)', 'target_time': 'time (s)'}

os.makedirs(out_dir, exist_ok=True)


def plot_metric(ax, metric):
    # values[algo] = list of one value per data_error (aligned with data_errors)
    values = {algo: [] for algo in ALGORITHMS}

    for error in data_errors:
        df = pd.read_csv(f'{file_path}/{error}/random/{metric}.dat', sep='\t')
        row = df.loc[np.isclose(df['error rate (%)'], ERROR_LEVEL)]
        for algo in ALGORITHMS:
            values[algo].append(row[algo].values[0])

    n_groups = len(data_errors)
    n_bars = len(ALGORITHMS)
    bar_width = 0.8 / n_bars
    group_centers = np.arange(n_groups)

    for i, algo in enumerate(ALGORITHMS):
        offset = (i - (n_bars - 1) / 2) * bar_width
        ax.bar(
            group_centers + offset, values[algo], width=bar_width,
            color=COLOR_BY_ALGO[algo], edgecolor='black', linewidth=0.6,
            label=ALGO_ABBREV[algo],
        )

    ax.set_xticks(group_centers)
    ax.set_xticklabels([DATA_ERROR_ABBREV[error] for error in data_errors])
    ax.set_xlabel('data error')
    ax.set_ylabel(metric_ylabel[metric])
    ax.set_title(metric.replace('_', ' ').title())
    ax.set_box_aspect(1)


fig, axes = plt.subplots(nrows=1, ncols=2, figsize=(9, 4))

for ax, metric in zip(axes, measured_metrics):
    plot_metric(ax, metric)

# fig.suptitle(f'error rate = {ERROR_LEVEL}', y=1.15)

handles, labels = axes[0].get_legend_handles_labels()
fig.legend(handles, labels, loc='center left', bbox_to_anchor=(0.91, 0.5))
fig.subplots_adjust(wspace=0.2)

fig.savefig(f'{out_dir}/source_target_time.png', dpi=300, bbox_inches='tight')
plt.close(fig)

print(f'saved chart to {out_dir}/source_target_time.png')
