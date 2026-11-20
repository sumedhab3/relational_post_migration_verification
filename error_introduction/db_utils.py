import psycopg2
import os

username = 'user'
pw = 'pass'
host = 'localhost'
port = '5432'

def getDBAccess(dbName, user=username, password=pw, host=host, port=port):
    conn = psycopg2.connect(
        dbname=dbName,         # Replace with your database name
        user=user,          # Replace with your PostgreSQL username
        password=password,      # Replace with your PostgreSQL password
        host=host,              # Replace with your DB host if needed
        port=port                    # Default PostgreSQL port
    )
    
    cursor = conn.cursor()             # Create a cursor to execute queries
    return conn, cursor

def fetchRows(dbName: str, tableName: str, orderByColumn: str = None):
    conn, cursor = getDBAccess(dbName=dbName)
    query = f"SELECT * FROM {tableName}"
    if orderByColumn is not None:
        query += f" ORDER BY {orderByColumn}"
    cursor.execute(query)  # Replace with your table
    rows = cursor.fetchall()          # Get all rows as a list of tuples

    cursor.close()
    conn.close()
    
    return rows

def stringifyRows(rows):
    return [''.join(str(e)) for e in rows]

def DBCopy(dbName, sourceTableName, newTableName, numRows=None):
    try:
        conn, cursor = getDBAccess(dbName=dbName)

        cursor.execute(f'DROP TABLE IF EXISTS {newTableName};')

        query = f'CREATE TABLE {newTableName} AS SELECT * FROM {sourceTableName}'
        if numRows is not None:
            query += f' LIMIT {numRows}'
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

def noteRows(dbName, tableName, PKName, PKs, fileName='db_logs'):
    rows = []
    try:
        conn, cursor = getDBAccess(dbName=dbName)
        query = f"SELECT * FROM {tableName} WHERE {PKName} IN {PKs}"
        cursor.execute(query)  # Replace with your table
        rows = cursor.fetchall()          # Get all rows as a list of tuples

        with open(f'{fileName}.txt', "w") as f:
            f.write("Changes:\n")
            for row in rows:
                f.write(f"{' | '.join(str(x) for x in row)}\n")

    except (Exception, psycopg2.DatabaseError) as error:
        print(f"Error: {error}")
        if conn:
            conn.rollback()
    finally:
        if cursor:
            cursor.close()
        if conn:
            conn.close()