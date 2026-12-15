# Engineering walkthrough: how the Limit Order Book works

This is a technical review aid for discussing the **implemented and tested C++17 prototype**, not a claim that the repository is a production exchange. Start with [the architecture overview](PORTFOLIO_ARCHITECTURE.md), then use this file to trace a typical request and justify the engineering trade-offs.

## A five-minute code walkthrough

**1. Start with the in-memory matching engine.** The engine uses `std::map<int64_t, std::list<Order>>` price levels: bids sorted highest to lowest and asks lowest to highest. Each list is FIFO within a price level. An ID-to-list-iterator index permits average O(1) lookup for cancellation, while lifetime-unique IDs guard against reusing an already filled or cancelled order. See `order_book.h` and `order_book.cpp`.

**2. Explain order semantics.** A new incoming order crosses available opposite-side levels at the resting order's price. A same-price size decrease retains FIFO priority. Raising quantity or changing price removes the existing resting order and inserts the replacement with fresh queue priority, potentially generating trades. Incoming API prices are doubles validated to a fixed 0.01 tick grid and stored as integer cents for sorting. This is not a variable-tick multi-instrument system.

**3. Show the persistence boundary.** `committed_batch_journal.h` defines a separate version-2 POSIX log format with a BEGIN frame, a bounded batch of CRC-checked command records and a matching COMMIT frame. The journal calls `fsync` after writing the full frame. Recovery accepts complete valid batches, drops an incomplete terminal frame, and fails on fully sized corruption. This is **different** from the earlier per-command LOB1 journal and non-atomic group-fsync experiment.

**4. Explain preflight and replay.** `journaled_batch_order_book.h` clones current matching state with index iterators rebuilt into the cloned lists. The proposed command batch is validated against that clone before any write. Only after successful append and `fsync` does the engine execute the commands on live in-memory state. On restart, it deterministically replays committed commands to reconstruct state and trade receipts. A simulated process interruption after sync is tested; actual power-cut durability is not.

**5. Explain retries.** `executeBatchWithSequence(sequence, commands)` is a single ordered writer-stream API. If an already committed sequence is resent with **exactly the same serialized commands**, the engine returns the reconstructed original trade results without another append or matching pass. Different commands at the same sequence or skipped sequences are rejected. This does not implement a multi-client authenticated API, outbound exactly-once settlement or distributed transactions.

## Follow one deterministic example

The POSIX demo `examples/durable_batch_demo.cpp` commits a resting sell order for 10 units at 100.00, followed by a buy for six units at 100.00. The engine emits a trade with buyer ID 102, seller ID 101, price 100.00, quantity six; four units remain on the sell side. After reopening the journal, repeating the same batch sequence returns that original trade receipt. There are still only two committed batches.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
./build/lob_durable_batch_demo
```

The demo exercises a normal restart and duplicate receipt, not live clients or power-failure injection.

## Engineering questions worth anticipating

**Why maps and lists rather than a flat vector?** Ordered maps make best-price traversal straightforward; FIFO lists preserve arrival priority and stable iterators for resting orders. The trade-off is node allocation, cache misses and logarithmic price-level insertion. These data structures optimize understandable semantics, not nanosecond-level production performance.

**Why integer prices internally?** A fixed 0.01 grid avoids using binary floating-point comparisons as price-level keys. The external API still accepts double prices, so validation rejects off-grid and out-of-range values. Instruments with smaller tick sizes would require redesigning the scale.

**Why was copying the order book tricky?** The cancellation index contains iterators into linked lists. The compiler-generated copy of that index would point into the original book; the custom copy constructor copies levels then rebuilds the index against the copied lists. The optimized preflight still copies all historical unique IDs and resting orders.

**What does `fsync` guarantee here?** It supplies a synchronization boundary for file data and metadata under the operating system's filesystem semantics. The prototype does not fsync the parent directory on creating new journal files and has no controlled power-loss testing, so no blanket hardware-durability guarantee is justified. A valid complete frame may survive even if a client never saw the return value; the retry API addresses that ambiguity for one ordered stream.

**What happens after an invalid command near the end of a batch?** Preflight simulates every command on an independent copy first. If a late command is invalid, it rejects the proposed batch without writing it or mutating the active book. This is not the same as transactionally rolling back a memory allocation error during later live matching.

**What were the measured performance numbers?** The integrated journaled path handled **18.1K–22.3K commands/sec** across three short synthetic CI trials with 96 eight-command batches/trial. Per-batch p50 was about 261 microseconds in the median trial. That figure includes preflight, serialization, one sync per batch and matching, not network acknowledgement or settlement. A separate isolated preflight experiment measured about a 2.7x improvement from cloning versus replaying all history for a *specific synthetic workload*; these are not production SLOs or exchange benchmarks.

**How do you know replay is correct?** The project has independent reference-model tests, deterministic replay tests, an explicit journal truncation/corruption matrix and a separate integrated trace audit comparing order IDs, trade prices and fill quantities against an in-memory path across multiple seeded workloads. Unit tests and sanitizers run on GitHub Actions. No finite test suite proves correctness under every possible hardware/storage event.

## Clear remaining limitations

This project is a single-threaded educational systems prototype. It does **not** provide checkpointed replay, bounded lifetime ID/receipt storage, fully transactional allocator-failure semantics, network gateway authentication, multiple independent client sequence namespaces, durable downstream fills/settlement, production monitoring or real hardware failure testing. Avoid describing it as a live exchange, achieving exactly-once financial settlement, or delivering an exchange service-level objective.

## Supporting evidence

- [Consolidated CI run on the first fully merged version](https://github.com/olabs123-hue/Limit-Order-Book-Simulator/actions/runs/49633593539).
- [Passing 8-job CI run on the demo/README version of main](https://github.com/olabs123-hue/Limit-Order-Book-Simulator/actions/runs/49635439690).
- [Integrated workload measurements](INTEGRATED_BATCH_RESULTS.md), [preflight experiment](PREFLIGHT_STATE_CLONE_BENCHMARK.md), [batch interruption matrix](BATCH_CRASH_MATRIX.md), [durable retry semantics](DURABLE_BATCH_RETRY_PROTOCOL.md).
