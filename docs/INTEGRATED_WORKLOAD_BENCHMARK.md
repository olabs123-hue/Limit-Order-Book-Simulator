# Integrated matching engine benchmark — methodology

This document accompanies `benchmarks/integrated_batch_workload.cpp`, a reproducible **single-threaded** synthetic mixed-operation benchmark. It compares an in-memory `OrderBook` against the **integrated** `JournaledBatchOrderBook`, rather than using standalone journal-only throughput as a proxy for matching performance.

## Workload

For each of **96 batches**, the generator produces **eight sequential commands** using fresh IDs:

1. Submit a 20-unit sell at 100.00.
2. Submit a crossing five-unit buy at 100.00 (one trade).
3. Reduce the remaining sell quantity to 12.
4. Amend that sell to 100.01, retaining quantity 12.
5. Submit a crossing four-unit buy at 100.01 (one trade).
6. Cancel the remaining sell.
7. Submit a six-unit buy at 99.00.
8. Cancel the remaining buy.

This yields **768 commands and 192 synthetic trades per trial**, with **864 filled units**, ending with no resting orders. Trades are checked by count and filled quantity in both engines; journal recovery is also checked for committed command count and final resting state. Each trial starts with fresh state, runs the in-memory mode and then the journaled mode, and repeats three times.

## Timing and interpretation

- **In-memory:** direct `OrderBook` command execution, without an external journal or batch preflight.
- **Integrated journal:** copy-based batch preflight, version-2 BEGIN/command/COMMIT frames, one synchronous `fsync` **per eight-command batch**, then execution on the live matcher.
- Reported values: wall commands/s; per-batch p50, p99, max in microseconds; trade totals and final book state.
- The timed loop includes constructing the eight-command input batches and normal per-batch instrumentation, but excludes file creation, initial process setup and journal reopening/recovery. The benchmark then reopens the journal to validate its reconstructability **outside** its timed window.
- All measurements are synthetic and runner-dependent. Sample size is **three trials**, with 96 batches in each. This does not prove a stable production p99, nor does it represent network acknowledgement latency.

**Caution:** This workload is intentionally small and clears the book every batch, so it does not stress large resting books, sustained liquidity, high cancellation rates, many price levels, market-data fanout, settlement, multi-writer contention, or power failure. The comparator modes are not equivalent in durability and validation work. They are intended to show the overhead of the whole integrated path, not isolate `fsync`.

## Evidence

The GitHub Actions `integrated-batch-benchmark-evidence` job compiles a Release executable and uploads raw output and runner CPU/compiler metadata under the `lob-integrated-batch-workload` artifact.

**Do not quote throughput on a CV until the evidence job passes and raw output is inspected.** Earlier reports for `lob_group_fsync_benchmark` and `lob_preflight_benchmark` measure distinct operations, and their throughput figures should not be substituted for these integrated metrics.
