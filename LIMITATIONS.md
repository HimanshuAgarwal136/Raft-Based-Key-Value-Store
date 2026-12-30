# Limitations

The configuration library passed its [validation tests](TESTING.md#configuration-loader). All three [Compose services](TESTING.md#node-configuration-check) loaded their configuration and exited successfully. The checker opens no sockets. The node library builds with tick-driven elections, local handlers for vote and heartbeat requests and replies, and immediate and periodic heartbeat calls through the peer client interface.

The [event loop](src/raft_event_loop.cpp) builds with direct peer handoff. It still waits for externally posted ticks. Implementing the [100 ms deadline inside the loop](DESIGN_DECISIONS.md#separate-tick-and-peer-inputs) is pending. Runtime scheduling and handoff remain unverified. The server also needs peer communication, startup and shutdown wiring, log storage and client operations.

## First release

- Three fixed members require two connected servers to commit new operations.
- The log grows without compaction, so experiments need bounded workloads.
- A lost PUT reply can leave the client uncertain whether the write committed. Automatic retries and request deduplication are deferred together.
- Both GET and PUT require log replication. An isolated server cannot complete either operation alone.

The SQLite election store compiles and links. The one-shot configuration checker does not access the database. Saving and recovering election state on disk and voting across a real process restart still need verification.
