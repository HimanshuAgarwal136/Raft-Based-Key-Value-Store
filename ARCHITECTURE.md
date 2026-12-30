# Architecture

## Planned first release

Three independent C++20 processes will each own a Raft log, persistent term and vote, and an in-memory key-value map. The leader will replicate GET and PUT operations over gRPC. Each replica will apply committed operations in log order to reconstruct the same map.

## Stage 1 election state

Each server will own one [RaftNode](src/raft_node.hpp). Its role defaults to follower. The node keeps election and heartbeat deadlines in memory. During a campaign, `votesReceived` tracks voter IDs so duplicate replies count once. This set is separate from `votedFor`, which records the node's own vote.

Each node must retain its highest observed term (`currentTerm`) and the candidate it voted for in that term (`votedFor`, empty until it votes). Remembering both prevents a restarted node from voting for two different candidates in one term.

The server owns the store and must keep it alive for the lifetime of the node. The [RaftNode constructor](src/raft_node.cpp) keeps a reference to the store and loads the term and vote together. If loading fails, construction fails. The node will save both fields together before replying to a vote request that changes them. The same local store will later hold that node's log. Each peer will replicate entries through Raft and write its own copy.

The [SQLite store](src/raft_store.cpp) uses one row per database. Its row ID of 1 identifies the election record. The candidate ID lives in `voted_for`. A new database starts at term 0 with a NULL vote. One conditional UPDATE writes both fields together. A higher term can start with an empty vote or a vote for a candidate. In the same term, an existing vote can only be repeated. The store raises an exception on a rejected update or database error. A node must complete the save before granting the vote.

All logs are empty in Stage 1. With no entries to commit or apply, both `commitIndex` and `lastApplied` would stay at zero. The election design omits both fields and the log itself. Stage 2 introduces log freshness comparisons.
