import psycopg2
from db_utils import getDBAccess

def tableToCSV(dbName: str, tableName: str, csv_name: str):
    conn, cursor = getDBAccess(dbName=dbName)

    with open(f"{csv_name}.csv", "w", encoding="utf-8") as f:
        cursor.copy_expert(f"COPY {tableName} TO STDOUT WITH CSV HEADER", f)

    cursor.close()
    conn.close()

db_name = 'realdb3'
tables = ['cover', 'cover_rand_trunc_size3', 'cover_rand_duprows_size3',]

for table in tables:
    tableToCSV(db_name, table, table)
    