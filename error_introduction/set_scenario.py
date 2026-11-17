from error import nDuplicationError, missingError, introduceError
from db_utils import DBCopy
import math
import time

def timeString():
    t = time.localtime(time.time())
    return f'{t.tm_hour}:{t.tm_min}'

# Builds one table per scenario that holds several error types at once.
# Each error type goes to its own random rows with its own seed, so a row can
# occasionally get two errors, as in a real migration.
# Seeds must differ per type: with the same seed, DR2 re-picks DR1's rows.
# VT/BCE/OVE only pick rows the error actually changes, so each type really
# adds k errors (e.g. UPPER on an all-caps title would change nothing).

scenario = 'B'

# rate: fraction of db_size touched in total, split evenly across the error types
# errors are applied in list order; MR goes first so later errors never pick a row that gets deleted
scenarios = {
    'A': dict(db_name='realdb2', source_name='title_basics', pk_col=('tconst', ),
              db_size=12_953_566,  # SELECT count(*) FROM title_basics, IMDB title.basics.tsv.gz loaded 2026-11-12
              error_col='primarytitle', rate=1E-5,
              errors=['MR', 'VT', 'BCE', 'OVE'],
              seeds=[0.1, 0.2, 0.3, 0.4]),
    'B': dict(db_name='tpch_scale1', source_name='orders', pk_col=('o_orderkey', ),
              db_size=1_500_000,
              error_col='o_comment', rate=1E-4,
              errors=['MR', 'VT', 'BCE', 'OVE', 'DR1', 'DR2'],
              seeds=[0.1, 0.2, 0.3, 0.4, 0.5, 0.6]),
    'C': dict(db_name='tpch_scale1', source_name='orders', pk_col=('o_orderkey', ),
              db_size=1_500_000,
              error_col='o_comment', rate=1E-2,  # placeholder rate
              errors=['MR', 'VT', 'BCE', 'OVE'],
              seeds=[-0.1, -0.2, -0.3, -0.4]),  # own seeds, so C's rows differ from B's
}

length = 6                   # VT keeps the first 6 characters (as in the lineitem runs)
replace_val = 'bad comment'  # OVE value (as in the lineitem runs)

if __name__ == '__main__':
    s = scenarios[scenario]
    k = round(s['db_size'] * s['rate'] / len(s['errors']))
    new_table_name = f"{s['source_name']}_rand_scn{scenario}"
    print(f'scenario {scenario}: {new_table_name}, {k} rows per error type')

    DBCopy(dbName=s['db_name'], sourceTableName=s['source_name'], newTableName=new_table_name)
    print('\t\tcopied db random', timeString())

    col, pk = s['error_col'], ', '.join(s['pk_col'])
    new_value = {'VT': f'SUBSTRING({col}, 1, {length})', 'BCE': f'UPPER({col})', 'OVE': f"'{replace_val}'"}
    # rows the error would change (a comparison with NULL is never true, so NULLs are skipped too)
    changes = {'VT': f'LENGTH({col}) > {length}', 'BCE': f'{col} <> UPPER({col})', 'OVE': f"{col} <> '{replace_val}'"}

    for error, seed in zip(s['errors'], s['seeds']):
        if error == 'MR':
            missingError(s['db_name'], new_table_name, k, s['pk_col'], 'random', seed)
        elif error in new_value:
            # same random pick as truncateColumnError/stringCaseError/replaceError in error.py, plus the WHERE above
            introduceError(s['db_name'], f'SELECT SETSEED({seed}); '
                                         f'UPDATE {new_table_name} SET {col} = {new_value[error]} WHERE ({pk}) IN '
                                         f'(SELECT {pk} FROM {new_table_name} WHERE {changes[error]} ORDER BY RANDOM() LIMIT {k});')
        elif error == 'DR1':
            nDuplicationError(s['db_name'], new_table_name, k, s['pk_col'], 1, 'random', seed)
        elif error == 'DR2':
            nDuplicationError(s['db_name'], new_table_name, k, s['pk_col'], 2, 'random', seed)
        print(f'\t\tdone {error}', timeString())

    # rows each error adds to the difference: MR/DR1 one, VT/BCE/OVE two (old + new row), DR2 two (2 extra copies)
    per_row = {'MR': 1, 'VT': 2, 'BCE': 2, 'OVE': 2, 'DR1': 1, 'DR2': 2}
    d = k * sum(per_row[e] for e in s['errors'])
    print(f'expected d = {d}; use d = {max(100, math.ceil(d / 100) * 100)} in the config')
    print('the true d is TP + FN in any bench log (slightly lower if two value errors hit the same row)')
    print('done scenario', timeString())
