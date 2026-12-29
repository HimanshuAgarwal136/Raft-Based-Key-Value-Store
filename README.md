# Raft-Based Key-Value Store

A three-node key-value store in C++20, with Raft implemented from scratch. The goal is to keep serving reads and writes when one server fails and recover acknowledged writes after a full cluster restart.

**Status** — Initial project setup. The first milestone is to run three local processes over gRPC, elect a leader, terminate it, and observe the remaining pair elect a replacement.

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

With a C++20 compiler, CMake 3.20 or newer, and Ninja installed, run this from the repository root to configure a debug build.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
```

The current build checks the compiler configuration. Server and test targets are still to come.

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
