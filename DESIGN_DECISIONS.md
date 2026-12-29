# Design decisions

## Fixed three-server membership

Two votes form a majority. With one server down, the remaining pair can still elect a leader if they can exchange messages. Four servers would require three votes and tolerate the same number of failures. Fixed membership keeps configuration changes outside the first release.

## Reads and writes share the log

A disconnected leader may still believe it leads an older term. A local read could miss a write the connected majority already acknowledged. Ordering GET and PUT through the log lets both use the same commitment rule. Each read adds network traffic and grows the log.

## Defer a general failure simulator and benchmarking

The first release will focus on reproducible correctness tests for the three-node store. This keeps the election milestone focused on observable behavior. Reproducing unusual message orderings may take more manual work. Record the event sequences in [Testing](TESTING.md) so they can guide later simulator design.

## Open question — concurrent election events

The concurrency model is undecided. The alternatives are mutex-protected handlers and a single event loop per node. Both must handle overlapping timeouts, heartbeats and vote requests consistently.
