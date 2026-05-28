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

RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
    && cmake --build build --parallel

# ── Runtime stage ─────────────────────────────────────────────────────────────
FROM ubuntu:22.04

RUN apt-get update && apt-get install -y --no-install-recommends \
        libpq5 \
        libssl3 \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app
COPY --from=builder /src/build/bench ./bench
COPY --from=builder /src/lib ./lib

RUN mkdir -p logs

ENV LD_LIBRARY_PATH=/app/lib

# Connection defaults — override at runtime with -e or --env-file:
#   docker run -e PGHOST=... -e PGPASSWORD=... bench
ENV PGHOST=130.63.92.140 \
    PGDATABASE=nyc_taxi \
    PGUSER=postgresdv \
    PGPASSWORD=postgresdv \
    PGPORT=5432

ENTRYPOINT ["./bench"]