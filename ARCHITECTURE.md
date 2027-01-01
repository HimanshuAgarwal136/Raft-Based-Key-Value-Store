# Architecture

## First-release design

Three independent processes have fixed membership. Each owns a SQLite database, an in-memory log view and a key-value map. Two servers form a majority. Today only the election path, heartbeat RPCs and durable term and vote are running. The following design also covers replication, concurrent clients and restart.

### Design status

The [running election implementation](#running-election-implementation) covers the first milestone. The remaining rows describe the target system. They identify decisions that still need a concrete interface or operational policy.

| Area | Established design | Remaining design work |
| --- | --- | --- |
| [Voting and replication](#elections-and-replica-repair) | Compare last log term and index, repair conflicting suffixes and track each follower separately. | Define the log entry format, extended peer messages and how a rejection tells the leader where to retry. |
| [Persistence](#disk-operations-and-ownership) | One ordered SQLite writer, one transaction in flight, durable acknowledgements. | Specify the log table, batch and completion records, and how to handle an uncertain transaction outcome before retrying a batch. |
| [Commit and recovery](#restart-and-recovery) | Commit a current-term entry on a durable majority and replay only the committed prefix. | Define startup checks for a missing or inconsistent log and how a node reports recovery progress. |
| [Client service](#client-routing) | Forward once to the leader, log GET and PUT, return the result at the originating member. | Define key and value encoding, missing-key and error responses, and how the origin avoids reusing request IDs across restarts. |
| [Capacity](DESIGN_DECISIONS.md#keeping-work-bounded) | Keep elections and replication independent of client admission. Bound pending calls, uncommitted bytes and work per turn. | Set concrete limits and validate the timing assumptions under concurrent requests and slow storage. |

The [five release scenarios](README.md#planned-failure-tests) also constrain deployment. In particular, a client must be able to reach the isolated former leader while that leader cannot reach either peer. The current [Compose file](compose.yaml) uses a single network. Disconnecting a container from its only network would leave the cause of a failed client call ambiguous. The client access path during a peer partition still needs to be specified.

### Inside one member

```mermaid
flowchart LR
    C[Client GET / PUT] --> G[Client gRPC service]
    G -->|bounded proposals| R[Single Raft owner]
    P[Other nodes] --> S[Peer gRPC service]
    S -->|requests| R
    R -->|outbound calls| T[Peer client]
    T --> P
    T -->|completions| R
    R -->|one ordered batch| W[Storage worker]
    W --> D[(Local SQLite)]
    D -->|commit or failure| W
    W -->|reserved completion| R
    R -->|committed entries in order| M[Key-value map]
    M -->|result at this index| G
    R -->|peer replies after persistence| S
```

### Client routing

Every member exposes the same unary GET and PUT service. An application can use a generated gRPC stub against any reachable member. The member that receives the call owns the response. If it leads, it proposes the operation locally. A follower forwards the proposal once to its known leader. [Routing trade-offs](DESIGN_DECISIONS.md#server-side-proposal-forwarding)

This example shows a PUT through B when A leads. A and C form the first durable majority. B can lag behind them.

```mermaid
sequenceDiagram
    participant Client
    participant B as B (follower)
    participant A as A (leader)
    participant C as C (follower)
    Client->>B: PUT(x, 1)
    B->>A: Forward proposal with origin and request ID
    A-->>B: Accepted for processing
    A->>A: Persist entry 42
    A->>C: AppendEntries including entry 42
    C-->>A: Stored through 42
    A->>A: Commit through 42
    A->>B: Replicate entry 42 and advertise commit through 42
    B->>B: Persist and apply through 42
    B-->>Client: PUT succeeded
```

The example shows one possible delivery order. A sends to both peers independently. B may receive the entry before it learns the commit point. Neither the forwarding acknowledgement nor receipt of an uncommitted entry completes the client call.

### From a client call to a result

1. Admit calls under a client budget separate from elections and replication. Bound bytes and outstanding operations at both the receiving member and leader. Reject overload before admission. Include the routing metadata and Protobuf envelope when checking whether one operation can fit in a replication message.
2. Before submitting, the receiving member registers the open RPC under an identifier unique across members and restarts. Carry that identifier in the proposal and replicated entry. The leader assigns the index and term. An index alone could match a replacement entry after a change of leader.
3. Persist the entry locally and replicate it to the other nodes. Count only durable matches. The leader advances `commitIndex` by majority for an entry from its current term. This also commits the preceding prefix. A majority holding an older entry alone is insufficient. [Raft §5.4.2](https://raft.github.io/raft.pdf#page=9)
4. Apply entries from `lastApplied + 1` through `commitIndex` in order. The Raft owner applies a bounded batch per turn, yielding to peers and timers between batches. Capture a GET result **at its log position**. For `PUT(x,1), GET(x), PUT(x,2)`, the GET returns 1 even if all three commit together.
5. Only the originating member completes the matching RPC, using the result it computed when applying that entry. Every member applies the entry even if no live call remains. The identifier connects one call to its result. A second client submission gets a new identifier and may execute again.

### Forwarding failures

- Learn the leader from valid AppendEntries and clear stale leader information when changing terms or starting a campaign. A candidate or follower without a known leader returns `UNAVAILABLE` before submission. Only a leader can accept a forwarded proposal. A stale destination refuses it without forwarding again.
- Keep the original deadline across forwarding and waiting for application. Hold the call asynchronously so the Raft loop can process the very messages needed to finish it. Keep forwarding capacity separate from vote and replication traffic.
- A term change alone does not establish whether a submitted operation committed. Never resubmit it automatically. A matching committed entry can still complete a live call in a later term. On cancellation, deadline expiry, shutdown or terminal failure, release the call exactly once. A late result cannot complete another call.
- If B loses connectivity after forwarding, A and C can still commit the PUT. The caller may time out before B catches up. A missing response leaves the write outcome uncertain.

An isolated former leader can still accept proposals until it hits a limit. It cannot commit those new proposals alone. Keeping client admission separate and servicing peer traffic between batches lets elections and replication continue when clients are busy.

### Elections and replica repair

Compare the candidate's last log term first and its last index only on a tie. A higher election term still advances the receiver's term even when log freshness prevents a vote. The current empty-log protocol needs these additional fields before nodes can have different logs. [Raft §5.4.1](https://raft.github.io/raft.pdf#page=8)

Each leader tracks `nextIndex` (where to try next) and `matchIndex` (the highest confirmed match) independently for each follower. Keep one data batch in flight per follower initially, leaving separate capacity for heartbeats. Limit the encoded batch by bytes. A timeout must free the batch for retry without asserting anything about the follower's log.

- Correlate each result with its peer, sending term and the exact range sent. Check higher terms first. Ignore stale successes and failures for progress. Advance a match only through the acknowledged range. A delayed rejection cannot undo a newer match.
- Check the preceding index and term even for empty AppendEntries. Valid leader contact resets the election timer even if the prefix mismatches. Reject the mismatch so the leader can probe earlier. Never truncate a suffix merely because a request was short.
- On the first conflicting entry, replace the uncommitted suffix atomically. Acknowledge only after persistence. Advance the follower's commit point monotonically, at most through the prefix verified by that request and at most to the leader's advertised commit point. [Raft Figure 2](https://raft.github.io/raft.pdf#page=4)

### Disk operations and ownership

One Raft thread owns the protocol state, committed prefix, pending clients and map. gRPC workers only translate RPCs and post events. The first-release design adds one storage worker per node. After startup it alone uses the SQLite connection. It receives immutable changes and reports success or failure to the Raft thread. It never sends an RPC or edits the map.

| Transition | What must be durable before it becomes visible |
| --- | --- |
| Campaign | New term and self-vote before sending RequestVote |
| Grant or repeat a vote | Term and vote before replying, including a duplicate during a write |
| Learn a higher term | New term and cleared vote, or the new vote if granted, before replying in that term |
| Append or repair | Matching prefix and all accepted entries through the acknowledged index before success |
| Propose a client operation | Leader's local entry before replication, then a durable majority and ordered application before client success |

Use one outstanding SQLite transaction per node. Batch consecutive proposals within a byte limit. In the same database as the election row, store log entries by index with term and command. Make suffix deletion, replacement and any associated term change atomic. Keep a read-only view of durable entries available to the Raft owner while the worker writes. Never use that view to acknowledge an entry affected by a pending suffix change. The bounded workload makes this extra memory acceptable.

1. Reserve a completion slot before submitting a write. Never let client or peer overload block delivery of that outcome. The loop sleeps until a deadline or work, including completions. Service completed writes first, then give peer events, expired deadlines, proposals and application batches bounded turns.
2. Keep pending changes distinct from durable state. Defer decisions that need the pending result, including another election or a vote based on a changing log. Bound deferred work within the original admission budgets. Keep just one overdue timeout. Do not spin on an expired deadline while its action depends on disk.
3. Observe a higher term immediately, stop leading and remember the highest term seen. Serialize its persistence after any active transaction. Recheck the role and term before releasing dependent actions. A late successful self-vote must never launch a superseded campaign. Fail obsolete RPCs without reporting undurable state.
4. During a local proposal write, a leader can still send heartbeats referring only to its durable prefix and known commit point. If the outstanding write lasts a minimum election timeout, suspend new proposals and heartbeats so a stalled leader cannot indefinitely prevent replacement. Resume only after processing completion and rechecking term and role. This trades possible extra elections during long stalls for progress on the healthy pair.
5. On a permanent write failure, stop admission, fail pending calls without acknowledging the change and terminate the affected server. During graceful shutdown, stop accepting work, finish or cancel retained calls exactly once and join the worker before destroying the store. Recover from the actual SQLite state on restart.

The election-only implementation below still persists changes on the Raft thread. Introduce this worker with the first replicated entries. The timing change alone cannot make a blocking disk operation asynchronous.

### Restart and recovery

Load the term, vote and durable log before admitting traffic. Start as a follower with a fresh deadline. A database may contain an uncommitted suffix, so replaying every stored PUT on startup would expose speculative data.

Keep `commitIndex`, `lastApplied` and the map volatile. After election, append a no-op in the new term. Committing it establishes a committed prefix even after a simultaneous restart with no new client writes. Followers learn that boundary through AppendEntries. Rebuild each map by applying only the known committed prefix, starting at index 1. No client result can skip earlier entries. This costs one log entry per leadership change and replay time proportional to the committed log. [Raft §8](https://raft.github.io/raft.pdf#page=13)

The first release assumes bounded workloads, a trusted local network and intact per-node volumes. A single Compose host can demonstrate process failures but cannot tolerate loss of that host. Snapshots, log compaction, membership changes, optimized reads and automatic client retries are outside this design.

## Running election implementation

### Peer RPCs

[`RaftPeer`](src/raft.proto) defines two unary RPCs. A candidate calls `RequestVote` to collect a vote. A leader calls `AppendEntries` to send a heartbeat. Each call has one request and one reply.

The [build](CMakeLists.txt) generates the message classes, client stub and server interface in the `raft_proto` library. The election logic uses its own C++ structs so it can run independently of the transport. [PeerService](src/peer_service.cpp) and [GrpcPeerClient](src/grpc_peer_client.cpp) translate between those structs and generated messages.

### Dispatching events

Each [server](src/raft_server.cpp) owns one [event loop](src/raft_event_loop.cpp). Concurrent gRPC callbacks post requests and completions into a bounded FIFO. Only the loop thread modifies Raft state. It waits on a condition variable until a message, its active deadline or shutdown. It releases the queue mutex before each handler so callbacks can enqueue work during a SQLite write. See [deadline scheduling](DESIGN_DECISIONS.md#monotonic-deadlines).

For example, a vote request stays open while the callback returns to gRPC. The loop checks cancellation, evaluates the request, persists any change to the term or vote, fills in the response and finishes the RPC. The server rejects excess requests from a peer with `RESOURCE_EXHAUSTED`.

SIGINT and SIGTERM stop admission and wake the loop. Queued requests receive `UNAVAILABLE`. A selected handler can finish. A permanent storage error ends the loop and fails the affected RPC. On shutdown the process joins the loop, shuts down the server and drains outgoing calls before destroying the loop and store.

### Outgoing vote requests

The server passes its [peer client](src/grpc_peer_client.cpp) to the Raft node by reference. The client reuses one channel and stub for each other node. After saving its self-vote, the candidate starts an asynchronous request to each peer. It can win with the first valid grant while the other call is still pending.

Each outgoing call reserves space for its completion. The callback enqueues the result with the peer ID. The loop frees the reservation on dispatch, even on timeout. A failed call contributes no vote. A granted vote must match the original request term and the current campaign. [Capacity and deadlines](DESIGN_DECISIONS.md#keeping-work-bounded)

### Counting votes and becoming leader

The vote and heartbeat reply handlers each check the term before considering the node's role. Both call `becomeFollower` on a higher term. Even a delayed rejection can make a leader step down. The node saves the higher term with an empty vote, becomes a follower and clears its tally. A former leader starts a fresh election timer. Followers and candidates keep their running timers.

Only a candidate counts grants from configured peers in its current term. A self-vote and one peer grant form a majority in the three-node cluster. The winner becomes leader and calls `PeerClient::sendAppendEntries` for both peers immediately. Further grants in that term cannot trigger the transition again.

### Receiving heartbeats

The local [`handleAppendEntries`](src/raft_node.cpp) method rejects a stale heartbeat with the receiver's current term and leaves the timer alone. For a higher term, the receiver first saves the new term and an empty vote together in SQLite. For an equal term, it retains its vote. In both accepted cases it becomes a follower, clears the campaign tally, sets a fresh election deadline and returns its current term with `success = true`.

For example, a candidate that voted for itself in term 5 can accept a term 5 heartbeat from the winner. It must remember its self-vote so it cannot grant another candidate a vote in term 5.

### Heartbeat replies

The [client callback](src/grpc_peer_client.cpp) carries the destination ID and original request term alongside the reply. The receiving server sends only its term and success flag. The Raft owner ignores results attributed to itself or an unknown peer. For a configured peer, a higher reply term forces a step down even when the request was sent in an earlier campaign. An equal or lower term leaves the timer alone. Tracking the actual range acknowledged will start with replication.

### Stage 1 election state

Each server owns one [RaftNode](src/raft_node.hpp). Its role defaults to follower. It keeps a single monotonic deadline in memory. During a campaign, `votesReceived` tracks voter IDs so duplicate replies can count once. This set is separate from `votedFor`, which records the node's own vote.

When a follower or candidate reaches its timeout, [`startElection()`](src/raft_node.cpp) saves the next term and a self-vote together in SQLite. Only after that save succeeds does it become a candidate, replace the previous tally with its self-vote, reset the timer and request votes from both peers. If the candidate times out again, the same sequence starts a new term. Leaders ignore election timeouts.

Each node must retain its highest observed term (`currentTerm`) and the candidate it voted for in that term (`votedFor`, empty until it votes). Remembering both prevents a restarted node from voting for two different candidates in one term.

The [RaftNode constructor](src/raft_node.cpp) keeps a reference to the server's store, loads the term and vote together, and draws the first election timeout from the configured range. If loading fails, construction fails.

The local `handleRequestVote` method rejects older terms and conflicting votes in the current term. A higher term makes the node step down to follower and clear the votes it collected. The node saves a new term and vote together before granting the request. A repeated request from the same candidate in the same term receives another grant without a database write. Each grant draws a fresh timeout starting when the grant is processed. A rejection leaves the timer alone.

The [SQLite store](src/raft_store.cpp) uses one row per database. Its row ID of 1 identifies the election record. The candidate ID lives in `voted_for`. A new database starts at term 0 with a NULL vote. One conditional UPDATE writes both fields together. A higher term can start with an empty vote or a vote for a candidate. In the same term, an existing vote can only be repeated. The store raises an exception on a rejected update or database error. A node must complete the save before granting the vote.

All logs are empty in Stage 1. With no entries to commit or apply, both `commitIndex` and `lastApplied` would stay at zero. The election design omits both fields and the log itself. Stage 2 introduces log freshness comparisons. Each peer will later persist its own copy of the replicated log in the same local store as its term and vote.
