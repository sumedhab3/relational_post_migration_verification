import psycopg2
from db_utils import getDBAccess

def getRandomRowPKs(dbName: str, tableName: str, PKCol: tuple[str], numOfCells: int, randSeed: int=0):
    assert abs(randSeed) <= 1, "randSeed is in [-1, 1]"

    PKs = []
    try:
        conn, cursor = getDBAccess(dbName=dbName)
        cursor.execute(f'SELECT SETSEED({randSeed});')
        query = f'SELECT {", ".join(PKCol)} from {tableName} ORDER BY RANDOM() LIMIT {numOfCells};'
        print(query)
        cursor.execute(query)
        PKs = cursor.fetchall()

    except (Exception, psycopg2.DatabaseError) as error:
        print(f"Error: {error}")
        if conn:
            conn.rollback()
    finally:
        if cursor:
            cursor.close()
        if conn:
            conn.close()
    return tuple(PKs) # i want it as a tuple so that i can use the 'IN' keyword in SQL queries

def getClusteredPKs(dbName: str, tableName: str, PKCol: tuple[str], numOfCells: int, offset: int):
    PKs = []
    try:
        conn, cursor = getDBAccess(dbName=dbName)
        cursor.execute(f'SELECT {", ".join(PKCol)} from {tableName} ORDER BY {", ".join(PKCol)} LIMIT {numOfCells} OFFSET {offset}')
        PKs = cursor.fetchall()

    except (Exception, psycopg2.DatabaseError) as error:
        print(f"Error: {error}")
        if conn:
            conn.rollback()
    finally:
        if cursor:
            cursor.close()
        if conn:
            conn.close()
    return tuple(PKs) # i want it as a tuple so that i can use the 'IN' keyword in SQL queries

def queryDB(dbName, query):
    try:
        conn, cursor = getDBAccess(dbName=dbName)
        cursor.execute(query)
        q = cursor.fetchall()

    except (Exception, psycopg2.DatabaseError) as error:
        print(f"Error: {error}")
        if conn:
            conn.rollback()
    finally:
        if cursor:
            cursor.close()
        if conn:
            conn.close()
    return q

def introduceError(dbName, query):
    try:
        conn, cursor = getDBAccess(dbName=dbName)
        cursor.execute(query)
        conn.commit()

    except (Exception, psycopg2.DatabaseError) as error:
        print(f"Error: {error}")
        if conn:
            conn.rollback()
    finally:
        if cursor:
            cursor.close()
        if conn:
            conn.close()

def truncateColumnError(dbName, tableName, colName, length, numOfCells: int,
                        PKName: tuple[str]=None, distribution: str = 'random', randSeed: int = 0, offset: int = 0, numericCol: bool = False):
    assert abs(randSeed) <= 1, "randSeed is in [-1, 1]"
    try:
        conn, cursor = getDBAccess(dbName=dbName)
        if not numericCol:
            query = f'UPDATE {tableName} SET {colName} = SUBSTRING({colName}, 1, {length})'
        else:
            query = f'UPDATE {tableName} SET {colName} = CAST(SUBSTRING(CAST({colName} AS TEXT), 1, {length}) AS DOUBLE PRECISION)'
        if PKName is not None:
            if distribution == 'random':
                cursor.execute(f'SELECT SETSEED({randSeed});')
                query += f' WHERE ({", ".join(PKName)}) IN (SELECT {", ".join(PKName)} FROM {tableName} ORDER BY RANDOM() LIMIT {numOfCells});'
            if distribution == 'clustered':
                query += f' WHERE ({", ".join(PKName)}) IN (SELECT {", ".join(PKName)} FROM {tableName} ORDER BY {", ".join(PKName)} LIMIT {numOfCells} OFFSET {offset});'
        cursor.execute(query)
        conn.commit()

    except (Exception, psycopg2.DatabaseError) as error:
        print(f"Error: {error}")
        if conn:
            conn.rollback()
    finally:
        if cursor:
            cursor.close()
        if conn:
            conn.close()
    
def stringCaseError(dbName, tableName, colName, numOfCells: int,
                        PKName: tuple[str]=None, distribution: str = 'random', randSeed: int = 0, offset: int = 0):
    assert abs(randSeed) <= 1, "randSeed is in [-1, 1]"
    try:
        conn, cursor = getDBAccess(dbName=dbName)
        query = f'UPDATE {tableName} SET {colName} = UPPER({colName})'
        if PKName is not None:
            if distribution == 'random':
                cursor.execute(f'SELECT SETSEED({randSeed});')
                query += f' WHERE ({", ".join(PKName)}) IN (SELECT {", ".join(PKName)} FROM {tableName} ORDER BY RANDOM() LIMIT {numOfCells});'
            if distribution == 'clustered':
                query += f' WHERE ({", ".join(PKName)}) IN (SELECT {", ".join(PKName)} FROM {tableName} ORDER BY {", ".join(PKName)} LIMIT {numOfCells} OFFSET {offset});'
        cursor.execute(query)
        conn.commit()

    except (Exception, psycopg2.DatabaseError) as error:
        print(f"Error: {error}")
        if conn:
            conn.rollback()
    finally:
        if cursor:
            cursor.close()
        if conn:
            conn.close()

def replaceError(dbName, tableName, colName, numOfCells: int, replaceValue,
                        PKName: tuple[str]=None, distribution: str = 'random', randSeed: int = 0, offset: int = 0):
    assert abs(randSeed) <= 1, "randSeed is in [-1, 1]"
    try:
        conn, cursor = getDBAccess(dbName=dbName)
        query = f"UPDATE {tableName} SET {colName} = '{replaceValue}'"
        if PKName is not None:
            if distribution == 'random':
                cursor.execute(f'SELECT SETSEED({randSeed});')
                query += f' WHERE ({", ".join(PKName)}) IN (SELECT {", ".join(PKName)} FROM {tableName} ORDER BY RANDOM() LIMIT {numOfCells});'
            if distribution == 'clustered':
                query += f' WHERE ({", ".join(PKName)}) IN (SELECT {", ".join(PKName)} FROM {tableName} ORDER BY {", ".join(PKName)} LIMIT {numOfCells} OFFSET {offset});'
        cursor.execute(query)
        conn.commit()

    except (Exception, psycopg2.DatabaseError) as error:
        print(f"Error: {error}")
        if conn:
            conn.rollback()
    finally:
        if cursor:
            cursor.close()
        if conn:
            conn.close()

def nDuplicationError(dbName: str, tableName: str, numOfCells: int, PKName: tuple[str], n: int, distribution: str = 'random', randSeed: int = 0, offset: int = 0): # n duplications
    assert abs(randSeed) <= 1, "randSeed is in [-1, 1]"
    try:
        conn, cursor = getDBAccess(dbName=dbName)
        query = ''

        # specify temp table
        if distribution == 'random':
            cursor.execute(f'SELECT SETSEED({randSeed});')
            query = f'CREATE TEMP TABLE IF NOT EXISTS dup_{tableName} AS (SELECT * FROM {tableName} ORDER BY RANDOM() LIMIT {numOfCells});'
            # random query
        if distribution == 'clustered':
            query = f'CREATE TEMP TABLE IF NOT EXISTS dup_{tableName} AS (SELECT * FROM {tableName} ORDER BY {", ".join(PKName)} LIMIT {numOfCells} OFFSET {offset})'
        
        # create temp table
        cursor.execute(query)

        # do the dups
        query = f'INSERT INTO {tableName} (SELECT * FROM dup_{tableName});'
        for i in range(n):
            cursor.execute(query)

        conn.commit()

        # query = f'SELECT * FROM dup_{tableName};'
        # cursor.execute(query)
        # items = cursor.fetchall()
        # for i in items:
        #     print(i)

    except (Exception, psycopg2.DatabaseError) as error:
        print(f"Error: {error}")
        if conn:
            conn.rollback()
    finally:
        if cursor:
            cursor.close()
        if conn:
            conn.close()

def duplicationError(dbName, tableName, numOfCells: int, # 1 instance of dup per pk
                        PKName: tuple[str]=None, distribution: str = 'random', randSeed: int = 0, offset: int = 0):
    assert abs(randSeed) <= 1, "randSeed is in [-1, 1]"
    try:
        conn, cursor = getDBAccess(dbName=dbName)
        query = f'INSERT INTO {tableName} (SELECT * FROM {tableName}'
        if distribution == 'random':
            cursor.execute(f'SELECT SETSEED({randSeed});')
            query += f' WHERE ({", ".join(PKName)}) IN (SELECT {", ".join(PKName)} FROM {tableName} ORDER BY RANDOM() LIMIT {numOfCells}));'
        if distribution == 'clustered':
            query += f' WHERE ({", ".join(PKName)}) IN (SELECT {", ".join(PKName)} FROM {tableName} ORDER BY {", ".join(PKName)} LIMIT {numOfCells} OFFSET {offset}));'
        
        # print(query)
        cursor.execute(query)
        conn.commit()

    except (Exception, psycopg2.DatabaseError) as error:
        print(f"Error: {error}")
        if conn:
            conn.rollback()
    finally:
        if cursor:
            cursor.close()
        if conn:
            conn.close()

def pairDuplicationError(dbName, tableName, numOfCells: int, # 2 instance of dup per pk
                        PKName: tuple[str]=None, distribution: str = 'random', randSeed: int = 0, offset: int = 0):
    assert abs(randSeed) <= 1, "randSeed is in [-1, 1]"
    try:
        conn, cursor = getDBAccess(dbName=dbName)
        query = f'INSERT INTO {tableName}'
        if distribution == 'random':
            cursor.execute(f'SELECT SETSEED({randSeed});')
            dups = f'SELECT * FROM {tableName} WHERE ({", ".join(PKName)}) IN (SELECT {", ".join(PKName)} FROM {tableName} ORDER BY RANDOM() LIMIT {numOfCells})'
            query += f'({dups} UNION ALL {dups});'
        if distribution == 'clustered':
            dups = f'SELECT * FROM {tableName} WHERE ({", ".join(PKName)}) IN (SELECT {", ".join(PKName)} FROM {tableName} ORDER BY {", ".join(PKName)} LIMIT {numOfCells} OFFSET {offset})'
            query += f'({dups} UNION ALL {dups});'
        
        # print(query)
        cursor.execute(query)
        conn.commit()

    except (Exception, psycopg2.DatabaseError) as error:
        print(f"Error: {error}")
        if conn:
            conn.rollback()
    finally:
        if cursor:
            cursor.close()
        if conn:
            conn.close()

def tripleDuplicationError(dbName, tableName, numOfCells: int, # 3 instance of dup per pk
                        PKName: tuple[str]=None, distribution: str = 'random', randSeed: int = 0, offset: int = 0):
    assert abs(randSeed) <= 1, "randSeed is in [-1, 1]"
    try:
        conn, cursor = getDBAccess(dbName=dbName)
        query = f'INSERT INTO {tableName}'
        if distribution == 'random':
            cursor.execute(f'SELECT SETSEED({randSeed});')
            dups = f'SELECT * FROM {tableName} WHERE ({", ".join(PKName)}) IN (SELECT {", ".join(PKName)} FROM {tableName} ORDER BY RANDOM() LIMIT {numOfCells})'
            query += f'({dups} UNION ALL {dups});'
        if distribution == 'clustered':
            dups = f'SELECT * FROM {tableName} WHERE ({", ".join(PKName)}) IN (SELECT {", ".join(PKName)} FROM {tableName} ORDER BY {", ".join(PKName)} LIMIT {numOfCells} OFFSET {offset})'
            query += f'({dups} UNION ALL {dups} UNION ALL {dups});'
        
        # print(query)
        cursor.execute(query)
        conn.commit()

    except (Exception, psycopg2.DatabaseError) as error:
        print(f"Error: {error}")
        if conn:
            conn.rollback()
    finally:
        if cursor:
            cursor.close()
        if conn:
            conn.close()

def missingError(dbName, tableName, numOfCells: int,
                        PKName: tuple[str]=None, distribution: str = 'random', randSeed: int = 0, offset: int = 0):
    assert abs(randSeed) <= 1, "randSeed is in [-1, 1]"
    try:
        conn, cursor = getDBAccess(dbName=dbName)
        query = f'DELETE FROM {tableName}'
        if distribution == 'random':
            cursor.execute(f'SELECT SETSEED({randSeed});')
            query += f' WHERE ({", ".join(PKName)}) IN (SELECT {", ".join(PKName)} FROM {tableName} ORDER BY RANDOM() LIMIT {numOfCells});'
        if distribution == 'clustered':
            query += f' WHERE ({", ".join(PKName)}) IN (SELECT {", ".join(PKName)} FROM {tableName} ORDER BY {", ".join(PKName)} LIMIT {numOfCells} OFFSET {offset});'
        cursor.execute(query)
        conn.commit()

    except (Exception, psycopg2.DatabaseError) as error:
        print(f"Error: {error}")
        if conn:
            conn.rollback()
    finally:
        if cursor:
            cursor.close()
        if conn:
            conn.close()

def columnShiftError(dbName, tableName, colName, numOfCells: int,
                        PKName: tuple[str]=None, offset: int = 0, numericCol: bool = False): # no random distribution since column-shifts should be contiguous
    try:
        conn, cursor = getDBAccess(dbName=dbName)
        errorRows = f'SELECT * FROM {tableName} WHERE ({", ".join(PKName)}) IN (SELECT {", ".join(PKName)} FROM {tableName} ORDER BY {", ".join(PKName)} LIMIT {numOfCells} OFFSET {offset})'

        query =  f'UPDATE {tableName} set {colName} = shiftTable.shifted from '
        query +=     f'(select {", ".join(PKName)}, '
        query +=             f'lag({colName}, 1, (SELECT {colName} FROM {tableName} ORDER by ({", ".join(PKName)}) DESC limit 1)) OVER (ORDER BY ({", ".join(PKName)})) AS shifted '
        query +=     f'FROM ({errorRows}) AS errorRows) AS shiftTable '
        query += f'WHERE ({", ".join(f"{tableName}.{pk}" for pk in PKName)})=({", ".join(f"shiftTable.{pk}" for pk in PKName)});'
        
        # print(query)

        cursor.execute(query)
        conn.commit()

    except (Exception, psycopg2.DatabaseError) as error:
        print(f"Error: {error}")
        if conn:
            conn.rollback()
    finally:
        if cursor:
            cursor.close()
        if conn:
            conn.close()
    

