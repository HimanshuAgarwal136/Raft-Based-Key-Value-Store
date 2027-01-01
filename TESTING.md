# Testing

## Configuration loader

Run `ctest --test-dir build -V` after [building](README.md#local-setup). The [configuration suite](tests/cluster_config_test.cpp) uses temporary files. It checks one valid configuration with reordered IDs and custom durations, then checks 32 invalid inputs. These cover missing files, malformed TOML, missing or mistyped fields, node membership, duplicate and empty addresses, and timing bounds.

Both Debug and Release builds passed all 33 cases locally. The suite runs in one process.

## Node configuration check

The original three-container configuration check passed with a rootless Docker engine. All three containers read the shared configuration and printed the same addresses as the host runs. Before cleanup, `docker compose ps -a` showed exit code 0 for each service.

| Service | Reported address | Exit code |
| --- | --- | --- |
| node1 | `node1:50051` | 0 |
| node2 | `node2:50052` | 0 |
| node3 | `node3:50053` | 0 |

The checker exits after selecting an address. The current [Compose demonstration](README.md#three-node-election) starts long-running gRPC servers instead.

## Election checks

Run `./build/raft_election_test` after [building](README.md#local-setup) with testing enabled. This standalone executable runs [15 node cases](tests/raft_node_test.cpp) with an in-memory SQLite store, a recording peer client and a controllable monotonic clock. A failed assertion prints its message and returns a nonzero exit code. The configuration suite runs separately through CTest.

The node cases passed with the deadline implementation. Two cases advance the clock without sleeping. A five-second pause triggers a single overdue action. When a valid heartbeat is handled first, the old election deadline cannot start a campaign. These cover the timer logic without simulating a disk failure.

### Process observations

Use the [three-server procedure](README.md#three-node-election) to repeat the election and leader stop. The original Compose run elected node 1 in term 1 and node 2 in term 2. In a separate local run of the deadline implementation, three native server processes used loopback addresses, the default timing settings and fresh individual databases. Node 2 led term 1 for four seconds of observation. After SIGTERM, nodes 1 and 3 agreed on node 1 as term 2 leader after about 1.53 seconds. Their roles remained stable for another three seconds. This was one graceful stop, with no crash or partition.

## Election checklist

- [x] Start three healthy nodes and observe one leader emerge.
- [x] Deliver regular heartbeats and verify leadership stays stable.
- [x] Stop the leader gracefully and observe the remaining majority elect a replacement.
- [ ] Kill the leader abruptly and observe the remaining majority elect a replacement.
- [ ] Stop two nodes before an election and verify the survivor cannot win.
- [ ] Force a split by expiring all three timers before delivering vote requests. Stagger the next timeouts and verify recovery.
- [x] Delay a granted vote until a later election and verify it cannot help win that election.
- [ ] Duplicate a vote reply and verify the set of voters stays the same. Inspect the tally because a self-vote and one peer already win in a three-node cluster.
- [x] Deliver a higher-term RPC reply and verify the node adopts that term and becomes a follower.
- [x] Deliver a stale heartbeat and verify rejection without postponing the election deadline.
- [ ] Isolate the leader and observe the connected pair elect a replacement.
- [ ] Heal the partition and verify the former leader steps down when it learns the higher term.
- [ ] Restart a node after it grants a vote and verify it refuses a different candidate in the same term. Check both [storage and voting behavior](#vote-recovery).

## Vote recovery

SQLite preserves committed changes in the database file. A restart also exercises how the process locates and loads that file. Record two observations separately.

1. **Storage:** Reopen the same database in a new process and compare the recovered term and vote with the saved pair.
2. **Voting:** Restart the node with its original volume. Verify that it rejects a different candidate in that term after recovering its vote.

## Partition trace

When A leads term 5 and becomes isolated, B can win term 6 with C's vote. A may still consider itself leader until it learns of the higher term. The test will track each node's role and term across the partition and verify at most one election winner per term.

## Reproducing failures

Record the starting state, timer events and message delivery order for each experiment. Include the seed if randomness is controllable. A general failure simulator is deferred beyond the first release.

The [first-release scenarios](README.md#planned-failure-tests) exercise the full service with concurrent clients.
