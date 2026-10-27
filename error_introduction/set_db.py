from error import truncateColumnError, stringCaseError, nDuplicationError
from error import missingError, replaceError, columnShiftError
from db_utils import DBCopy
import time

def timeString():
    t = time.localtime(time.time())
    return f'{t.tm_hour}:{t.tm_min}'

db_name = 'tpch_scale10'
source_name = 'lineitem'
pk_col = ('l_orderkey', 'l_linenumber', )
db_size = 59_986_052

# since we only used size 0, 2, 4, 5
# remove 1E-3 and 0.05
# add 1E-6 and 1E-5 as new size0 and size1 respectively

# Thus, size0 -> size2 and size2-> size3

sizes = [1E-6, 1E-5, 1E-4, 1E-2, 0.1, 0.3]
sizes = [int(db_size * i) for i in sizes]

print(sizes)

error_col = 'l_comment'
length = 6
isErrorColNumeric = False
replace_val = 'bad comment'

# -- Truncate --
error_type = 'trunc'

for n, size in enumerate(sizes):
    # copy db (random)
    new_table_name = f'{source_name}_rand_{error_type}_size{n}'
    DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

    print('copied db random', timeString())

    # introduce error on random row pks
    truncateColumnError(db_name, new_table_name, error_col, length, size, pk_col, 'random', 0.5, numericCol=isErrorColNumeric)

    print('done random', timeString())

    # copy db (clustered)
    new_table_name = f'{source_name}_clustered_{error_type}_size{n}'
    DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

    print('copied db clustered', timeString())

    # introduce error on clustered pks
    truncateColumnError(db_name, new_table_name, error_col, length, size, pk_col, 'clustered', offset=10, numericCol=isErrorColNumeric)
    print('done clustered', timeString())

print('done', timeString())

# -------

# -- missing rows --
error_type = 'missingrow'

for n, size in enumerate(sizes):
    # copy db (random)
    new_table_name = f'{source_name}_rand_{error_type}_size{n}'
    DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

    print('copied db random', timeString())

    # introduce error on random row pks
    missingError(db_name, new_table_name, size, pk_col, 'random', 0.5)

    print('done random', timeString())

    # copy db (clustered)
    new_table_name = f'{source_name}_clustered_{error_type}_size{n}'
    DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

    print('copied db clustered', timeString())

    # introduce error on clustered pks
    missingError(db_name, new_table_name, size, pk_col, 'clustered', offset=10)
    print('done clustered', timeString())

# # -- duplicate rows --
error_type = 'duprows'

for n, size in enumerate(sizes):
    # copy db (random)
    new_table_name = f'{source_name}_rand_{error_type}_size{n}'
    DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

    print('copied db random', timeString())

    # introduce error on random row pks
    nDuplicationError(db_name, new_table_name, size, pk_col, 1, 'random', 0.5)

    print('done random', timeString())

    # copy db (clustered)
    new_table_name = f'{source_name}_clustered_{error_type}_size{n}'
    DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

    print('copied db clustered', timeString())

    # introduce error on clustered pks
    nDuplicationError(db_name, new_table_name, size, pk_col, 1, 'clustered', offset=10)
    print('done clustered', timeString())

# -- 2 duplicate rows --
error_type = 'pairduprows'

for n, size in enumerate(sizes):
    # copy db (random)
    new_table_name = f'{source_name}_rand_{error_type}_size{n}'
    DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

    print('copied db random', timeString())

    # introduce error on random row pks
    nDuplicationError(db_name, new_table_name, size, pk_col, 2, 'random', 0.5)

    print('done random', timeString())

    # copy db (clustered)
    new_table_name = f'{source_name}_clustered_{error_type}_size{n}'
    DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

    print('copied db clustered', timeString())

    # introduce error on clustered pks
    nDuplicationError(db_name, new_table_name, size, pk_col, 2, 'clustered', offset=10)
    print('done clustered', timeString())

# # -- 3 duplicate rows --
error_type = 'tripleduprows'

for n, size in enumerate(sizes):
    # copy db (random)
    new_table_name = f'{source_name}_rand_{error_type}_size{n}'
    DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

    print('copied db random', timeString())

    # introduce error on random row pks
    nDuplicationError(db_name, new_table_name, size, pk_col, 3, 'random', 0.5)

    print('done random', timeString())

    # copy db (clustered)
    new_table_name = f'{source_name}_clustered_{error_type}_size{n}'
    DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

    print('copied db clustered', timeString())

    # introduce error on clustered pks
    nDuplicationError(db_name, new_table_name, size, pk_col, 3, 'clustered', offset=10)
    print('done clustered', timeString())

# -- 4 duplicate rows --
error_type = 'quadduprows'

for n, size in enumerate(sizes):
    # copy db (random)
    new_table_name = f'{source_name}_rand_{error_type}_size{n}'
    DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

    print('copied db random', timeString())

    # introduce error on random row pks
    nDuplicationError(db_name, new_table_name, size, pk_col, 4, 'random', 0.5)

    print('done random', timeString())

    # copy db (clustered)
    new_table_name = f'{source_name}_clustered_{error_type}_size{n}'
    DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

    print('copied db clustered', timeString())

    # introduce error on clustered pks
    nDuplicationError(db_name, new_table_name, size, pk_col, 4, 'clustered', offset=10)
    print('done clustered', timeString())

# -- wrongval rows --
error_type = 'wrongval'

for n, size in enumerate(sizes):
    if n != 4:
        continue

    # copy db (random)
    new_table_name = f'{source_name}_rand_{error_type}_size{n}'
    DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

    print('copied db random', timeString())

    # introduce error on random row pks
    replaceError(db_name, new_table_name, error_col, size, replace_val, pk_col, 'random', 0.5)

    print('done random', timeString())

    # copy db (clustered)
    new_table_name = f'{source_name}_clustered_{error_type}_size{n}'
    DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

    print('copied db clustered', timeString())

    # introduce error on clustered pks
    replaceError(db_name, new_table_name, error_col, size, replace_val, pk_col, 'clustered', offset=10)
    print('done clustered', timeString())

# -- badcase rows --
error_type = 'badcase'

for n, size in enumerate(sizes):

    # copy db (random)
    new_table_name = f'{source_name}_rand_{error_type}_size{n}'
    DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

    print('copied db random', timeString())

    # introduce error on random row pks
    stringCaseError(db_name, new_table_name, error_col, size, pk_col, 'random', 0.5)

    print('done random', timeString())

    # copy db (clustered)
    new_table_name = f'{source_name}_clustered_{error_type}_size{n}'
    DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

    print('copied db clustered', timeString())

    # introduce error on clustered pks
    replaceError(db_name, new_table_name, error_col, size, replace_val, pk_col, 'clustered', offset=10)
    print('done clustered', timeString())

# -- colshift rows --
error_type = 'colshift'

for n, size in enumerate(sizes):

    # copy db (random)
    new_table_name = f'{source_name}_rand_{error_type}_size{n}'
    DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

    print('copied db random', timeString())

    # introduce error on random row pks
    columnShiftError(db_name, new_table_name, error_col, size, pk_col)

    print('done random', timeString())

    # copy db (clustered)
    new_table_name = f'{source_name}_clustered_{error_type}_size{n}'
    DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

    print('copied db clustered', timeString())

    # introduce error on clustered pks
    replaceError(db_name, new_table_name, error_col, size, replace_val, pk_col, 'clustered', offset=10)
    print('done clustered', timeString())

print('done', timeString())


# # -- SCALING DB SETTING --
# new_table_name = f'{source_name}_rand_{error_type}_scaling'
# DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

# print('copied db random', timeString())

# # introduce error on random row pks
# replaceError(db_name, new_table_name, error_col, 1000, replace_val, pk_col, 'random', 0.5)

# print('done', timeString())

