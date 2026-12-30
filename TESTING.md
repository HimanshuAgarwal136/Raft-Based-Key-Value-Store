# Testing

## Configuration loader

Run `ctest --test-dir build -V` after [building](README.md#local-setup). The [configuration suite](tests/cluster_config_test.cpp) uses temporary files. It checks one valid configuration with reordered IDs and custom durations, then checks 32 invalid inputs. These cover missing files, malformed TOML, missing or mistyped fields, node membership, duplicate and empty addresses, and timing bounds.

Both Debug and Release builds passed all 33 cases locally. The suite runs in one process.

## Node configuration check

The [three-node check](README.md#three-node-configuration-check) passed with a rootless Docker engine. All three containers read the shared configuration and printed the same addresses as the host runs. Before cleanup, `docker compose ps -a` showed exit code 0 for each service.

| Service | Reported address | Exit code |
| --- | --- | --- |
| node1 | `node1:50051` | 0 |
| node2 | `node2:50052` | 0 |
| node3 | `node3:50053` | 0 |

The checker exits after selecting an address. Service discovery and RPC delivery still need a process-level demonstration.

## Election checklist

All scenarios are planned. Checked items will link to reproducible tests and observed results.

- [ ] Start three healthy nodes and observe one leader emerge.
- [ ] Deliver regular heartbeats and verify leadership stays stable.
- [ ] Kill the leader and observe the remaining majority elect a replacement.
- [ ] Stop two nodes before an election and verify the survivor cannot win.
- [ ] Force a split by expiring all three timers before delivering vote requests. Stagger the next timeouts and verify recovery.
- [ ] Delay a granted vote until a later election and verify it cannot help win that election.
- [ ] Duplicate a vote reply and verify the set of voters stays the same. Inspect the tally because a self-vote and one peer already win in a three-node cluster.
- [ ] Deliver a higher-term RPC reply and verify the node adopts that term and becomes a follower.
- [ ] Deliver a stale heartbeat and verify rejection without postponing the election deadline.
- [ ] Isolate the leader and observe the connected pair elect a replacement.
- [ ] Heal the partition and verify the former leader steps down when it learns the higher term.
- [ ] Restart a node after it grants a vote and verify it refuses a different candidate in the same term. Check both [storage and voting behavior](#vote-recovery).

## Vote recovery

**Storage verified.** The [store test](tests/raft_store_test.cpp) saved term 5 and a vote for node 1 in a temporary database. It closed the connection and opened the same file in a second `RaftStore` within the same process. Both values matched. To repeat the check after building, run `ctest --test-dir build -R '^raft_store$' --output-on-failure`.

**Voting pending.** Once the vote handler exists, restart the node with its original volume and verify that it rejects a different candidate in the same term.

## Partition trace

When A leads term 5 and becomes isolated, B can win term 6 with C's vote. A may still consider itself leader until it learns of the higher term. The test will track each node's role and term across the partition and verify at most one election winner per term.

## Reproducing failures

Record the starting state, timer events and message delivery order for each experiment. Include the seed if randomness is controllable. A general failure simulator is deferred beyond the first release.

The [first-release scenarios](README.md#planned-failure-tests) exercise the full service with concurrent clients.
