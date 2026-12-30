# Design decisions

## Fixed three-server membership

Two votes form a majority. With one server down, the remaining pair can still elect a leader if they can exchange messages. Four servers would require three votes and tolerate the same number of failures. Fixed membership keeps configuration changes outside the first release.

## Local cluster with Docker Compose

Three services will run the same image with distinct node IDs. Service names give each process a stable address on the Compose network. A separate network interface per container lets us isolate a running leader and reconnect it later. All three nodes still share one physical host.

Automatic restarts will stay disabled so a terminated leader stays down while the remaining pair elects a replacement.

## Per-node storage

Stage 1 includes durable term and vote storage so a restarted node can honor a vote it already granted. Deferring log storage keeps the first recovery scenario focused on elections.

Each service mounts a separate named volume at `/var/lib/raft`. Recreating a container with the same Compose project and volume preserves its files. The read-only configuration is shared, while each node owns its election state. Removing the volumes with `docker compose down -v` deletes that state.

Each node will use SQLite at `/var/lib/raft/raft.db`. SQLite runs inside the node and handles atomic disk updates without a separate database service. It allows one writer per file. Each node owns its file and will serialize its own election updates. The log can later use a separate table in the same database.

## Election write failures

A transient storage error can clear while the node is still running. If saving the term and vote fails with a transient error, the node will retry the same write once. While the save is unresolved, it must withhold the vote reply and avoid processing other Raft events against stale state.

If the retry fails or the initial error is permanent, the affected server will log the error and exit without replying. The remaining two servers can still form a majority. Compose leaves the failed node down until a manual restart.

The retry delay and eligible SQLite errors are still open. The current store throws on failure. Retry and server shutdown handling are pending.

## Shared configuration at startup

Each process will receive its own integer ID at startup and read the same [raft.toml](raft.toml). Using IDs as TOML keys keeps addresses independent of file order. Each process will keep the parsed addresses and durations in memory to avoid reading a file on every timer reset. Changes take effect on restart.

The [configuration loader](src/cluster_config.cpp) requires IDs 1, 2 and 3 with distinct nonempty address strings. All three durations must be positive integer milliseconds. The heartbeat interval must be shorter than the minimum election timeout, and the minimum must be below the maximum. The loader throws on errors so startup can report the problem and exit before joining the cluster.

The leader will send heartbeats every 75 ms. Each follower or candidate will draw a fresh election timeout uniformly from 150–300 ms on each reset. Randomizing helps break repeated split votes. A restarted node starts as a follower with a fresh deadline because a deadline saved before the crash could already have expired.

## Reads and writes share the log

A disconnected leader may still believe it leads an older term. A local read could miss a write the connected majority already acknowledged. Ordering GET and PUT through the log lets both use the same commitment rule. Each read adds network traffic and grows the log.

## Defer a general failure simulator and benchmarking

The first release will focus on reproducible correctness tests for the three-node store. This keeps the election milestone focused on observable behavior. Reproducing unusual message orderings may take more manual work. Record the event sequences in [Testing](TESTING.md) so they can guide later simulator design.

## Open question — concurrent election events

The concurrency model is undecided. The alternatives are mutex-protected handlers and a single event loop per node. Both must handle overlapping timeouts, heartbeats and vote requests consistently.
