# Testing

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
- [ ] Restart a node after it grants a vote and verify it refuses a different candidate in the same term. Record whether the restart used simulated storage or disk. Repeat with a real process restart in Stage 4.

## Partition trace

When A leads term 5 and becomes isolated, B can win term 6 with C's vote. A may still consider itself leader until it learns of the higher term. The test will track each node's role and term across the partition and verify at most one election winner per term.

## Reproducing failures

Record the starting state, timer events and message delivery order for each experiment. Include the seed if randomness is controllable. A general failure simulator is deferred beyond the first release.

The [first-release scenarios](README.md#planned-failure-tests) exercise the full service with concurrent clients.
