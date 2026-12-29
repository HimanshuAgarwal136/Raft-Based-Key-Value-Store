# Architecture

## Planned first release

Three independent C++20 processes will each own a Raft log, persistent term and vote, and an in-memory key-value map. The leader will replicate GET and PUT operations over gRPC. Each replica will apply committed operations in log order to reconstruct the same map.

## Stage 1 election state

Each node must retain its highest observed term (`currentTerm`) and the candidate it voted for in that term (`votedFor`, empty until it votes). Remembering both prevents a restarted node from voting for two different candidates in one term.

All logs are empty in Stage 1. With no entries to commit or apply, both `commitIndex` and `lastApplied` would stay at zero. The election design omits both fields and the log itself. Stage 2 introduces log freshness comparisons.
