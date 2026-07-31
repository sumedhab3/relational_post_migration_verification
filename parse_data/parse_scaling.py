import os
import re
import numpy as np
import pandas as pd

def sizeToIndex(sizeString):
    match = re.fullmatch(r'size([0-5])', sizeString)
    if match:
        return int(match.group(1)) + 1
    return 0

SOURCE_TIME = 0
SOURCE_MAX_HEAP = 1
TARGET_TIME = 3
TARGET_MAX_HEAP = 4
COMM_COST = 7

# ----------------------------------------------------------------

dir_paths = [
    ['./log_archive/scaling/tpch_LI_scaling_1', 6_001_215],
    ['./log_archive/scaling/tpch_LI_scaling_10', 59_986_052],
    ['./log_archive/scaling/tpch_LI_scaling_25', 149_996_355]
]
dataset = 'line_item'
errorType = 'wrongval'
parse_var = True

# ----------------------------------------------------------------

rowScales = []
# assume all logs have same methods; some redundent method getting
for dir_path, rowNum in dir_paths:

    method_type = [name for name in os.listdir(dir_path) if os.path.isdir(os.path.join(dir_path, name))]

    method_type.sort()

    # five dictionaries for source time, source max mem, target time, target max mem, comm cost
    data = [dict(), dict(), dict(), dict(), dict()]
    # same shape, but holds the variance (across repeated log files within a run) of each value
    data_var = [dict(), dict(), dict(), dict(), dict()] if parse_var else None

    for dicts in data + (data_var if parse_var else []):
        for method in method_type:
            # no errors + all scales
            dicts[method] = [None] * len(dir_paths)

    rowScales.append(rowNum)

for j, packed in enumerate(dir_paths):
    dir_path, _ = packed
    
    for method in method_type:
        run_name = [name for name in os.listdir(f'{dir_path}/{method}') if os.path.isdir(os.path.join(f'{dir_path}/{method}', name))]

        for run in run_name:
            filepath = f'{dir_path}/{method}/{run}'
            files = [name for name in os.listdir(filepath)]

            file_stats = []  # one row of 8 stats per log file in this run

            for file in files:

                with open(f'{filepath}/{file}') as f:
                    head = [next(f) for _ in range(15)]

                head = ''.join(head)
                stats = re.findall(r'(?<=: )\d+\.?\d*(?:[eE][+-]?\d+)?', head)
                # print(f"{last_three}: {stats}")

                file_stats.append([float(stat) for stat in stats])

            file_stats = np.array(file_stats)
            run_stats = file_stats.mean(axis=0)
            if parse_var:
                # sample variance across the repeated log files; ddof=1 needs at least 2 files
                run_var = file_stats.var(axis=0, ddof=1 if len(file_stats) > 1 else 0)

            for i, metric in enumerate([SOURCE_TIME, SOURCE_MAX_HEAP, TARGET_TIME, TARGET_MAX_HEAP, COMM_COST]):
                data[i][method][j] = run_stats[metric]
                if parse_var:
                    data_var[i][method][j] = run_var[metric]

measured_metrics = ['source_time', 'source_max_heap', 'target_time', 'target_max_heap', 'comm_cost']

max_cov = float('-inf')
max_cov_source = None  # (metric, method, num_rows) where the max CoV was seen

for i, metric in enumerate(measured_metrics):
    df = pd.DataFrame.from_dict(data[i])
    if parse_var:
        df_var = pd.DataFrame.from_dict(data_var[i])

    if i == 0 or i == 2: # ms to s
        df = df.apply(lambda x: x/1000)
        if parse_var:
            df_var = df_var.apply(lambda x: x/1000**2) # Var(cX) = c^2 Var(X)
    else: # B to mB
        df = df.apply(lambda x: x/1000000)
        if parse_var:
            df_var = df_var.apply(lambda x: x/1000000**2)

    if parse_var:
        # coefficient of variation: std / mean, as a percentage (scale-invariant, so the
        # unit conversion above doesn't actually affect this, but df/df_var must match units to divide).
        # kept only for the max-CoV tracking below; the files themselves get the actual variance (df_var).
        df_cov = (df_var.pow(0.5) / df) * 100

        col_max = df_cov.max()  # per-method (column) max across row scales
        if col_max.max() > max_cov:
            max_cov = col_max.max()
            method = col_max.idxmax()
            row_idx = df_cov[method].idxmax()
            max_cov_source = (metric, method, rowScales[row_idx])

    df.insert(0, "num of rows", rowScales)
    if parse_var:
        df_var.insert(0, "num of rows", rowScales)

    os.makedirs(f"log_tables/{dataset}/scaling_{errorType}/random", exist_ok=True)
    df.to_csv(f"log_tables/{dataset}/scaling_{errorType}/random/{metric}.dat", sep="\t", index=False)
    if parse_var:
        df_var.to_csv(f"log_tables/{dataset}/scaling_{errorType}/random/{metric}_variance.dat", sep="\t", index=False)

if parse_var:
    metric_name, method_name, num_rows = max_cov_source
    print(f"Maximum coefficient of variation seen: {max_cov:.2f}% "
          f"(metric={metric_name}, method={method_name}, num of rows={num_rows})")
