# Limitations

Only the build configuration exists. Elections, storage, networking and client operations still need implementation and validation.

## First release

- Three fixed members require two connected servers to commit new operations.
- The log grows without compaction, so experiments need bounded workloads.
- A lost PUT reply can leave the client uncertain whether the write committed. Automatic retries and request deduplication are deferred together.
- Both GET and PUT require log replication. An isolated server cannot complete either operation alone.

Early election experiments with simulated storage can exercise voting decisions across a simulated restart. Process crash recovery requires separate evidence with durable state.
