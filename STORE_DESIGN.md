# First-release implementation contracts

These decisions specify the target [architecture](ARCHITECTURE.md). The running servers implement elections and heartbeats only. Deploy the three members as a single protocol version. Do not mix the empty-log voting implementation with members that store entries.

## Client contract

Expose unary `KeyValue.Get` and `KeyValue.Put` on every member. The client supplies no Raft metadata. Use Protobuf `bytes` for keys and values. Compare keys byte for byte, including embedded zeroes. No Unicode normalization or case folding. A key is 1–1,024 bytes. A value is 0–32,768 bytes. PUT replaces the entire value.

| Call | Request fields in tag order, starting at 1 | Successful result |
| --- | --- | --- |
| Get | `key` | `bytes value = 1` at this GET's position in the committed log |
| Put | `key`, `optional bytes value` | Empty response after local application at the receiving member |

An explicitly empty value is valid. An omitted PUT value is invalid. Answer a missing GET with `NOT_FOUND` only after applying its committed entry. A later PUT in the same batch cannot change that result.

| Condition | gRPC result |
| --- | --- |
| Invalid key or value in a decoded request | `INVALID_ARGUMENT` |
| Message or admission budget exhausted | `RESOURCE_EXHAUSTED` |
| No known leader, destination no longer leads, shutdown or storage failure | `UNAVAILABLE` |
| Caller cancels or time runs out | `CANCELLED` or `DEADLINE_EXCEEDED` |

Use the shorter of the caller's remaining deadline and five seconds. Without a caller deadline, impose five seconds. Forward only the remaining budget. A transport error or deadline after submission can leave a PUT committed. Never automatically replay client operations or infer rejection from a status code alone. [gRPC status semantics](https://grpc.io/docs/guides/status-codes/)

### Origin and forwarding

The origin assigns `RequestId(node_id, boot_epoch, sequence)`. Increment and persist the node's boot epoch before accepting traffic. A single in-memory sequence starts at 1 each boot. Never wrap a counter. Stop on exhaustion. Only the origin retains the open client call. This identity correlates a result to a call, with no deduplication across submissions.

Register the waiter before local submission or a single asynchronous peer call to `ForwardProposal`. Disable retries and hedging for submissions. This RPC takes the command and returns an empty acceptance response. Only a leader may accept the forwarded operation. Admit forwarded work under the leader's proposal budget even though it arrives on the peer service. The response releases the forwarding call, never the client waiter. The origin returns the result when it applies the matching command. Application, cancellation and forwarding failure can race. The Raft owner removes the waiter once and ignores later completions for that ID. Only the waiter's lifetime ends on cancellation. Committed entries must still apply.

## Log and wire format

Use positive signed 64-bit indexes and entry terms to match SQLite INTEGER. The empty prefix has index and term zero and occupies no row. Term zero is also the initial server term. Use signed 32-bit member IDs 1–3. Reject negative numbers, invalid members, malformed commands and arithmetic overflow. Reject a batch that skips indexes or decreases entry terms, or carries an entry term beyond its leader's term.

- `LogEntry` contains index, term and command. Encode index, term and command at tags 1, 2 and 3. A command carries an optional request ID at tag 1 and a required choice of GET, PUT or a leader-generated no-op at tags 2, 3 and 4 respectively. GET and PUT carry the origin's request ID and reuse the client payload. The request ID uses tags 1–3 in the order above, with signed 64-bit epoch and sequence. A no-op has no request ID. The transport and SQLite adapters decode to the same C++ value types.
- Keep tags 1 and 2 in the [existing peer messages](src/raft.proto). Extend RequestVote with `last_log_index` (3) and `last_log_term` (4). The reply stays unchanged. Compare final term first, then index. If a newer candidate term arrives with a stale log, step down, durably adopt the term and clear the old vote, then deny the vote. Keep a running election deadline on denial. A former leader must arm a fresh election deadline because it previously had only a heartbeat deadline.
- Extend AppendEntries with `prev_log_index` (3), `prev_log_term` (4), repeated `entries` (5) and `leader_commit` (6). Extend the reply with optional `conflict_index` (3) and `conflict_term` (4). A success confirms exactly the prefix through `prev_log_index + entries.size()`. Retain the sent range, peer ID and term locally.
- Use proto3 optional fields for prefix indexes and terms, leader commit and vote freshness, and require their presence even when zero. Reject incomplete messages. A heartbeat is an empty AppendEntries with the same prefix checks.

### Follower repair

On election initialize each remote `matchIndex` to zero and `nextIndex` to the leader's last index plus one. Send an immediate heartbeat and append a current-term no-op. Probe the prefix at `nextIndex - 1` and send entries starting at `nextIndex` when available. On success advance the match through the acknowledged range and set `nextIndex` to that match plus one. Drive each follower independently, with a single outstanding repair probe or data batch per follower. Send the next batch on progress. Retry transport failures on a later heartbeat round without changing the confirmed match.

| Rejection reason | Follower returns | Leader's next attempt |
| --- | --- | --- |
| Missing preceding index | Last local index plus one, no conflict term | Start at that index |
| Wrong preceding term | Local term at that index and the first index of that term | Start after the last occurrence of that term in the leader's log, or at the returned first index if absent |

Process a higher reply term before any progress checks. Only the active probe or batch in the current leadership term can move a cursor. Clamp a backoff to at least `matchIndex + 1` and at most the rejected preceding index. A rejection contradicting a confirmed match signals a storage or protocol fault. Stop replication to that peer and surface the fault. Never reduce a confirmed match.

Treat the initial heartbeat at the leader's tail as a repair probe. While a probe or data transfer is outstanding, use the confirmed prefix for separate control heartbeats. These control replies never advance the cursor. Valid leader contact resets the follower's election deadline even if the prefix mismatches. A follower checks the prefix, keeps matching entries and replaces only a conflicting uncommitted suffix. A conflict at a committed index or different commands at the same index and term is a fatal invariant violation. Compare decoded commands. Never truncate on a short matching batch.

After persistence, advance follower commitment to the greater of its current commit point and the smaller of the leader's commit point and the last index covered by this call. The leader commits through the highest durable majority match from its own term. Apply committed entries in order. [Raft Figure 2 and §§5.3–5.4](https://raft.github.io/raft.pdf#page=4)

## Storage and restart

Use one SQLite file per member, rollback journal mode DELETE and `synchronous=EXTRA`. Keep the existing single-row `election_state` table and add two STRICT tables.

| Table | Columns and constraints |
| --- | --- |
| `node_meta` | Singleton `id INTEGER PRIMARY KEY` equal to 1, nonempty `cluster_id TEXT`, `member_id INTEGER` in 1–3, nonnegative `boot_epoch INTEGER` and `schema_version INTEGER` equal to 1. All fields required. |
| `raft_log` | `log_index INTEGER PRIMARY KEY` greater than zero, `term INTEGER NOT NULL` greater than zero, `command BLOB NOT NULL` containing one serialized command. |

The configuration supplies a stable cluster ID shared by all three members. Each volume binds to that ID and one member. Use an explicit fresh-cluster initialization step for three new stores. Existing election-only volumes require an explicit offline upgrade with all nodes stopped. Preserve the term and vote and initialize an empty log only for a verified election-only schema. Never recreate an individual lost voter or silently reset state. Volume loss and restoration of old backups are outside the first-release recovery model.

### One transaction at a time

The Raft owner submits an immutable batch with a local sequence number, expected durable tail index and term, optional new term/vote, optional first index to delete and consecutive entries to insert. The writer verifies the expected state and applies the changes in one `BEGIN IMMEDIATE` transaction. Never expose a replacement suffix between deletion and insertion. On commit, return the sequence and durable tail. The owner matches the completion to the active batch and rechecks current leadership before sending dependent messages.

Allow one retry for a transient busy error. Resubmit the batch only if the transaction never started or rollback is confirmed. If COMMIT returns `SQLITE_BUSY` with the transaction still active, spend that one retry on COMMIT itself. On ambiguity, invalid state, corruption or final failure, release no dependent success, stop the server and inspect the actual durable state on restart. Replaying a suffix deletion on an uncertain outcome is unsafe. This tightens the existing election-only retry rule for multi-statement batches. [SQLite transactions](https://sqlite.org/lang_transaction.html) · [Durability settings](https://sqlite.org/pragma.html#pragma_synchronous)

### Recovery sequence

1. Open the existing database [without creating a file](https://sqlite.org/c3ref/open.html). Verify write access, schema version, cluster and member identity, SQLite integrity and the election row. Confirm the log starts at 1 if nonempty, is contiguous, has valid commands and nondecreasing terms bounded by the saved term. Fail startup on an invalid store. Never guess a repair from a missing row.
2. Persist the new boot epoch. Restore the durable log in memory. Start as follower with a fresh randomized deadline, empty map and zero commit and applied indexes. Never infer commitment from the last row.
3. Reestablish the committed prefix through the new leader's committed no-op and subsequent AppendEntries. Replay through the known commit point. A client result always waits for earlier operations to apply. Emit structured progress on transitions with member, role, term, durable tail, commit index and applied index. Record when application reaches the known commit point. This alone cannot establish leadership or quorum.

## Initial operating limits

These are starting values for bounded workloads, with no claim of measured capacity. Enforce both byte and count limits, whichever binds first.

| Resource | Per-node policy |
| --- | --- |
| Elections and peer calls | Keep 100 ms heartbeats, randomized 1,000–1,900 ms elections, 500 ms vote and AppendEntries deadlines and the existing eight slots per peer per control category. |
| Replication and SQLite batches | Up to 32 entries and 48 KiB of encoded entries. Check the complete encoded RPC against 64 KiB. Flush available entries immediately without waiting to fill a batch. |
| Client admission | Up to 128 open operations and 2 MiB of encoded commands per origin. Charge queued and forwarded calls until completion. Reserve separate forwarding completion capacity before sending. Retain the forwarding reservation until dispatch even if the client cancels. Limit these calls to 128 and 2 MiB per origin as well. |
| Leader backlog | Up to 256 outstanding client proposals or 4 MiB of commands across queued, writing and unapplied work, including forwarded operations. Cancellation cannot release log capacity. Count inherited unapplied client entries before admitting new work. Reserve room for leadership no-ops and allow replica repair independently of client admission. |
| Scheduling | Deliver a waiting storage completion first. Recheck deadlines between turns. Rotate ready peer work, proposals and application, processing at most one peer event, one proposal batch and one application batch of up to 32 entries per round. Keep the random choice for a simultaneous peer event and deadline, but service a still-due deadline before a second peer event. |
| Disk stall | Suspend new leader proposals and heartbeats after 1,000 ms of continuous outstanding write time. Stop all new AppendEntries sends during the stall, including repair probes. A successful completion still needs a term and role check before resuming. |

Log size and map size still grow with the workload. These budgets limit work in progress. They do not replace compaction or a bound on total experiment size.

## Network layout

Use [two Compose bridge networks](https://docs.docker.com/compose/how-tos/networking/) with separate, non-overlapping subnets. Assign stable per-member addresses on each network. Bind the peer gRPC service only to its peer address and the client service only to its client address. Configure peer destinations exclusively from the peer network, including forwarded proposals. Avoid wildcard listeners and names that resolve on both networks. A workload driver joins only the client network.

To isolate a leader, [disconnect its peer network interface](https://docs.docker.com/reference/cli/docker/network/disconnect/) while leaving its client interface attached. Rejoin using the same peer address. The old leader can still receive a client call while the other two members elect a replacement. A failed client connection alone would not demonstrate the consensus property. This is a trusted single-host deployment with plaintext gRPC and no public ingress.
