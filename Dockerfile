# ---------- Stage 1: build Drogon + the application ----------
FROM debian:trixie-slim AS builder

ARG DROGON_VERSION=v1.9.14

RUN apt-get update -yqq \
    && apt-get install -yqq --no-install-recommends \
       ca-certificates git cmake make g++ \
       libjsoncpp-dev uuid-dev zlib1g-dev libssl-dev libc-ares-dev libsqlite3-dev \
    && rm -rf /var/lib/apt/lists/*

# Only the SQLite ORM backend is needed; skip the rest to keep the build small and fast.
RUN git clone --depth 1 --branch ${DROGON_VERSION} --recurse-submodules --shallow-submodules \
       https://github.com/drogonframework/drogon /tmp/drogon \
    && cmake -S /tmp/drogon -B /tmp/drogon/build \
       -DCMAKE_BUILD_TYPE=Release \
       -DBUILD_CTL=OFF -DBUILD_EXAMPLES=OFF -DBUILD_TESTING=OFF \
       -DBUILD_ORM=ON -DBUILD_SQLITE=ON \
       -DBUILD_POSTGRESQL=OFF -DBUILD_MYSQL=OFF -DBUILD_REDIS=OFF \
    && cmake --build /tmp/drogon/build -j"$(nproc)" \
    && cmake --install /tmp/drogon/build \
    && rm -rf /tmp/drogon

WORKDIR /src
COPY CMakeLists.txt Makefile ./
COPY src ./src

RUN make build

# ---------- Stage 2: minimal runtime ----------
FROM debian:trixie-slim

RUN apt-get update -yqq \
    && apt-get install -yqq --no-install-recommends \
       libjsoncpp26 libuuid1 zlib1g libssl3t64 libc-ares2 libsqlite3-0 \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app
RUN mkdir -p /data
COPY --from=builder /src/build/rinha-backend ./bin/rinha-backend

EXPOSE 8000
ENTRYPOINT ["./bin/rinha-backend"]
