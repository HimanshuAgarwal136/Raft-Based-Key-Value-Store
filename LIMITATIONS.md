# Limitations

The configuration library passed its [validation tests](TESTING.md#configuration-loader). All three [Compose services](TESTING.md#node-configuration-check) loaded their configuration and exited successfully. The checker opens no sockets. Peer communication, elections, log storage and client operations remain unimplemented.

## First release

- Three fixed members require two connected servers to commit new operations.
- The log grows without compaction, so experiments need bounded workloads.
- A lost PUT reply can leave the client uncertain whether the write committed. Automatic retries and request deduplication are deferred together.
- Both GET and PUT require log replication. An isolated server cannot complete either operation alone.

The SQLite store [recovered the term and vote](TESTING.md#vote-recovery) after closing and reopening a database in one process. The configuration checker does not access the database. Voting across a real process restart still needs verification.
