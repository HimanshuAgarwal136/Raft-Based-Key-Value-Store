# Raft-Based Key-Value Store

A three-node key-value store in C++20, with Raft implemented from scratch. The goal is to keep serving reads and writes when one server fails and recover acknowledged writes after a full cluster restart.

**Milestone 1 complete.** Three C++ servers elect a leader over gRPC and exchange heartbeats. In a live Docker Compose run, node 1 led term 1. After it stopped, nodes 2 and 3 elected node 2 in term 2. The next milestone adds log freshness checks to voting.

## Engineering journal

| Document | Contents |
| --- | --- |
| [Architecture](ARCHITECTURE.md) | Components and interactions |
| [First-release contracts](STORE_DESIGN.md) | Client API, replication, storage, recovery, operating limits and network layout |
| [Design decisions](DESIGN_DECISIONS.md) | Alternatives and trade-offs |
| [Failures](FAILURES.md) | Reproductions, causes, fixes and regression tests |
| [Testing](TESTING.md) | Election checklist and partition scenario |
| [Benchmarks](BENCHMARKS.md) | Measurement methods and results |
| [Limitations](LIMITATIONS.md) | Current capabilities and release boundaries |

## First-release design

The [architecture](ARCHITECTURE.md#first-release-design) follows an operation from admission through durable replication, application and recovery. The [running implementation](ARCHITECTURE.md#running-election-implementation) covers elections and heartbeats.

Each server will keep an in-memory key-value map and persist its current term, vote, and Raft log. Clients and servers will communicate over gRPC using Protocol Buffers.

Clients will be able to send GET or PUT to any member using a generated gRPC stub. A follower will [forward the proposal](ARCHITECTURE.md#client-routing) to the leader and return the result after applying the committed entry locally. Clients will need no leader cache.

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
./build/raft_election_test
```

The `raft_proto` target generates the C++ messages and gRPC interfaces from [raft.proto](src/raft.proto) in the build directory. Run `cmake --build build --target raft_proto` to rebuild just that library.

To check a single node's configuration locally, run `./build/raft_config_check --id 1 --config raft.toml`.

## Three-node election

With Docker Compose running, build the shared image and start three servers on a private network.

```sh
docker compose build node1
docker compose up -d
docker compose logs -f
```

Each server reports its ID, term and role on startup and on transitions. Look for a candidate becoming leader and two followers in the same term. The leader sends heartbeats every 100 ms. The cluster uses plaintext gRPC on the Compose network. Each server stores its own term and vote in a separate SQLite volume.

Press Ctrl+C to leave the log view. If node 2 won, use the following commands to watch the remaining pair elect a leader in a higher term. Substitute the elected service name for `node2`.

```sh
docker compose stop node2
docker compose logs -f
```

Run `docker compose down` to stop the cluster and keep the election databases. The next startup loads the saved terms and votes.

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
