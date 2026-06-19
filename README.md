# post_migration_data_integrity_verification
## Build

### Prerequisites

| Dependency | Ubuntu/Debian | macOS |
|---|---|---|
| CMake ≥ 3.16 | `sudo apt install cmake` | `brew install cmake` |
| C++20 compiler (g++ or clang++) | `sudo apt install g++` | Xcode Command Line Tools |
| libpq (PostgreSQL client) | `sudo apt install libpq-dev` | `brew install libpq` |
| OpenSSL | `sudo apt install libssl-dev` | `brew install openssl` |

### Native build

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

The binary is written to `build/bench`. It expects `lib/` (bundled pre-built libraries) alongside it at runtime; both paths are set up automatically when you run from the repo root.

### Docker build

Docker is the recommended path — it pins the toolchain and avoids dependency conflicts.

```bash
docker build -t pmdiv .
```

The image uses a two-stage build: the builder stage compiles with `-march=x86-64-v2` (portable across modern x86-64 hosts) and the runtime stage copies only the binary and required shared libraries.

To run with persistent logs and a config file:

```bash
docker run --rm \
  -v $(pwd)/config.json:/app/config.json \
  -v $(pwd)/logs:/app/logs \
  pmdiv
```

> **Note:** If you are building for a fixed host and want maximum performance, remove `-DCMAKE_CXX_FLAGS="-march=x86-64-v2"` from the Dockerfile `RUN cmake` line. The native build already uses `-march=native`.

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