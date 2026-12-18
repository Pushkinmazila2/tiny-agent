FROM alpine:3.21 AS builder

RUN apk add --no-cache \
    build-base \
    cmake \
    git \
    nlohmann-json \
    openssl-dev \
    snappy-dev

WORKDIR /src
COPY CMakeLists.txt ./
COPY include/ ./include/
COPY modules/ ./modules/
COPY src/ ./src/

RUN cmake -B /build \
      -DCMAKE_BUILD_TYPE=Release \
      -DENABLE_METRICS=ON \
      -DENABLE_LOGS=ON \
      -DENABLE_TRACES=OFF \
      -DBUILD_TESTS=OFF && \
    cmake --build /build -j"$(nproc)" && \
    strip --strip-unneeded /build/tiny_agent

FROM alpine:3.21

RUN apk add --no-cache \
    ca-certificates \
    libcrypto3 \
    libssl3 \
    libstdc++ \
    snappy

COPY --from=builder /build/tiny_agent /usr/local/bin/tiny_agent

EXPOSE 9100

ENTRYPOINT ["/usr/local/bin/tiny_agent"]
