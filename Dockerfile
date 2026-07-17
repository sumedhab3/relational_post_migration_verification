# ── Build stage ───────────────────────────────────────────────────────────────
FROM ubuntu:22.04 AS builder

RUN apt-get update && apt-get install -y --no-install-recommends \
        cmake \
        make \
        g++ \
        libpq-dev \
        libssl-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY . .

# Override -march=native so the image runs on any x86-64 host, not just the
# build machine.  Remove the override if you want maximum perf on a fixed host.
RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_CXX_FLAGS="-march=x86-64-v2" \
    && cmake --build build --parallel

# ── Runtime stage ─────────────────────────────────────────────────────────────
FROM ubuntu:22.04

RUN apt-get update && apt-get install -y --no-install-recommends \
        libpq5 \
        libssl3 \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app
COPY --from=builder /src/build/bench ./build/bench
COPY --from=builder /src/lib ./lib
COPY list_datasets.sh ./list_datasets.sh
COPY config.json ./config.json

RUN chmod +x list_datasets.sh && mkdir -p logs

# Mount a host directory here to persist benchmark logs across runs:
#   docker run -v $(pwd)/logs:/app/docker_logs ...
VOLUME /app/logs

ENV LD_LIBRARY_PATH=/app/lib

# Connection defaults — override at runtime with -e or --env-file:
#   docker run -e PGHOST=... -e PGPASSWORD=... bench
# ENV PGHOST=130.63.92.140 \
#     PGDATABASE=nyc_taxi \
#     PGUSER=postgresdv \
#     PGPASSWORD=postgresdv \
#     PGPORT=5432

ENTRYPOINT ["./list_datasets.sh"]
