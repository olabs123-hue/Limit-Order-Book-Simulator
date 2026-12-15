# Limit Order Book Simulator

A single-threaded C++17 price-time-priority limit order book matching engine and testbed. Not a production exchange, not a trading service, and not connected to an external market.

## Quick start (Linux / macOS)

Requires a C++17 compiler, CMake 3.14+ and network access during initial CMake configuration to download GoogleTest.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
./build/lob_demo
./build/lob_durable_batch_demo
```

`lob_demo` demonstrates in-memory order placement, cancellation and matching. `lob_durable_batch_demo` creates a **temporary POSIX journal**, commits two batches, matches a trade, reopens the log and verifies that resending an identical committed batch returns its recorded trade receipt without executing twice. The demo removes its temporary file after completion and does not connect to any real market. On Windows, the in-memory `lob_demo` is available; the POSIX journaling examples are not supported.

## Architecture overview

```mermaid
flowchart TD
    A["Batch commands + monotonic sequence"] --> B["Batch preflight: clone current book"]
    B --> C{"All commands valid?"}
    C -->|No| D["Reject without journal append"]
    C -->|Yes| E["Version-2 framed journal: BEGIN / commands / COMMIT"]
    E --> F["fsync once for full batch"]
    F --> G["Apply to in-memory price/time matching engine"]
    G --> H["Trade receipt and book state"]
    E --> I["Recovery after restart"]
    I --> J["Rebuild book and prior receipts"]
    J --> K["Same-sequence retry: compare commands"]
    K --> H
```

The engine is single-writer and single-threaded, with integer-cent matching keys, FIFO price levels and an average O(1) cancellation index. It has separate legacy per-command and experimental grouped journal APIs; the version-2 framed format is used by the integrated batch executor. [Architecture and test evidence](docs/PORTFOLIO_ARCHITECTURE.md).

## Verified evidence at a glance

- **Correctness:** independent reference matching, deterministic replay, exact trade traces, interrupted-frame boundary tests, and restored batch receipts.
- **Measured synthetic integrated workload:** 96 batches × eight commands per trial, three GitHub-hosted CI trials: **18.1K–22.3K commands/s** for the integrated journaling executor; approximately **261 µs median observed p50 per eight-command batch**. These results include clone preflight, framed append, `fsync` and matching, **not** network or exchange execution.
- **Reproducibility:** [full integrated results](docs/INTEGRATED_BATCH_RESULTS.md), [preflight comparison](docs/PREFLIGHT_STATE_CLONE_BENCHMARK.md), [recovery protocol](docs/DURABLE_BATCH_RETRY_PROTOCOL.md), and [verified post-demo main CI](https://github.com/olabs123-hue/Limit-Order-Book-Simulator/actions/runs/49635439690).
- **Boundaries:** Educational prototype only; no authenticated network clients, downstream settlement, physical power-loss validation or production latency guarantee.

## Technical walkthrough for code review

For a guided five-minute walkthrough of matching, FIFO amendments, crash recovery, retry semantics and evidence-backed performance trade-offs, see [Engineering Walkthrough](docs/ENGINEERING_WALKTHROUGH.md). The demonstration and all eight CI jobs passed on [the post-demo merged `main` commit](https://github.com/olabs123-hue/Limit-Order-Book-Simulator/actions/runs/49635439690).

## Correctness hardening (merged implementation)

- Reject invalid order sides, non-positive quantities, non-finite/non-positive prices, and reused IDs before processing an incoming order. IDs are unique for the lifetime of a book, including after fill and cancellation.
- `reduceOrder(id, new_quantity)` permits a strictly positive decrease without losing FIFO priority. `amendOrder(id, price, quantity)` retains time priority on same-price decreases or no-op amendments; increases or price changes lose that priority, remove the old resting order, and may execute against the opposite side. Unknown orders or invalid replacements are rejected before state mutation. Allocation failures are not transactionally rolled back.
- `bestBid()`, `bestAsk()`, and `restingOrders()` provide read-only snapshots for inspection and testing; the snapshots allocate and are not part of the benchmarked hot path.
- A deliberately simple independent reference matcher checks trade IDs, prices, quantities, FIFO ordering, remaining orders, and top-of-book results under five deterministic 3,000-command mixed-operation sequences. An additional four seeded 2,500-command suites exercise full order amendments against the independent oracle, including repricing and priority loss. GitHub Actions runs ASan/UBSan on the consolidated main branch.

**Limitations:** Prices enter the legacy public API as `double`, but are validated on a 0.01 grid and represented as `int64_t` cents inside the price-level maps; trade and snapshot APIs still expose decimal `double` values. Prices must be finite, positive, on-grid and within the exact integer-conversion bound. Fully integer-typed external commands remain future work. The code is not thread-safe. `addOrder` allocates for trades and resting orders, and the lifetime ID set grows with the number of accepted commands. No guarantee of strong exception safety under allocator failures is made. This is not order-gateway validation, risk management, or a durable matching engine.

## Deterministic replay evidence

The test suite deterministically regenerates a 5,000-command synthetic sequence (submit, cancel, reduce, amend), executes it five times against fresh matching engines and compares canonical trade-event and final-book digests. The reproducibility check is **in-memory replay of a generated command sequence**, not an append-only durable journal, restart recovery, or live-exchange replay. The test encodes rejected amendments of stale IDs as a deterministic outcome.

## Experimental POSIX append-only command journal (included in main)

`durable_command_log.h` implements a small **POSIX-only** record file with an explicit 32-byte little-endian format, version marker, CRC32 per record and `fsync` after each command append. Reopening validates the complete-record checksums and repairs a truncated trailing record; complete-record corruption causes recovery to fail rather than silently skipping data. `tests/durable_command_log_test.cpp` exercises reopen and replay, torn-tail handling, corruption detection, and invalid-command rejection. Run CMake/CTest on Linux or macOS.

**Important limitations:** The low-level command journal remains usable independently. The optional `journaled_order_book.h` adapter validates accepted commands, fsyncs them before applying to the in-memory `OrderBook`, and replays the complete validated log into a fresh book after restart. It fails closed on append or post-append errors; tests inject a simulated failure immediately after a durable append. There is **no atomic transaction** linking the persisted command to in-memory application and no external client-response deduplication protocol. A journal entry may exist after a process failure before its command was applied; recovery therefore replays the validated command stream from an empty book instead of assuming any previous in-memory state survived. There is no snapshot/checkpoint, file locking, cross-process writer exclusion, directory `fsync` for a newly created journal, or recovery from mid-file corruption. Multi-process access to one journal is unsupported and can corrupt data. Command application on replay assumes a single writer with the same engine version and deterministic matching rules. The journal is a correctness prototype, **not** a production durable exchange or an exactly-once trading pipeline. All serialized values in this format are synthetic, integer-cent instrument examples.

## Journal overhead benchmark

The optional POSIX `lob_journal_benchmark` compares **the same 1,200 synthetic commands per trial** (800 non-crossing submissions and 400 cancellations) in a fresh, in-memory-only `OrderBook` against `JournaledOrderBook`, which validates, appends a fixed-width record, calls `fsync` on every command and then applies it. Each mode runs three trials. Both modes report per-command p50, p99, p99.9, maximum observed latency and wall operations/s. Compiler, runner CPU and the raw measurements are uploaded by the GitHub Actions `journal-benchmark-evidence` job.

**Interpretation:** These are small, sequential, single-process synthetic trials, not exchange traffic, market-data feed benchmarks, end-to-end order acknowledgement latency, or trading service-level objectives. The modes also differ by command validation overhead, so the difference cannot be attributed to `fsync` alone. In-memory timing excludes the constructor and replay; journaled timing excludes construction and post-run recovery. The initial three-trial GitHub-hosted CI benchmark completed successfully; see [the raw-source-backed report](docs/JOURNAL_BENCHMARK_REPORT.md). Its results apply to this small, synthetic workload and are not production performance or durable trading-platform throughput. The journaled executor now performs average O(1) order-lookup validation using the existing cancellation index instead of allocating a full order-book snapshot on every cancel/amend.

## Experimental group-fsync journal (included in main)

`Journal::appendBatch` encodes and validates every record before writing, then appends up to 4,096 fixed-width commands and executes **one `fsync`** for the group. If an I/O error occurs, the journal fails closed until reopen. This is a **low-level storage experiment**, not an integrated matching-engine batch API: a caller must not apply or acknowledge commands before the method returns. It does **not** provide atomic group commit, transaction isolation, durable group markers, or exactly-once external effects. After an unclean shutdown, a partly written group could leave a valid sequence of complete commands and a truncated final record; the existing journal recovery rules apply.

`lob_group_fsync_benchmark` compares one `fsync` per record against group sizes 8, 32 and 128 for 1,200 sequential synthetic submit records, repeating each configuration three times. It checks the reopened file's command count/order and emits a CSV with elapsed time, records/s and `fsync` call count. The `group-fsync-evidence` CI job uploads the raw results and runner metadata; see [CI-backed measurements and limitations](docs/GROUP_FSYNC_EXPERIMENT.md). These journal-only throughput measurements **exclude matching logic**, actual exchange workload, client acknowledgement and event-processing guarantees. This is not a safe drop-in replacement for the per-command journaling policy used by `JournaledOrderBook`.

## Framed committed-batch recovery experiment

A separate POSIX-only `CommittedBatchJournal` uses explicit BEGIN and COMMIT records around checksummed commands, an exclusive advisory writer lock, and one `fsync` per fully written batch. Recovery accepts only fully framed, CRC-validated batches and discards an incomplete terminal batch; corruption in a fully sized frame fails closed. See [the full format and recovery specification](docs/COMMITTED_BATCH_FORMAT.md).

**The low-level framed journal alone does not process orders or communicate client acknowledgements; the separate integrated executor below connects it to matching.** A persisted fully formed batch may be recovered even if an interruption prevented the original caller receiving an `fsync` result. The previously published group-throughput numbers are for a different, non-framed journal format and must not be attributed to this implementation.

## Integrated framed-batch executor (experimental)

`journaled_batch_order_book.h` integrates the separate version-2 framed journal with order matching: it preflights every command in a proposed batch against an independent deep copy of the current book and lifetime order IDs, writes and synchronizes the complete framed batch, and **only then** applies the commands to the active matching engine. On an uncertain write or processing error it refuses further commands until reopening and replaying fully committed batches. Tests cover rejected late commands, state reconstruction and a process exit after `fsync`. See [full executor design and limitations](docs/INTEGRATED_BATCH_EXECUTOR.md).

**This is a correctness prototype, not a production low-latency batch engine.** The preflight clones live resting state and the lifetime ID registry for each batch (allocating O(resting orders + historic unique IDs) memory and copy work); there is no client acknowledgement contract or cross-service exactly-once settlement. Journal-only throughput benchmarks from prior phases must not be attributed to the integrated matching executor. An isolated [state-clone versus history-replay preflight microbenchmark](docs/PREFLIGHT_STATE_CLONE_BENCHMARK.md) documents a roughly 2.7× improvement in one synthetic configuration; it does **not** measure journal or production order latency.

## Framed journal failure-boundary verification

The [112-byte committed-batch interruption matrix](docs/BATCH_CRASH_MATRIX.md) tests every incomplete prefix of a two-command batch, verifies rollback to the previous complete frame and subsequent successful append, and rejects representative fully sized corrupted frames. It also tests cross-process cooperative writer exclusion. These deterministic file-manipulation tests are not physical power-failure simulations or client-level exactly-once guarantees.

## Integrated matching + committed-batch performance evidence

The [CI-backed integrated workload benchmark](docs/INTEGRATED_BATCH_RESULTS.md) compares direct in-memory matching to the full framed `JournaledBatchOrderBook` path (preflight, append, one `fsync` per batch and matching) using 96 batches of eight synthetic submit/cancel/reduce/amend commands. Both modes produced 192 trades and 864 filled units, with empty final books. Across three short GitHub-hosted trials, integrated journal throughput ranged from approximately **18.1K to 22.3K commands/s**; the in-memory comparator ranged from about **12.5M to 16.2M commands/s**. These are *small synthetic comparison measurements*, not exchange throughput or guaranteed production latency. Recovery was checked outside the timed section.

## Durable ordered-batch retry receipts (experimental)

The `executeBatchWithSequence(sequence, commands)` API provides a **single ordered writer stream** of stable, monotonic batch sequence numbers. Repeating the same sequence with the same commands returns the original matching results without appending or executing again, including after journal reopen and replay. Conflicting retries and gaps are rejected. See [the protocol, tests and limitations](docs/DURABLE_BATCH_RETRY_PROTOCOL.md). This is not arbitrary client request-ID deduplication, a network acknowledgement protocol or exactly-once external settlement; the caller must retain its sequence number, and matching receipts are reconstructed deterministically on restart.

## Historical pre-merge engineering review

The [historical pre-merge audit and dependency checklist](docs/PRE_MERGE_ENGINEERING_AUDIT.md) (written before PRs #1–#10 were merged) distinguishes verified prototype behavior from outstanding production safeguards. The additional `integrated_trade_trace_audit_tests` compare **every generated trade's IDs, price and fill quantity** against a direct in-memory baseline over three deterministic seeded workloads (40 eight-command batches per seed), including repeated journal reopen and duplicate receipt checks. CI verifies these tests, but they do not demonstrate end-to-end exactly-once settlement or physical power-loss safety.

## Price representation

The engine uses integer cent ticks for bid/ask price-level ordering and matching comparisons, avoiding floating-point values as keys in the core maps. To preserve the existing C++ demo and tests, incoming API prices remain `double` and are converted once to integer cents after strict finite/positive, 0.01-grid and range checks. This is a configurable product-specific limitation: instruments requiring fractional-cent ticks would need a different tick scale and API. No claim of general-purpose exchange price support is made.

## Design
- `buy_levels_`: `std::map<int64_t, std::list<Order>, std::greater<int64_t>>` — sorted descending (best bid first). O(log N) insertion of a new price level.
- `sell_levels_`: `std::map<int64_t, std::list<Order>>` — sorted ascending (best ask first).
- `order_index_`: `std::unordered_map<order_id, iterator>` — enables O(1) average-case order cancellation by holding a direct iterator into the resting order's position in its price level's list.
- Empty price levels are erased after fills and cancels.

## Build & run
```
g++ -std=c++17 -Wall -Wextra -O2 -o lob_demo main.cpp order_book.cpp
./lob_demo

g++ -std=c++17 -Wall -Wextra -O2 -o benchmark benchmark.cpp order_book.cpp
./benchmark
```

## Tests
```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

The GoogleTest suite covers crossing and non-crossing orders, trade price at the resting
order's price, partial fills on both sides, price priority, FIFO time priority within a level,
cancellation, pruning of empty price levels, and randomized invariants. CI runs them on every push.

## Mixed-operation benchmark (new)

Build with CMake, then run `./build/lob_mixed_benchmark` (or the equivalent executable path on Windows). This seeded **100,000-command synthetic** workload comprises approximately 60% submissions, 30% cancellation attempts and 10% size-reduction attempts. It reports per-operation p50, p99, p99.9 and max latencies, hit/miss counts, and total wall throughput including random-number generation and timing overhead. Candidate cancellations and reductions intentionally sample historical IDs, including IDs that may already be filled or cancelled.

Results depend on CPU, compiler, process scheduling and the state produced by this seed. This mixed-workload benchmark is captured by the CI artifact job; inspect its own raw output before citing any performance number.

## Benchmark results

**Historical baseline only:** These measurements predate PR #1's validation, ID-tracking, oracle and new APIs. Do not reuse them as performance measurements of the hardened branch without rerunning `lob_benchmark` under comparable conditions. The 1M-order benchmark measures only order additions and does not cover cancellation, reductions, network or replay latency.

1,000,000 random orders, single thread, `g++ -O2`. Timings include per-call `steady_clock`
overhead. Only order adds (with matching) are timed; cancellations are not benchmarked.

| Run | Throughput | p50 | p99 | p99.9 |
|---|---|---|---|---|
| Author's machine | ~3.97M orders/sec | 166 ns | 605 ns | 2053 ns |
| Cloud VM, 2.1 GHz Xeon vCPU (3 runs) | 3.3-3.8M orders/sec | 162-183 ns | 650-763 ns | 2.2-2.9 µs |

Numbers vary with hardware, so rerun before quoting.
