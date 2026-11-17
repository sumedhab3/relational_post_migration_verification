import os
import re
import pandas as pd

# Summarizes the repeated runs of one scenario dataset.
# Writes three tables to log_tables/scenarios/<dataset_name>/:
#   runs.dat     every log, one row each (nothing dropped)
#   methods.dat  every method: means/std over its runs + whether it passes the gate (nothing dropped)
#   ranked.dat   only the methods that pass the gate, best first
# Correctness comes from the integer TP/FP/FN lines, not the printed Recall %
# (rounded to one decimal, so a single miss can still print as 100.0%).

#---------------------------------------------------------------------

dir_path = './logs'               # where bench wrote its logs
dataset_name = 'O_vs_O_R_scnB'    # "name" of the dataset in the config
metric = 'cpu'                    # 'cpu' ranks by t_S + t_T, 'bytes' by total bytes
min_mean_recall = 1.0             # gate: mean recall over the runs
max_fp = 0                        # gate: most false positives allowed in any run (None = no limit)
expected_runs = 4

# log folder of every method list_datasets.sh runs, so a method that crashed (no logs) still gets a row
all_methods = ['aggregate', 'checksum', 'iblt', 'bloom', 'riblt', 'xor', 'row_level_hashing', 'merkle_tree',
               'mbt', 'mbt_rlh', 'hash_table', 'rbsr', 'certainsync_ols']

#---------------------------------------------------------------------

def read_log(path):
    with open(path) as f:
        text = f.read()
    first_line = re.match(r'Dataset: (\S+)', text)
    if not first_line or first_line.group(1) != dataset_name:
        return None

    number = lambda label: int(re.search(label + r'\s*:\s*(\d+)', text).group(1))
    cpu = re.findall(r'CPU time\s*:\s*([\d.e+-]+) ms', text)   # source, then verifier
    heap = re.findall(r'Heap growth\s*:\s*(\d+) B', text)
    tp, fp, fn = number('True positives'), number('False positives'), number('False negatives')
    return {
        't_S (s)': float(cpu[0]) / 1000,
        't_T (s)': float(cpu[1]) / 1000,
        't_S+t_T (s)': (float(cpu[0]) + float(cpu[1])) / 1000,
        'bytes': number('Total bytes'),
        'rounds': number('Rounds'),
        'TP': tp, 'FP': fp, 'FN': fn,
        'recall': tp / (tp + fn) if tp + fn else 1.0,
        'heap_S (MB)': int(heap[0]) / 1e6,
        'heap_T (MB)': int(heap[1]) / 1e6,
    }

rows = []
for method in sorted(os.listdir(dir_path)):
    if not os.path.isdir(f'{dir_path}/{method}'):
        continue
    for run in sorted(os.listdir(f'{dir_path}/{method}')):
        for file in sorted(os.listdir(f'{dir_path}/{method}/{run}')):
            stats = read_log(f'{dir_path}/{method}/{run}/{file}')
            if stats is not None:
                rows.append({'method': method, 'file': file, **stats})

runs = pd.DataFrame(rows)
g = runs.groupby('method')

methods = pd.DataFrame({
    'runs': g.size(),
    'recall': g['recall'].mean(),
    'FP (max)': g['FP'].max(),
    'FN (max)': g['FN'].max(),
    'bytes': g['bytes'].mean(),
    'bytes (min)': g['bytes'].min(),
    'bytes (max)': g['bytes'].max(),
    'rounds': g['rounds'].mean(),
    't_S (s)': g['t_S (s)'].mean(),
    't_S sd': g['t_S (s)'].std().fillna(0),
    't_T (s)': g['t_T (s)'].mean(),
    't_T sd': g['t_T (s)'].std().fillna(0),
    't_S+t_T (s)': g['t_S+t_T (s)'].mean(),
    't_S+t_T sd': g['t_S+t_T (s)'].std().fillna(0),
    'heap_S (MB)': g['heap_S (MB)'].mean(),
    'heap_T (MB)': g['heap_T (MB)'].mean(),
})
methods = methods.reindex(sorted(set(methods.index) | set(all_methods)))
methods['runs'] = methods['runs'].fillna(0).astype(int)
for col in ['FP (max)', 'FN (max)', 'bytes (min)', 'bytes (max)']:
    methods[col] = methods[col].astype('Int64')   # whole numbers, empty for methods with no logs

def gate_failures(m):
    if m['runs'] == 0:
        return 'no logs (crashed? check the list_datasets.sh output for FAILED)'
    reasons = []
    if m['runs'] < expected_runs:
        reasons.append(f"only {m['runs']}/{expected_runs} runs")
    if m['recall'] < min_mean_recall:
        reasons.append(f"recall {m['recall']:.4f} < {min_mean_recall}")
    if max_fp is not None and m['FP (max)'] > max_fp:
        reasons.append(f"FP {int(m['FP (max)'])} > {max_fp}")
    return '; '.join(reasons)

methods['gate failures'] = methods.apply(gate_failures, axis=1)
methods['passes'] = methods['gate failures'] == ''

sort_col = 'bytes' if metric == 'bytes' else 't_S+t_T (s)'
ranked = methods[methods['passes']].sort_values(sort_col)

out_dir = f'log_tables/scenarios/{dataset_name}'
os.makedirs(out_dir, exist_ok=True)
runs.to_csv(f'{out_dir}/runs.dat', sep='\t', index=False)
methods.to_csv(f'{out_dir}/methods.dat', sep='\t')
ranked.to_csv(f'{out_dir}/ranked.dat', sep='\t')

# TP + FN is the harness's ground truth, the same for every method if all logs are from the same tables
print(f'{dataset_name}: {len(runs)} logs, true d (TP + FN) = {sorted(set(runs["TP"] + runs["FN"]))}')
pd.set_option('display.width', 250)
pd.set_option('display.max_columns', None)
shown = ['runs', 'recall', 'FP (max)', 'FN (max)', 'bytes', 'rounds', 't_S+t_T (s)', 't_S+t_T sd', 'gate failures']
print('\nall methods:')
print(methods[shown].round(4).to_string())
print(f'\npass the gate, ranked by {sort_col}:')
print(ranked[shown[:-1]].round(4).to_string())
print(f'\nwrote {out_dir}/runs.dat, methods.dat, ranked.dat')
