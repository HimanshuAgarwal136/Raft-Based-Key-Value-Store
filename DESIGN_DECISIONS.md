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

The [store](src/raft_store.cpp) retries a failed election save once immediately with the same term and vote. Each attempt prepares a fresh statement. This gives a temporary failure a chance to clear without classifying SQLite errors. A permanent error or a conflicting vote also incurs a second attempt. The conditional update enforces the voting rules on both attempts.

If the second attempt fails, the store propagates the error. The planned server will withhold the reply while saving, serialize other Raft events behind the write, and log the error and exit on final failure. Compose leaves the failed node down until a manual restart.

## Shared configuration at startup

Each process will receive its own integer ID at startup and read the same [raft.toml](raft.toml). Using IDs as TOML keys keeps addresses independent of file order. Each process will keep the parsed addresses and durations in memory to avoid reading a file on every timer reset. Changes take effect on restart.

The [configuration loader](src/cluster_config.cpp) requires IDs 1, 2 and 3 with distinct nonempty address strings. All three durations must be positive integer milliseconds. The heartbeat interval must be shorter than the minimum election timeout, and the minimum must be below the maximum. The loader throws on errors so startup can report the problem and exit before joining the cluster.

Each follower or candidate draws a fresh election timeout on each reset. The node rounds both configured bounds up to whole ticks, then draws uniformly from the inclusive tick range. This gives every deadline the same chance and helps break repeated split votes. A restarted node starts as a follower with a fresh timeout.

## First heartbeat after election

The candidate starts a new term when it begins the election. Once it wins a majority, it becomes leader in that same term and immediately calls `sendAppendEntries` for each peer, as specified in [Raft Figure 2, Leaders](https://raft.github.io/raft.pdf#page=4). The [Stage 1 request](src/append_entries.hpp) carries only the leader ID and term because all logs are empty. The [local reply handler](ARCHITECTURE.md#heartbeat-replies) can process the returned term. Network delivery is pending.

## Periodic ticks for Raft timers

Each call to [`RaftNode::tick()`](src/raft_node.cpp) represents 100 ms. The [cluster configuration](raft.toml) uses a heartbeat every tick and an election threshold of 10 through 19 ticks (1,000–1,900 ms). These match [etcd's default timing](https://github.com/etcd-io/etcd/blob/v3.7.5/server/embed/config.go#L486-L487) and [Raft's randomized threshold](https://github.com/etcd-io/raft/blob/v3.7.0/raft.go#L1934-L1943). With timely dispatch, the loop processes 10 ticks per second. The longer timeout gives a busy follower more time to hear from its leader and delays failover when the leader dies.

A candidate can accumulate ticks while waiting for votes. On winning, it resets the election counter to zero once. The leader branch of `tick()` returns before that counter can advance. Only the heartbeat counter advances while the node leads. It resets after each round of sends to both peers.

The election counter starts at zero on startup and when a tick triggers an election. A vote grant or an accepted heartbeat resets it to -1 because either can fall between ticks. The next tick brings the counter to zero. With evenly spaced ticks, this avoids counting a partial interval as a full one at the cost of up to 100 ms of extra waiting.

## Reads and writes share the log

A disconnected leader may still believe it leads an older term. A local read could miss a write the connected majority already acknowledged. Ordering GET and PUT through the log lets both use the same commitment rule. Each read adds network traffic and grows the log.

## Defer a general failure simulator and benchmarking

The first release will focus on reproducible correctness tests for the three-node store. This keeps the election milestone focused on observable behavior. Reproducing unusual message orderings may take more manual work. Record the event sequences in [Testing](TESTING.md) so they can guide later simulator design.

## One Raft event loop per node

The [Raft event loop](src/raft_event_loop.cpp) owns each node's timing, role, term and votes. It handles one event at a time and calls SQLite synchronously. This keeps the vote decision and its durable write together. A slow write delays both messages and ticks.

## Separate tick and peer inputs

The loop uses `std::chrono::steady_clock` to set the first deadline one [tick interval](src/raft_node.hpp) after `run()` starts. A timed condition-variable wait lets a network worker wake it early for a peer message. Processing a message preserves the deadline so a continuous stream of traffic cannot keep pushing the next tick into the future.

After a stall, the loop delivers one overdue tick and skips to the first future deadline on the original schedule. For example, if the next tick was due at 100 ms and a SQLite write finishes at 450 ms, the loop delivers one tick and schedules the next for 500 ms. This avoids replaying a backlog immediately after a fresh heartbeat. A stalled follower may take longer to detect a failed leader.

Pending vote requests, heartbeats and replies stay in the network layer. A worker offers one event and waits for the loop to take it. This keeps the peer backlog in one place and avoids maintaining a second synchronized FIFO inside Raft.

When the deadline is due and a peer message is ready, the loop chooses either input with equal probability. A heartbeat can reset the election counter first, or the tick can trigger an election first.
