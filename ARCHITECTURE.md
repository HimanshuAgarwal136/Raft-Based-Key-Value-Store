# Architecture

## Planned first release

Three independent C++20 processes will each own a Raft log, persistent term and vote, and an in-memory key-value map. The leader will replicate GET and PUT operations over gRPC. Each replica will apply committed operations in log order to reconstruct the same map.

## Peer RPCs

[`RaftPeer`](src/raft.proto) defines two unary RPCs. A candidate calls `RequestVote` to collect a vote. A leader calls `AppendEntries` to send a heartbeat. Each call has one request and one reply.

The [build](CMakeLists.txt) generates the message classes, client stub and server interface in the `raft_proto` library. The election logic uses its own C++ structs so it can run independently of the transport. [PeerService](src/peer_service.cpp) and [GrpcPeerClient](src/grpc_peer_client.cpp) translate between those structs and generated messages.

## Dispatching events

Each [server](src/raft_server.cpp) owns one [event loop](src/raft_event_loop.cpp). Concurrent gRPC callbacks post requests and completions into a bounded FIFO. Only the loop thread modifies Raft state. It waits on a condition variable until a message, the next tick or shutdown. It releases the queue mutex before each handler so callbacks can enqueue work during a SQLite write. See [tick scheduling](DESIGN_DECISIONS.md#separate-tick-and-peer-inputs).

For example, a vote request stays open while the callback returns to gRPC. The loop checks cancellation, evaluates the request, persists any change to the term or vote, fills in the response and finishes the RPC. The server rejects excess requests from a peer with `RESOURCE_EXHAUSTED`.

SIGINT and SIGTERM stop admission and wake the loop. Queued requests receive `UNAVAILABLE`. A selected handler can finish. A permanent storage error ends the loop and fails the affected RPC. On shutdown the process joins the loop, shuts down the server and drains outgoing calls before destroying the loop and store.

## Outgoing vote requests

The server passes its [peer client](src/grpc_peer_client.cpp) to the Raft node by reference. The client reuses one channel and stub for each other node. After saving its self-vote, the candidate starts an asynchronous request to each peer. It can win with the first valid grant while the other call is still pending.

Each outgoing call reserves space for its completion. The callback enqueues the result with the peer ID. The loop frees the reservation on dispatch, even on timeout. A failed call contributes no vote. A granted vote must match the original request term and the current campaign. [Capacity and deadlines](DESIGN_DECISIONS.md#keeping-work-bounded)

## Counting votes and becoming leader

The vote and heartbeat reply handlers each check the term before considering the node's role. Both call `becomeFollower` on a higher term. Even a delayed rejection can make a leader step down. The node saves the higher term with an empty vote, becomes a follower and clears its tally. A former leader starts a fresh election timer. Followers and candidates keep their running timers.

Only a candidate counts grants from configured peers in its current term. A self-vote and one peer grant form a majority in the three-node cluster. The winner becomes leader and calls `PeerClient::sendAppendEntries` for both peers immediately. Further grants in that term cannot trigger the transition again.

## Receiving heartbeats

The local [`handleAppendEntries`](src/raft_node.cpp) method rejects a stale heartbeat with the receiver's current term and leaves the timer alone. For a higher term, the receiver first saves the new term and an empty vote together in SQLite. For an equal term, it retains its vote. In both accepted cases it becomes a follower, clears the campaign tally, resets the election counter to -1 and returns its current term with `success = true`.

For example, a candidate that voted for itself in term 5 can accept a term 5 heartbeat from the winner. It must remember its self-vote so it cannot grant another candidate a vote in term 5.

## Heartbeat replies

Each handler owns its term comparison so `AppendEntries` replies can later update replication progress for individual peers independently of vote counting. Both handlers must continue to honor higher terms even after a role change.

In Stage 1, `handleAppendEntriesReply` only needs the reply term because all logs are empty. Equal and older terms leave the role and timers untouched. A higher term makes the node step down even if the peer rejected the heartbeat. Subsequent ticks follow the follower path. Requests already sent can still arrive, so the node checks the term of each delayed reply regardless of its current role.

## Stage 1 election state

Each server owns one [RaftNode](src/raft_node.hpp). Its role defaults to follower. The node keeps the election counter and timeout in memory. During a campaign, `votesReceived` tracks voter IDs so duplicate replies can count once. This set is separate from `votedFor`, which records the node's own vote.

When a follower or candidate reaches its timeout, [`startElection()`](src/raft_node.cpp) saves the next term and a self-vote together in SQLite. Only after that save succeeds does it become a candidate, replace the previous tally with its self-vote, reset the timer and request votes from both peers. If the candidate times out again, the same sequence starts a new term. Leaders ignore election timeouts.

Each node must retain its highest observed term (`currentTerm`) and the candidate it voted for in that term (`votedFor`, empty until it votes). Remembering both prevents a restarted node from voting for two different candidates in one term.

The [RaftNode constructor](src/raft_node.cpp) keeps a reference to the server's store, loads the term and vote together, and draws the first election timeout from the configured range. If loading fails, construction fails.

The local `handleRequestVote` method rejects older terms and conflicting votes in the current term. A higher term makes the node step down to follower and clear the votes it collected. The node saves a new term and vote together before granting the request. A repeated request from the same candidate in the same term receives another grant without a database write. Each grant resets the election counter and draws a fresh timeout. A rejection leaves the timer alone.

The [SQLite store](src/raft_store.cpp) uses one row per database. Its row ID of 1 identifies the election record. The candidate ID lives in `voted_for`. A new database starts at term 0 with a NULL vote. One conditional UPDATE writes both fields together. A higher term can start with an empty vote or a vote for a candidate. In the same term, an existing vote can only be repeated. The store raises an exception on a rejected update or database error. A node must complete the save before granting the vote.

All logs are empty in Stage 1. With no entries to commit or apply, both `commitIndex` and `lastApplied` would stay at zero. The election design omits both fields and the log itself. Stage 2 introduces log freshness comparisons. Each peer will later persist its own copy of the replicated log in the same local store as its term and vote.
