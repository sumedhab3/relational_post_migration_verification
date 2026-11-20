import os
import re
import numpy as np
import pandas as pd

def sizeToIndex(sizeString):
    match = re.fullmatch(r'size([0-5])', sizeString)
    if match:
        return int(match.group(1)) + 1
    return 0

errorDist = lambda cOrR : 'clustered' if (cOrR == 'C') else 'random'

SOURCE_TIME = 0
SOURCE_MAX_HEAP = 1
TARGET_TIME = 3
TARGET_MAX_HEAP = 4
ROUNDS = 6
COMM_COST = 7

#---------------------------------------------------------------------

dir_path = "./logs"
dataset_name = 'lineitem1'

error_types = ['trunc', ]
cOrR = 'R' # clustered or random distribution

#---------------------------------------------------------------------

for error_type in error_types:
    method_type = [name for name in os.listdir(dir_path) if os.path.isdir(os.path.join(dir_path, name))]
    method_type.sort()
    print(method_type)

    # six dictionaries for source time, source max mem, target time, target max mem, comm cost, rounds
    data = [dict(), dict(), dict(), dict(), dict(), dict()]
    # same shape, but holds the variance (across repeated log files within a run) of each value
    data_var = [dict(), dict(), dict(), dict(), dict(), dict()]

    for dicts in data + data_var:
        for method in method_type:
            # no errors + all error rates
            dicts[method] = [None, None, None, None, None, None, None]

    for method in method_type:
        run_name = [name for name in os.listdir(f'{dir_path}/{method}') if os.path.isdir(os.path.join(f'{dir_path}/{method}', name))]

        for run in run_name:
            filepath = f'{dir_path}/{method}/{run}'
            files = [name for name in os.listdir(filepath)]
            # match on the pattern rather than position, since method suffixes can contain '_' (e.g. mbt_rlh)
            m = re.search(r'_([CR])_([a-z]+)_(size\d)_', run)
            if m: # not no error
                dist, err, size = m.groups()
                if err != error_type or dist != cOrR:
                    continue
            else:
                size = 'none'

            file_stats = []  # one row of 8 stats per log file in this run

            for file in files:

                with open(f'{filepath}/{file}') as f:
                    head = [next(f) for _ in range(15)]

                head = ''.join(head)
                stats = re.findall(r'(?<=: )\d+\.?\d*', head)

                file_stats.append([float(stat) for stat in stats])

            file_stats = np.array(file_stats)
            run_stats = file_stats.mean(axis=0)
            # sample variance across the repeated log files; ddof=1 needs at least 2 files
            run_var = file_stats.var(axis=0, ddof=1 if len(file_stats) > 1 else 0)

            for i, metric in enumerate([SOURCE_TIME, SOURCE_MAX_HEAP, TARGET_TIME, TARGET_MAX_HEAP, COMM_COST, ROUNDS]):
                data[i][method][sizeToIndex(size)] = run_stats[metric]
                data_var[i][method][sizeToIndex(size)] = run_var[metric]

    measured_metrics = ['source_time', 'source_max_heap', 'target_time', 'target_max_heap', 'comm_cost', 'rounds']

    max_cov = float('-inf')
    max_cov_metric = None
    max_cov_method = None

    for i, metric in enumerate(measured_metrics):
        df = pd.DataFrame.from_dict(data[i])
        df_var = pd.DataFrame.from_dict(data_var[i])

        # # special parsing
        # df = df.drop([2, 4]) # remove errors scale 1 and 3
        # df_var = df_var.drop([2, 4])

        if i == 0 or i == 2: # ms to s
            df = df.apply(lambda x: x/1000)
            df_var = df_var.apply(lambda x: x/1000**2) # Var(cX) = c^2 Var(X)
        elif metric == 'rounds': # unitless count, no conversion
            pass
        else: # B to mB
            df = df.apply(lambda x: x/1000000)
            df_var = df_var.apply(lambda x: x/1000000**2)

        # coefficient of variation: std / mean, as a percentage (scale-invariant, so the
        # unit conversion above doesn't actually affect this, but df/df_var must match units to divide)
        # kept separate so df_var (written to *_variance.dat) stays a true variance
        df_cv = (df_var.pow(0.5) / df) * 100

        col_max = df_cv.max()
        if col_max.max() > max_cov:
            max_cov = col_max.max()
            max_cov_metric = metric
            max_cov_method = col_max.idxmax()

        df.insert(0, "error rate (%)", [0, 1E-6, 1E-5, 1E-4, 1E-2, 0.1, 0.3])
        df_var.insert(0, "error rate (%)", [0, 1E-6, 1E-5, 1E-4, 1E-2, 0.1, 0.3])

        os.makedirs(f"log_tables/{dataset_name}/{error_type}/{errorDist(cOrR)}", exist_ok=True)
        df.to_csv(f"log_tables/{dataset_name}/{error_type}/{errorDist(cOrR)}/{metric}.dat", sep="\t", index=False)
        df_var.to_csv(f"log_tables/{dataset_name}/{error_type}/{errorDist(cOrR)}/{metric}_variance.dat", sep="\t", index=False)

    print(f"Maximum coefficient of variation seen [{error_type}]: {max_cov:.2f}% (metric={max_cov_metric}, method={max_cov_method})")