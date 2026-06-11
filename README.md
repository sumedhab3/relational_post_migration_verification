# post_migration_data_integrity_verification
## Build
1. mkdir build && cd build
2. cmake .. && make

## Input Data
To input data, you need a postgres database. Then, create a ```config.json``` file of the following format:

```
{
    "connection": {
        "host":     "hostname",
        "dbname":   "dbname",
        "user":     "user",
        "password": "pw",
        "port":     "5432"
    },
    "datasets": [
        {
            "name":                        "log_name",
            "d":                           1000,
            "source_query":                "SELECT * FROM source_table",
            "verifier_query":              "SELECT * FROM target_table",
            "ground_truth_source_query":   "SELECT * FROM source_table",
            "ground_truth_verifier_query": "SELECT * FROM target_table"
        }
    ]
}
```