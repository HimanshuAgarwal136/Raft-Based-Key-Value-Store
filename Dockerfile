FROM debian:trixie-slim AS build
RUN apt-get update && apt-get install -y --no-install-recommends \
    cmake g++ ninja-build libtomlplusplus-dev libsqlite3-dev \
    libgrpc++-dev libprotobuf-dev protobuf-compiler protobuf-compiler-grpc pkg-config \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /project
COPY CMakeLists.txt ./
COPY src/ src/
RUN cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF \
    && cmake --build build --parallel 3 --target raft_config_check raft_server

FROM debian:trixie-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
    libtomlplusplus3t64 libsqlite3-0 libgrpc++1.51t64 libprotobuf32t64 \
    && rm -rf /var/lib/apt/lists/*
COPY --from=build /project/build/raft_config_check /usr/local/bin/raft_config_check
COPY --from=build /project/build/raft_server /usr/local/bin/raft_server
WORKDIR /var/lib/raft
ENTRYPOINT ["/usr/local/bin/raft_server"]
