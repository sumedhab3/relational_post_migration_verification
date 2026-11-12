from error import truncateColumnError, stringCaseError, nDuplicationError
from error import missingError, replaceError, columnShiftError
from db_utils import DBCopy
import time

def timeString():
    t = time.localtime(time.time())
    return f'{t.tm_hour}:{t.tm_min}'

db_name = 'realdb3'
source_name = 'cover'
pk_col = ('Elevation', 'Aspect', 'Slope', 'Horizontal_Distance_To_Hydrology', 'Vertical_Distance_To_Hydrology', 'Horizontal_Distance_To_Roadways', )
db_size = 581012

# since we only used size 0, 2, 4, 5
# remove 1E-3 and 0.05
# add 1E-6 and 1E-5 as new size0 and size1 respectively

# Thus, size0 -> size2 and size2-> size3

sizes = [1E-6, 1E-5, 1E-4, 1E-2, 0.1, 0.3]
sizes = [int(db_size * i) for i in sizes]

print(sizes)

error_col = 'horizontal_distance_to_hydrology'
length = 1
isErrorColNumeric = True
replace_val = 1000

trunc = False
mr = False
dr1 = False
dr2 = False
dr3 = False
dr4 = False
ove = False
bce = False
agvd = False
scaling = False
mixed = True

if __name__ == '__main__':
    # -- Truncate --
    if trunc:
        error_type = 'trunc'

        for n, size in enumerate(sizes):
            # copy db (random)
            new_table_name = f'{source_name}_rand_{error_type}_size{n}'
            DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

            print('\t\tcopied db random', timeString())

            # introduce error on random row pks
            truncateColumnError(db_name, new_table_name, error_col, length, size, pk_col, 'random', 0.5, numericCol=isErrorColNumeric)

            print('\t\tdone random', timeString())

            # copy db (clustered)
            new_table_name = f'{source_name}_clustered_{error_type}_size{n}'
            DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

            print('\t\tcopied db clustered', timeString())

            # introduce error on clustered pks
            truncateColumnError(db_name, new_table_name, error_col, length, size, pk_col, 'clustered', offset=10, numericCol=isErrorColNumeric)
            print('\t\tdone clustered', timeString())

        print('done trunc', timeString())

    # -------

    # -- missing rows --
    if mr:
        error_type = 'missingrow'

        for n, size in enumerate(sizes):
            # copy db (random)
            new_table_name = f'{source_name}_rand_{error_type}_size{n}'
            DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

            print('\t\tcopied db random', timeString())

            # introduce error on random row pks
            missingError(db_name, new_table_name, size, pk_col, 'random', 0.5)

            print('\t\tdone random', timeString())

            # copy db (clustered)
            new_table_name = f'{source_name}_clustered_{error_type}_size{n}'
            DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

            print('\t\tcopied db clustered', timeString())

            # introduce error on clustered pks
            missingError(db_name, new_table_name, size, pk_col, 'clustered', offset=10)
            print('\t\tdone clustered', timeString())

        print('done mr', timeString())

    # # -- duplicate rows --
    if dr1:
        error_type = 'duprows'

        for n, size in enumerate(sizes):
            # copy db (random)
            new_table_name = f'{source_name}_rand_{error_type}_size{n}'
            DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

            print('\t\tcopied db random', timeString())

            # introduce error on random row pks
            nDuplicationError(db_name, new_table_name, size, pk_col, 1, 'random', 0.5)

            print('\t\tdone random', timeString())

            # copy db (clustered)
            new_table_name = f'{source_name}_clustered_{error_type}_size{n}'
            DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

            print('\t\tcopied db clustered', timeString())

            # introduce error on clustered pks
            nDuplicationError(db_name, new_table_name, size, pk_col, 1, 'clustered', offset=10)
            print('\t\tdone clustered', timeString())

        print('done dr1', timeString())

    # -- 2 duplicate rows --
    if dr2:
        error_type = 'pairduprows'

        for n, size in enumerate(sizes):
            # copy db (random)
            new_table_name = f'{source_name}_rand_{error_type}_size{n}'
            DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

            print('\t\tcopied db random', timeString())

            # introduce error on random row pks
            nDuplicationError(db_name, new_table_name, size, pk_col, 2, 'random', 0.5)

            print('\t\tdone random', timeString())

            # copy db (clustered)
            new_table_name = f'{source_name}_clustered_{error_type}_size{n}'
            DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

            print('\t\tcopied db clustered', timeString())

            # introduce error on clustered pks
            nDuplicationError(db_name, new_table_name, size, pk_col, 2, 'clustered', offset=10)
            print('\t\tdone clustered', timeString())

        print('done dr2', timeString())

    # # -- 3 duplicate rows --
    if dr3:
        error_type = 'tripleduprows'

        for n, size in enumerate(sizes):
            # copy db (random)
            new_table_name = f'{source_name}_rand_{error_type}_size{n}'
            DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

            print('\t\tcopied db random', timeString())

            # introduce error on random row pks
            nDuplicationError(db_name, new_table_name, size, pk_col, 3, 'random', 0.5)

            print('\t\tdone random', timeString())

            # copy db (clustered)
            new_table_name = f'{source_name}_clustered_{error_type}_size{n}'
            DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

            print('\t\tcopied db clustered', timeString())

            # introduce error on clustered pks
            nDuplicationError(db_name, new_table_name, size, pk_col, 3, 'clustered', offset=10)
            print('\t\tdone clustered', timeString())

        print('done dr3', timeString())

    # -- 4 duplicate rows --
    if dr4:
        error_type = 'quadduprows'

        for n, size in enumerate(sizes):
            # copy db (random)
            new_table_name = f'{source_name}_rand_{error_type}_size{n}'
            DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

            print('\t\tcopied db random', timeString())

            # introduce error on random row pks
            nDuplicationError(db_name, new_table_name, size, pk_col, 4, 'random', 0.5)

            print('\t\tdone random', timeString())

            # copy db (clustered)
            new_table_name = f'{source_name}_clustered_{error_type}_size{n}'
            DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

            print('\t\tcopied db clustered', timeString())

            # introduce error on clustered pks
            nDuplicationError(db_name, new_table_name, size, pk_col, 4, 'clustered', offset=10)
            print('\t\tdone clustered', timeString())

        print('done dr4', timeString())

    # -- wrongval rows --
    if ove:
        error_type = 'wrongval'

        for n, size in enumerate(sizes):
            if n != 4:
                continue

            # copy db (random)
            new_table_name = f'{source_name}_rand_{error_type}_size{n}'
            DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

            print('\t\tcopied db random', timeString())

            # introduce error on random row pks
            replaceError(db_name, new_table_name, error_col, size, replace_val, pk_col, 'random', 0.5)

            print('\t\tdone random', timeString())

            # copy db (clustered)
            new_table_name = f'{source_name}_clustered_{error_type}_size{n}'
            DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

            print('\t\tcopied db clustered', timeString())

            # introduce error on clustered pks
            replaceError(db_name, new_table_name, error_col, size, replace_val, pk_col, 'clustered', offset=10)
            print('\t\tdone clustered', timeString())

        print('done ove', timeString())

    # -- badcase rows --
    if bce:
        error_type = 'badcase'

        for n, size in enumerate(sizes):

            # copy db (random)
            new_table_name = f'{source_name}_rand_{error_type}_size{n}'
            DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

            print('\t\tcopied db random', timeString())

            # introduce error on random row pks
            stringCaseError(db_name, new_table_name, error_col, size, pk_col, 'random', 0.5)

            print('\t\tdone random', timeString())

            # copy db (clustered)
            new_table_name = f'{source_name}_clustered_{error_type}_size{n}'
            DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

            print('\t\tcopied db clustered', timeString())

            # introduce error on clustered pks
            replaceError(db_name, new_table_name, error_col, size, replace_val, pk_col, 'clustered', offset=10)
            print('\t\tdone clustered', timeString())

        print('done bce', timeString())

    # -- colshift rows --
    if agvd:
        error_type = 'colshift'

        for n, size in enumerate(sizes):

            # copy db (random)
            new_table_name = f'{source_name}_rand_{error_type}_size{n}'
            DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

            print('\t\tcopied db random', timeString())

            # introduce error on random row pks
            columnShiftError(db_name, new_table_name, error_col, size, pk_col)

            print('\t\tdone random', timeString())

            # copy db (clustered)
            new_table_name = f'{source_name}_clustered_{error_type}_size{n}'
            DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

            print('\t\tcopied db clustered', timeString())

            # introduce error on clustered pks
            replaceError(db_name, new_table_name, error_col, size, replace_val, pk_col, 'clustered', offset=10)
            print('\t\tdone clustered', timeString())

        print('done agvd', timeString())


    # # -- SCALING DB SETTING --
    if scaling:
        new_table_name = f'{source_name}_rand_{error_type}_scaling'
        DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

        print('\t\tcopied db random', timeString())

        # introduce error on random row pks
        replaceError(db_name, new_table_name, error_col, 1000, replace_val, pk_col, 'random', 0.5)

        print('done scaling', timeString())


    # -- MIXED ERROR --
    if mixed:
        size = 250
        new_table_name = f'{source_name}_rand_mixed'
        DBCopy(dbName=db_name, sourceTableName=source_name, newTableName=new_table_name)

        print('\t\tcopied db random', timeString())

       # introduce error on random row pks
        replaceError(db_name, new_table_name, error_col, size, replace_val, pk_col, 'random', 0.5)

        # introduce error on random row pks
        missingError(db_name, new_table_name, size, pk_col,  'clustered', offset=2000)

        # introduce error on random row pks
        nDuplicationError(db_name, new_table_name, size, pk_col, 1,  'clustered', offset=500)

        print('done mixed', timeString())