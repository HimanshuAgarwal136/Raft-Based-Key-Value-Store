# Architecture

## Planned first release

Three independent C++20 processes will each own a Raft log, persistent term and vote, and an in-memory key-value map. The leader will replicate GET and PUT operations over gRPC. Each replica will apply committed operations in log order to reconstruct the same map.

## Peer RPCs

[`RaftPeer`](src/raft.proto) defines two unary RPCs. A candidate calls `RequestVote` to collect a vote. A leader calls `AppendEntries` to send a heartbeat. Each call has one request and one reply.

The [build](CMakeLists.txt) generates the message classes, client stub and server interface in the `raft_proto` library. The election logic uses its own C++ structs so it can run independently of the transport. The planned network layer will convert between those structs and the generated classes.

## Dispatching events

Each node will use multiple network workers for incoming RPCs. While one worker waits for a vote decision, another can offer a heartbeat or vote request through the same handoff slot. Only the Raft loop updates election state.

The server will run one [`RaftEventLoop`](src/raft_event_loop.hpp) per node. [`run()`](src/raft_event_loop.cpp) tracks the next 100 ms deadline, calls `RaftNode::tick()`, handles peer messages and writes election state through `RaftStore` on the same thread. It waits on a condition variable until the deadline, a network handoff or shutdown. [Timing and handoff decisions](DESIGN_DECISIONS.md#separate-tick-and-peer-inputs) · [Implementation status](LIMITATIONS.md)

The loop releases the mutex before running a handler, so a network worker can offer a message during a SQLite write. For example, a worker can offer a vote request through `handOffPeerEvent()`. The handoff completes when the loop takes the handler. The handler must own its request and call `RaftNode::handleRequestVote()` on the loop thread. The server can reply once the node returns its decision.

`stop()` wakes the loop and waiting network workers. Any handler already selected can finish. If a handler throws, the loop stops and propagates the exception to the server. The server must join the workers before destroying the loop.

## Outgoing vote requests

The server will own one [PeerClient](src/peer_client.hpp) and pass it to the node by reference. The client and store must both outlive the node.

[`RaftNode`](src/raft_node.cpp) chooses the recipients and calls `sendRequestVote` once per peer. Keeping the loop in the node lets it send the same vote request to both peers today and choose different log entries for each peer during replication.

`PeerClient` takes a copy of each request and must return without waiting for a reply so a slow peer cannot delay the next send. The planned gRPC client will manage connections and timeouts. Pending replies will wait in the network layer until [handoff to the event loop](DESIGN_DECISIONS.md#separate-tick-and-peer-inputs). The loop will pass each vote reply and its peer ID to `RaftNode::handleRequestVoteReply`.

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

Each server will own one [RaftNode](src/raft_node.hpp). Its role defaults to follower. The node keeps the election counter and timeout in memory. During a campaign, `votesReceived` tracks voter IDs so duplicate replies can count once. This set is separate from `votedFor`, which records the node's own vote.

When a follower or candidate reaches its timeout, [`startElection()`](src/raft_node.cpp) saves the next term and a self-vote together in SQLite. Only after that save succeeds does it become a candidate, replace the previous tally with its self-vote, reset the timer and request votes from both peers. If the candidate times out again, the same sequence starts a new term. Leaders ignore election timeouts.

Each node must retain its highest observed term (`currentTerm`) and the candidate it voted for in that term (`votedFor`, empty until it votes). Remembering both prevents a restarted node from voting for two different candidates in one term.

The [RaftNode constructor](src/raft_node.cpp) keeps a reference to the server's store, loads the term and vote together, and draws the first election timeout from the configured range. If loading fails, construction fails.

The local `handleRequestVote` method rejects older terms and conflicting votes in the current term. A higher term makes the node step down to follower and clear the votes it collected. The node saves a new term and vote together before granting the request. A repeated request from the same candidate in the same term receives another grant without a database write. Each grant resets the election counter and draws a fresh timeout. A rejection leaves the timer alone.

The [SQLite store](src/raft_store.cpp) uses one row per database. Its row ID of 1 identifies the election record. The candidate ID lives in `voted_for`. A new database starts at term 0 with a NULL vote. One conditional UPDATE writes both fields together. A higher term can start with an empty vote or a vote for a candidate. In the same term, an existing vote can only be repeated. The store raises an exception on a rejected update or database error. A node must complete the save before granting the vote.

All logs are empty in Stage 1. With no entries to commit or apply, both `commitIndex` and `lastApplied` would stay at zero. The election design omits both fields and the log itself. Stage 2 introduces log freshness comparisons. Each peer will later persist its own copy of the replicated log in the same local store as its term and vote.
