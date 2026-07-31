import os
import numpy as np
import pandas as pd
import matplotlib.pyplot as plt

# ---------------------------------------------------------------------------

x_val_source_path = 'log_tables/line_item/trunc/random'
y_val_source_path = 'log_tables/line_item/trunc/clustered'
table_name = 'TPCH-LI'

# ---------------------------------------------------------------------------

X_VAL_LABEL = 'random distribution'
Y_VAL_LABEL = 'clustered distribution'

# Same five metric files present under every distribution folder.
METRICS = ['source_time', 'source_max_heap', 'target_time', 'target_max_heap', 'comm_cost']
METRIC_COLORS = {
    'source_time': '#59894f',
    'source_max_heap': '#9b5dd5',
    'target_time': '#009bd0',
    'target_max_heap': '#d74e00',
    'comm_cost': '#004bcb',
}

plt.close('all')
plt.rcParams.update({'font.size': 17})

fig, ax = plt.subplots(figsize=(5, 4))

all_vals, all_x, all_y = [], [], []
for metric in METRICS:
    df_x = pd.read_csv(f'{x_val_source_path}/{metric}.dat', sep='\t')
    df_y = pd.read_csv(f'{y_val_source_path}/{metric}.dat', sep='\t')

    # Align rows by error rate and columns by algorithm name so each x/y pair is a
    # true correspondence, rather than assuming both files share row/column order.
    error_col = df_x.columns[0]
    algos = [c for c in df_x.columns[1:] if c in df_y.columns[1:]]
    merged = df_x.merge(df_y, on=error_col, suffixes=('_x', '_y'))

    x_vals = merged[[f'{a}_x' for a in algos]].to_numpy().flatten()
    y_vals = merged[[f'{a}_y' for a in algos]].to_numpy().flatten()
    all_vals.extend(x_vals)
    all_vals.extend(y_vals)
    all_x.extend(x_vals)
    all_y.extend(y_vals)

    ax.scatter(x_vals, y_vals, s=20, alpha=0.7, color=METRIC_COLORS[metric], label=metric.replace('_', ' '))

# y = x parity reference line
lo, hi = min(all_vals), max(all_vals)
ax.plot([lo, hi], [lo, hi], color='gray', linestyle='--', linewidth=1, zorder=0)

# Max relative difference between paired (x, y) datapoints, excluding pairs where
# either value is zero (relative difference is undefined/meaningless there).
all_x, all_y = np.array(all_x), np.array(all_y)
nonzero = (all_x != 0) & (all_y != 0)
nz_x, nz_y = all_x[nonzero], all_y[nonzero]
rel_diff = np.abs(nz_x - nz_y) / np.maximum(np.abs(nz_x), np.abs(nz_y))
max_idx = rel_diff.argmax()
print(f'Max relative difference: {rel_diff[max_idx]:.4%} (x={nz_x[max_idx]}, y={nz_y[max_idx]})')
print(f'Average mean relative difference: {rel_diff.mean():.4%}')

ax.set_xscale('symlog')
ax.set_yscale('symlog')
ax.set_box_aspect(1)
ax.set_xlabel(X_VAL_LABEL)
ax.set_ylabel(Y_VAL_LABEL)
ax.set_title(f'Parity Scatter of {table_name}')
ax.legend(loc='lower right', fontsize=10)

out_name = f"{x_val_source_path.replace('/', '_')}__vs__{y_val_source_path.replace('/', '_')}.png"
os.makedirs('graphs/parity_scatter', exist_ok=True)
fig.savefig(f'graphs/parity_scatter/{out_name}', dpi=300, bbox_inches='tight')
plt.close(fig)
