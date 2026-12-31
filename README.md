# Raft-Based Key-Value Store

A three-node key-value store in C++20, with Raft implemented from scratch. The goal is to keep serving reads and writes when one server fails and recover acknowledged writes after a full cluster restart.

**Status** — The configuration checker runs in three containers. The SQLite election store builds as a standalone library. The first election milestone is to run three processes over gRPC, elect a leader, terminate it, and observe the remaining pair elect a replacement.

## Engineering journal

| Document | Contents |
| --- | --- |
| [Architecture](ARCHITECTURE.md) | Components and interactions |
| [Design decisions](DESIGN_DECISIONS.md) | Alternatives, trade-offs and open questions |
| [Failures](FAILURES.md) | Reproductions, causes, fixes and regression tests |
| [Testing](TESTING.md) | Election checklist and partition scenario |
| [Benchmarks](BENCHMARKS.md) | Measurement methods and results |
| [Limitations](LIMITATIONS.md) | Current capabilities and release boundaries |

## Planned design

Each server will keep an in-memory key-value map and persist its current term, vote, and Raft log. Clients and servers will communicate over gRPC using Protocol Buffers.

The leader will order both `GET` and `PUT` requests through the replicated log. Each server will apply committed operations in order. This lets reads follow the same consensus rules as writes, so an isolated leader cannot answer from a stale map.

The first release will use fixed membership and bounded workloads. The log will grow without compaction. If a client loses a write response, the outcome may be uncertain. Automatic write retries and request deduplication are deferred together.

## Local setup

The build requires a C++20 compiler, CMake 3.20 or newer, Ninja, toml++, SQLite 3.37 or newer, Protobuf and gRPC. On Ubuntu, install the dependencies with

```sh
sudo apt install g++ cmake ninja-build libtomlplusplus-dev libsqlite3-dev \
    libgrpc++-dev libprotobuf-dev protobuf-compiler protobuf-compiler-grpc pkg-config
```

From the repository root, run

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

The `raft_proto` target generates the C++ messages and gRPC interfaces from [raft.proto](src/raft.proto) in the build directory. Run `cmake --build build --target raft_proto` to rebuild just that library.

To check a single node's configuration locally, run `./build/raft_config_check --id 1 --config raft.toml`.

## Three-node configuration check

With Docker and Compose running, run these commands from the repository root.

```sh
docker compose build node1
docker compose up
docker compose ps -a
docker compose down
```

All three services use the image built by `node1`. Each reads the same read-only [raft.toml](raft.toml), prints its ID and peer address, and exits. Expect `node1:50051`, `node2:50052` and `node3:50053` in any order. These names resolve inside the Compose network. The check reads the addresses without opening any sockets.

## Planned failure tests

Run concurrent `GET` and `PUT` requests during each scenario.

| Scenario | Expected behavior |
| --- | --- |
| Terminate the leader | The remaining pair elects a replacement and resumes writes. |
| Stop a follower | The leader and remaining follower keep processing requests. |
| Isolate the leader | The isolated leader cannot commit new writes. The connected pair can elect a leader and commit writes. |
| Reconnect a stale replica | It repairs conflicting log entries and catches up. |
| Restart all three servers | Acknowledged writes survive recovery. |

## Reference

[In Search of an Understandable Consensus Algorithm](https://raft.github.io/raft.pdf) by Diego Ongaro and John Ousterhout.
