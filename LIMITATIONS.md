# Limitations

The three-node cluster runs elections and heartbeat-only AppendEntries. Each node persists its term and vote in SQLite. The initial Compose demonstration covered startup, stable leadership and replacement after a leader stop. Crash recovery, network partitions and behavior under sustained overload still need verification.

Peer RPCs use plaintext gRPC on a trusted local network. The receiver checks the claimed node ID against fixed membership. Authentication and encryption are outside the trusted local first release. The loop checks a monotonic deadline after each event. A synchronous SQLite write can still delay that check and all incoming RPCs. The [ordered storage worker](ARCHITECTURE.md#disk-operations-and-ownership) is part of the replication design and has yet to be implemented.

## Implementing the store

Voting assumes empty logs. Log freshness checks, replication, commitment, recovery of log entries and the client GET and PUT service are pending.

## First release

- Restart assumes intact per-member storage. [Recovery](STORE_DESIGN.md#recovery-sequence) does not replace a lost database or restore an older backup.
- Three fixed members require two connected servers to commit new operations.
- A call through a lagging follower can time out while the other two members make progress. The caller still needs a reachable endpoint.
- The log grows without compaction, so experiments need bounded workloads.
- A lost PUT reply can leave the client uncertain whether the write committed. Automatic retries and request deduplication are deferred together.
- Both GET and PUT require log replication. An isolated server cannot complete either operation alone.
