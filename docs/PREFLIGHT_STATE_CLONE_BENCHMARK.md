# Order-book preflight optimization — measured comparison

**Date:** 2026-12-15  
**Benchmarked commit:** `6ba4dccb7ee7be4e26d7bb1ce950bde25320780e`  
**Source:** [GitHub Actions run #49629834942](https://github.com/olabs123-hue/Limit-Order-Book-Simulator/actions/runs/49629834942), `preflight-benchmark-evidence` job; raw results and runner hardware/compiler metadata are uploaded as `lob-preflight-comparison`.

## What was measured

The same synthetic history contains **4,500 commands**: 2,500 bids submitted at 99.00 for quantity 10 and 2,000 cancellations, leaving 500 resting orders and **2,500 used order IDs**. In each repetition, the candidate order is a non-crossing sell at 100.00 and quantity 1. Each scenario performs **80 fresh preflight constructions**.

- **Historical replay:** Create a fresh engine and replay all 4,500 historic commands, then apply the same candidate.
- **State clone:** Deep-copy the current engine, including FIFO price levels and the 2,500 lifetime used IDs, rebuild the iterator-based cancellation index, then apply the same candidate.
- Three repetitions on the same GitHub-hosted Linux runner, compiler Release configuration. Both configurations verify expected resting-order count using an observable sink.

This is a **microbenchmark of preflight state construction plus one candidate**, not an integrated journal throughput benchmark. It excludes disk writes, `fsync`, batch framing, commit recovery, networking and client acknowledgements.

## Raw observed numbers

| Trial | Historical replay (µs) | State clone (µs) | Ratio |
|---:|---:|---:|---:|
| 1 | 234.697 | 87.718 | 2.676× |
| 2 | 240.398 | 87.608 | 2.744× |
| 3 | 232.934 | 84.097 | 2.770× |

**Median observed construction time:** historical replay **234.697 µs** versus state clone **87.608 µs**, about **2.68× faster** when comparing these medians. The exact ratio varies with run and hardware.

## Interpretation

Deep cloning removes repetitive traversal and matching for all historic commands during each preflight. It still allocates memory to copy current resting orders and all lifetime used IDs; therefore, repeated preflight work grows as the set of historic unique IDs grows. The test is synthetic, CPU and cache sensitive, uses only one history pattern and an extremely small sample of three trials; it is **not** a production latency guarantee. Further benchmarking should vary book depth, cancellation rate, price levels, candidate batch size, fill rate and accumulated historical IDs.

The improvement should not be represented as an end-to-end trading latency reduction or a production matching-engine throughput increase. Neither the version-2 committed-batch append and `fsync` nor external acknowledgements were measured in this comparison.
