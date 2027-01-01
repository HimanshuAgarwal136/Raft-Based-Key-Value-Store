# Design decisions

## Fixed three-server membership

Two votes form a majority. With one server down, the remaining pair can still elect a leader if they can exchange messages. Four servers would require three votes and tolerate the same number of failures. Fixed membership keeps configuration changes outside the first release.

## Local cluster with Docker Compose

Three services run the same image with distinct node IDs. Service names give each process a stable address on the Compose network. The current network is shared by all three servers. The [target layout](STORE_DESIGN.md#network-layout) adds a separate client network so cutting peer links leaves the client path intact. All three nodes still share one physical host.

Automatic restarts stay disabled so a terminated leader stays down while the remaining pair elects a replacement.

## Per-node storage

Stage 1 includes durable term and vote storage so a restarted node can honor a vote it already granted. Deferring log storage keeps the first recovery scenario focused on elections.

Each service mounts a separate named volume at `/var/lib/raft`. Recreating a container with the same Compose project and volume preserves its files. The read-only configuration is shared, while each node owns its election state. Removing the volumes with `docker compose down -v` deletes that state.

Each node uses SQLite at `/var/lib/raft/raft.db`. SQLite runs inside the node and handles atomic disk updates without a separate database service. It allows one writer per file. Each node owns its file and serializes its own election updates. The [target schema](STORE_DESIGN.md#storage-and-restart) keeps the log in the same database so a term change and suffix replacement can commit together.

## Replication and recovery choices

The [repair protocol](STORE_DESIGN.md#follower-repair) skips a conflicting term when possible. One-index backoff is simpler, but a long divergent suffix can require one round trip per entry. One active data batch per follower trades some throughput for a single unambiguous cursor. Independent control heartbeats keep a slow transfer from blocking leader contact.

The [writer](STORE_DESIGN.md#one-transaction-at-a-time) distinguishes a confirmed rollback from an uncertain commit. Blindly repeating a deletion and append risks changing the log twice. Stop the affected node on ambiguity. A restart validates the actual durable state before rejoining. Missing volumes require operator intervention because a newly initialized voter could forget an earlier vote in the same term.

## Election write failures

The [store](src/raft_store.cpp) retries a failed election save once immediately with the same term and vote. Each attempt prepares a fresh statement. This gives a temporary failure a chance to clear without classifying SQLite errors. A permanent error or a conflicting vote also incurs a second attempt. The conditional update enforces the voting rules on both attempts.

If the second attempt fails, the store propagates the error. The server waits for the save before replying. A final failure ends the loop and the server exits with an error. Compose leaves the failed node down until a manual restart.

## Shared configuration at startup

Each process receives its own integer ID at startup and reads the same [raft.toml](raft.toml). Using IDs as TOML keys keeps addresses independent of file order. Each process keeps the parsed addresses and durations in memory to avoid reading a file on every timer reset. Changes take effect on restart.

The [configuration loader](src/cluster_config.cpp) requires IDs 1, 2 and 3 with distinct nonempty address strings. All three durations must be positive integer milliseconds. The heartbeat interval must be shorter than the minimum election timeout, and the minimum must be below the maximum. The loader throws on errors so startup can report the problem and exit before joining the cluster.

Each follower or candidate draws a fresh election timeout on each reset. The node draws uniformly from the inclusive range of integer milliseconds. This gives every deadline the same chance and helps break repeated split votes. A restarted node starts as a follower with a fresh timeout.

## First heartbeat after election

The candidate starts a new term when it begins the election. Once it wins a majority, it becomes leader in that same term and immediately calls `sendAppendEntries` for each peer, as specified in [Raft Figure 2, Leaders](https://raft.github.io/raft.pdf#page=4). The [Stage 1 request](src/append_entries.hpp) carries only the leader ID and term because all logs are empty. The [reply handler](ARCHITECTURE.md#heartbeat-replies) receives the sending term and peer identity along with the gRPC outcome on success.

## Monotonic deadlines

Each node needs one active deadline. Followers and candidates wait for an election. Leaders wait for a heartbeat. The [node](src/raft_node.cpp) schedules the deadline on a local monotonic clock. Nothing compares times between machines. The [loop](src/raft_event_loop.cpp) blocks on a condition variable until that deadline, a queued event or shutdown. There is no ticker thread, idle polling or tick queue.

The previous 100 ms counter rounded configured times and counted a long stall as one tick. For example, if 600 ms remained before an election and the loop stalled for 800 ms, counting one tick would still leave five ticks to wait. With a deadline, the election is already due on return. Handling it starts just one campaign. A late leader sends one round and schedules the next relative to the actual send. This avoids bursts at the cost of shifting the heartbeat schedule after a stall.

The [defaults](raft.toml) remain 100 ms between heartbeat rounds and 1,000–1,900 ms until an election. A valid heartbeat or granted vote starts a full new interval. A denial or stale heartbeat leaves the deadline alone. If a peer event and timeout are both ready, the existing random tie-break gives each an equal chance. After an event the loop reads the current deadline again. Selecting a valid heartbeat first can therefore supersede an overdue election. Random selection alone gives no strict bound on scheduling delay. The [full scheduler](STORE_DESIGN.md#initial-operating-limits) therefore allows at most one peer event before rechecking and servicing a still-due deadline.

## Reads and writes share the log

A disconnected leader may still believe it leads an older term. A local read could miss a write the connected majority already acknowledged. Ordering GET and PUT through the log lets both use the same commitment rule. Each read adds network traffic and grows the log.

## Server-side proposal forwarding

Applications can use ordinary generated gRPC stubs with any member, without maintaining a leader cache or handling redirects. The [receiving member](ARCHITECTURE.md#client-routing) owns the call through local application. This keeps routing in one server implementation across client languages. It costs an extra hop on a follower and can add catch-up time to the response. Assume A leads, B receives the request and C is healthy.

| Route | What happens | Cost and failure behavior |
| --- | --- | --- |
| Reject without a hint | B refuses before admission. The client tries configured endpoints. | Smallest server API. More failed attempts, especially during elections. |
| Leader hint and a client cache | B refuses before admission and identifies A if known. The client sends to A and remembers it. | Direct calls in steady state. Clients handle stale hints, unknown leaders and deadlines. |
| Explicit discovery | The client asks for the leader before sending an operation. | Useful for bootstrapping. Adds a round trip on discovery and leadership can change immediately afterward. |
| One-hop proxy | B keeps the RPC open and calls A's client service. A replies through B. | Clients can use any node. B retains two call contexts. A lost response on either hop can leave a committed PUT uncertain. Prevent loops and propagate deadlines. |
| **Forward a Raft proposal (selected)** | B sends a proposal to A and waits until B applies the committed entry. | Any member can receive calls. Requires origin and request correlation, bounded waiters and a path back through B's log. A and C can commit while B is slow. |
| Leader-aware gateway | A separate service tracks the leader and routes calls. | Centralizes routing for multiple client languages. Adds a hop and another component to keep available. An ordinary round-robin balancer cannot identify the leader. |

The [etcd Raft follower](https://github.com/etcd-io/raft/blob/v3.6.0/raft.go#L1628-L1640) can forward a proposal. The [originating server](https://github.com/etcd-io/etcd/blob/v3.6.5/server/etcdserver/v3_server.go#L717-L742) waits for the outcome. Its [linearizable reads](https://github.com/etcd-io/etcd/blob/v3.6.5/server/etcdserver/v3_server.go#L745-L801) use a confirmed read index and local application. This project orders GET through the log, so the receiving server captures the GET result when it applies that exact entry.

Forwarding handles leader discovery inside the cluster. It cannot keep a client connected to a dead endpoint. The client still needs a reachable member and a deadline. A definitive refusal before admission is distinct from an unknown outcome after submission. The first release leaves PUT resubmission to the caller.

Do not broadcast a PUT to find the leader. Across a leadership change, two copies can enter the log with another client's write between them. Repeating `PUT(x,1)` after someone else's `PUT(x,2)` would restore the older value. Reads also need just one committed proposal each.

## Defer a general failure simulator and benchmarking

The first release will focus on reproducible correctness tests for the three-node store. This keeps the election milestone focused on observable behavior. Reproducing unusual message orderings may take more manual work. Record the event sequences in [Testing](TESTING.md) so they can guide later simulator design.

## One Raft owner and one ordered writer

Concurrent clients should not compete with elections for the last place in a single queue. Keep bounded client admission separate from peer work. Limit outstanding uncommitted entries and bytes independently of live RPCs. Otherwise a partitioned leader can grow its log indefinitely as clients time out and free their request slots. A saturated leader must still process higher terms and replication results.

The election implementation makes a synchronous SQLite call before a vote leaves the process. Doing that on every GET and PUT would also block heartbeats and replies behind each commit. A separate ticker could wake up during the write, but it could not make the blocked Raft owner process anything.

The [full storage path](ARCHITECTURE.md#disk-operations-and-ownership) serializes immutable batches on one worker. A dedicated completion slot keeps disk outcomes independent of peer and client admission. One active write avoids concurrent suffix changes and out-of-order commits. Waiting for local durability before sending new entries sacrifices disk/network overlap and adds a disk wait to the replication path. It simplifies crash recovery and gives the leader a durable copy before counting itself. [Raft Figure 2](https://raft.github.io/raft.pdf#page=4)

Keep application on the Raft thread in small batches. A GET or PUT uses the in-memory map and no external I/O. A separate application thread would require another ordered queue and a way to correlate results after leadership changes. Revisit this if measured application time delays peer work.

## Asynchronous peer communication

The [loop](src/raft_event_loop.cpp) uses a bounded FIFO. The original single slot made each network worker wait for the Raft loop to take its event. A gRPC callback can now enqueue work and return while another peer waits for a disk write.

```mermaid
flowchart LR
    In[Incoming RPC] --> Server[gRPC server callback]
    Server --> Queue[Bounded event queue]
    Queue --> Loop[Single Raft loop]
    Loop -->|Finish incoming call| Reply[Reply to caller]
    Loop -->|Start calls| Client[PeerClient]
    Client --> A[Stub for A]
    Client --> C[Stub for C]
    A --> Done[Call completion callback]
    C --> Done
    Done --> Queue
```

The diagram shows node B. Each process serves the same two unary RPCs and reuses a channel and stub for each other member. gRPC schedules callbacks concurrently. Each callback posts a short event and returns promptly. A server call stays open until its handler finishes it. This requires tracking the lifetime of each call through cancellation and shutdown. [C++ callback API](https://grpc.io/docs/languages/cpp/callback/) · [gRPC performance guidance](https://grpc.io/docs/guides/performance/)

For example, B saves its self-vote and asks A and C for votes in parallel. A's reply can give B a majority while C's call is pending. The client tracks the destination and campaign term for vote replies. Raft processes a higher reply term first. A transport failure supplies no vote or replication acknowledgement. [Raft Figure 2 and §5.2](https://raft.github.io/raft.pdf#page=4)

### Keeping work bounded

An empty event queue can hide outstanding network work. For example, a leader can issue another heartbeat every 100 ms while a slow follower still owes it several replies. Each live call retains a context, a request and a response. Limiting only the queue length would leave that work outside the limit. Checking for room only after a call finishes could also force the node to discard a result carrying a higher term.

The [event loop](src/raft_event_loop.cpp) counts work by peer ID and message kind. Before sending to node 1, node 2 increments the corresponding counter for node 1. The [completion callback](src/grpc_peer_client.cpp) appends a handler when the call ends. The counter stays charged until dispatch removes the event, including on timeout. An outstanding call leaves the FIFO free for results from node 3. Separate vote and heartbeat counters let a new election proceed even if heartbeat capacity is exhausted.

The [server](src/raft_server.cpp) limits each peer to eight queued incoming requests. A full queue returns an overload error. The client reserves eight slots per peer for vote results and eight for heartbeat results. Each reservation covers both the outstanding call and its pending result. If all slots for one kind are taken, Raft skips that send and can try again on its next round. Calls have a [500 ms deadline](https://grpc.io/docs/guides/deadlines/). Messages have a 64 KiB limit in both directions.

For replication, reserve separate capacity for control traffic and one data batch per follower. A lagging C cannot consume B's allowance. Keep asynchronous unary calls for independently bounded batches. A stream could amortize setup but would also need explicit reconnect, resumption and flow control. Each unary retry can start from the last confirmed match without trusting the outcome of a timed-out call.

The [initial limits](STORE_DESIGN.md#initial-operating-limits) leave encoding space inside the RPC limit and cap retained work per node. They still need validation under load. No performance comparison with another store has been established.
