import os
import pandas as pd
import matplotlib.pyplot as plt
import matplotlib.ticker as mtick

plt.close("all")

plt.rcParams.update({'font.size': 14})

# Fixed color + linestyle per algorithm so each one is identifiable the same
# way on every chart, and any two of them stay maximally distinguishable even
# though there are more series (15) than a single hue channel can safely carry
# (~8). Colors are spread across the OKLCH hue circle at two lightness tiers
# (max-contrast search against a white background); linestyle is the secondary
# encoding so identity never depends on color alone.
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

# Short labels used in the legend so long/verbose algorithm names don't
# dominate the plot; algorithms whose name is already an acronym are just
# upper-cased.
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

# metrics shown in various figures
measured_metrics = ['source_time', 'source_max_heap', 'target_time', 'target_max_heap', 'comm_cost']
summary_metrics = ['source_time', 'target_time']

#---------------------------------------------------------

show_legend_in_individual_figures = False
show_variance_bars = True
table_folders = 'log_tables'

# datasets to graph; empty list for all
selected = ['nyctaxi', ]

#----------------------------------------------------------

def plot_metric(ax, df, metric, var_df=None, show_variance=show_variance_bars):
    x_col = df.columns[0]
    for algo in df.columns[1:]:
        yerr = None
        if show_variance and var_df is not None and algo in var_df.columns:
            std = var_df[algo] ** 0.5
            coeff_of_var = std / df[algo]
            # only draw error bars where the variance is large enough (>5% CV)
            # to matter; the plotted line itself is always the mean.
            yerr = std.where(coeff_of_var > 0.05)
        ax.errorbar(
            df[x_col], df[algo], yerr=yerr, label=ALGO_ABBREV.get(algo, algo),
            color=COLOR_BY_ALGO.get(algo), linestyle=LINESTYLE_BY_ALGO.get(algo, '-'),
            capsize=3, elinewidth=1, capthick=1,
        )

    if x_col == 'error rate (%)':
        ax.set_xscale('log')
        if metric in ('source_time', 'target_time'):
            ax.set_yscale('log')
            ax.yaxis.set_major_formatter(mtick.ScalarFormatter())
            ax.yaxis.set_minor_locator(mtick.LogLocator(base=10, subs=(2, 3, 5, 7)))
            ax.yaxis.set_minor_formatter(mtick.ScalarFormatter())
        ax.xaxis.set_major_formatter(mtick.LogFormatterMathtext(base=10))
        ax.xaxis.set_major_locator(mtick.LogLocator(base=10, numticks=15))
        x_col = 'error rate'
    else:
        ax.xaxis.set_major_locator(mtick.MaxNLocator(nbins=6))
        ax.xaxis.set_major_formatter(mtick.FuncFormatter(lambda val, pos: f'{val / 1e8:g}'))
        x_col = 'num of rows (1e8)'
        if metric in ('source_max_heap', 'target_max_heap'):
            ax.yaxis.set_major_formatter(mtick.FuncFormatter(lambda val, pos: f'{val / 1e3:g}'))


    ax.set_box_aspect(1)
    ax.set_title(metric.replace('_', ' ').title())
    ax.set_xlabel(x_col)
    ax.set_ylabel('time (s)' if 'time' in metric else 'size (GB)')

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

            fig, axes = plt.subplots(nrows=1, ncols=5, figsize=(20, 4))
            dfs = {}
            var_dfs = {}

            for i, metric in enumerate(measured_metrics):
                # print(metric)
                df = pd.read_csv(f'{file_location}/{metric}.dat', sep='\t')
                dfs[metric] = df

                var_path = f'{file_location}/{metric}_variance.dat'
                var_df = pd.read_csv(var_path, sep='\t') if os.path.isfile(var_path) else None
                var_dfs[metric] = var_df

                plot_metric(axes[i], df, metric, var_df)

                # also save this metric as its own standalone figure
                single_fig, single_ax = plt.subplots(figsize=(5, 4))
                plot_metric(single_ax, df, metric, var_df)
                if show_legend_in_individual_figures:
                    handles, labels = single_ax.get_legend_handles_labels()
                    single_fig.legend(handles, labels, loc='center left', bbox_to_anchor=(1.0, 0.5))
                single_fig.savefig(f'{out_dir}/{metric}.png', dpi=300, bbox_inches='tight')
                plt.close(single_fig)

            handles, labels = axes[0].get_legend_handles_labels()
            fig.legend(handles, labels, loc='lower center', bbox_to_anchor=(0.5, 0.85), ncol=len(labels))
            fig.subplots_adjust(top=0.82, wspace=0.5)

            plt.savefig(f'{out_dir}/all.png', dpi=300, bbox_inches='tight')
            plt.close(fig)

            # also save a summary figure with just source/target time and comm cost
            summary_fig, summary_axes = plt.subplots(nrows=1, ncols=len(summary_metrics), figsize=(4 * len(summary_metrics), 4))
            for ax, metric in zip(summary_axes, summary_metrics):
                plot_metric(ax, dfs[metric], metric, var_dfs[metric])

            handles, labels = summary_axes[0].get_legend_handles_labels()
            # summary_fig.legend(handles, labels, loc='center left', bbox_to_anchor=(-0.2, 0.5))
            summary_fig.subplots_adjust(left=0.18, wspace=0.4)

            summary_fig.savefig(f'{out_dir}/summary.png', dpi=300, bbox_inches='tight')
            plt.close(summary_fig)
