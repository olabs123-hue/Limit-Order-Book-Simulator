# Integrated matching and durability benchmark — CI observations

**Date:** 2026-12-15  
**Benchmarked commit:** `3d63bc2a6895c82b798c806fb34a637185fc9963`  
**Evidence:** [GitHub Actions #49630812752](https://github.com/olabs123-hue/Limit-Order-Book-Simulator/actions/runs/49630812752), successful `integrated-batch-benchmark-evidence` job. Runner metadata and raw output were uploaded as the `lob-integrated-batch-workload` artifact.

## Method

Each trial processes **96 eight-command batches**, or **768 commands** total, with 192 crossing trades and 864 filled units. Every batch includes a sell submission, crossing buy, quantity reduction, repricing amendment, another crossing buy, cancellation, noncrossing buy and cancellation. Order IDs are distinct per batch; the resulting resting book is empty.

- **In-memory:** direct `OrderBook` execution, no persistence or batch preflight.
- **Integrated journal:** `JournaledBatchOrderBook` with deep-copy batch preflight, version-2 framed BEGIN/COMMIT format, one `fsync` per eight-command batch and in-memory execution. Recovery of the recorded commands is checked after timed execution.
- Three repetitions on the shared GitHub Linux runner. Report wall-clock throughput in commands/second and per-batch observed p50, p99 and maximum latency in microseconds. Timing includes command generation and in-loop measurement overhead, but excludes journal creation and recovery. It is not a service-level acknowledgement benchmark.

## Raw results

| Trial | Mode | Commands/s | Batch p50 (µs) | Batch p99 (µs) | Batch max (µs) |
|---:|---|---:|---:|---:|---:|
| 1 | In-memory | 12,536,319 | 0.361 | 3.335 | 8.322 |
| 1 | Integrated journal | 22,315 | 263.865 | 1,515.459 | 4,755.500 |
| 2 | In-memory | 16,049,486 | 0.391 | 1.483 | 1.632 |
| 2 | Integrated journal | 20,968 | 260.931 | 1,323.742 | 7,782.272 |
| 3 | In-memory | 16,243,311 | 0.391 | 1.212 | 1.442 |
| 3 | Integrated journal | 18,066 | 260.750 | 1,274.808 | 14,822.972 |

Every run produced **192 trades, 864 filled units, zero final resting orders** in both modes; journaled execution also passed committed-record count and reopen/recovery checks. These comparisons check **aggregate trade counts and quantities**, not full trade-by-trade equality (independent differential and replay tests elsewhere provide detailed matching verification).

**Medians across trials:** approximately **16.05 million commands/s** for in-memory and **20,968 commands/s** for integrated journal execution. The journaled batch p50 medians are approximately **261 µs per eight-command batch**, not per order.

## Interpretation and limits

The very large gap measures the *whole durable execution path* against a much simpler non-durable baseline. It does **not** isolate `fsync`, since journaled execution also validates batches, clones book state, serializes checksummed frames and executes the matcher after synchronizing. The in-memory measurements are extremely short and susceptible to timing-resolution and runner effects; a tiny synthetic benchmark does not establish sustained matching throughput. Three trials and 96 batches each are too few for a reliable production p99.

No networking, client acknowledgements, risk checks, market data fanout, settlement, multi-writer support, hardware power-failure injection, checkpointing or real exchange workload was tested. This 768-command workload clears all resting liquidity at the end of every batch and does not stress deep books or large ID histories. **Do not quote these as production trading-system or end-to-end order-execution metrics.**

## Next experiments

Vary resting depth, batch size, price-level count, fills versus cancels, historical IDs and workload duration. Benchmark isolated hardware and capture compiler and CPU affinity settings. Add trade-by-trade equivalence to the benchmark itself, persistent command-to-result IDs for retries, and explicit failure injections before/after journal `fsync`.
