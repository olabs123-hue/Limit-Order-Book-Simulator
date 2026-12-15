# Group-fsync journal experiment — CI measurements

**Date:** 2026-12-15  
**Source commit:** `1aa801b6f9ad5263c35253ba59633657f5f641a8`  
**Evidence:** [GitHub Actions #49626078665](https://github.com/olabs123-hue/Limit-Order-Book-Simulator/actions/runs/49626078665), `group-fsync-evidence` job and `lob-group-fsync-experiment` artifact.

## Workload and timing

A fresh POSIX journal receives 1,200 deterministic 32-byte synthetic submit-command records in each trial. Group size 1 calls `Journal::append` (one fsync per record); group sizes 8, 32, and 128 call `appendBatch` (one fsync after writing each group). Recovery reopens the file and verifies the count and ID order of all commands. Timed elapsed duration includes journal construction, appends, closing the writer, and its synchronization overhead; reopening and decoding for validation are outside the timed section.

The benchmark makes **three trials** on a shared GitHub-hosted runner, reporting elapsed milliseconds and *journal record throughput*, not matching engine operations, trades, network latency or client acknowledgement.

## Raw observations

| Group size | Trial | Elapsed (ms) | Records/s | fsync calls |
|---:|---:|---:|---:|---:|
| 1 | 1 | 313.829 | 3,823.736 | 1,200 |
| 8 | 1 | 51.759 | 23,184.371 | 150 |
| 32 | 1 | 9.794 | 122,523.281 | 38 |
| 128 | 1 | 3.118 | 384,801.125 | 10 |
| 1 | 2 | 295.366 | 4,062.761 | 1,200 |
| 8 | 2 | 41.350 | 29,020.353 | 150 |
| 32 | 2 | 12.680 | 94,634.612 | 38 |
| 128 | 2 | 15.111 | 79,410.777 | 10 |
| 1 | 3 | 344.069 | 3,487.670 | 1,200 |
| 8 | 3 | 33.438 | 35,886.994 | 150 |
| 32 | 3 | 25.540 | 46,984.509 | 38 |
| 128 | 3 | 3.224 | 372,189.504 | 10 |

## Median observed throughput by configuration

| Group size | Median records/s |
|---:|---:|
| 1 | ~3,824 |
| 8 | ~29,020 |
| 32 | ~94,635 |
| 128 | ~372,190 |

The group-128 median was approximately **97×** the single-record median, but the run-to-run spread is very high, particularly for groups 32 and 128. These are unstable short-run observations rather than a broadly valid performance factor.

## Correctness and durability interpretation

`appendBatch` validates every input before any write, writes the command bytes, then calls one `fsync`. **It is not an atomic transaction across the whole batch.** A process crash or power interruption before synchronization can expose a partially persisted prefix of complete records; a final torn record is truncated on journal reopen, while full-record checksum failures are rejected. There is no commit marker that establishes all-or-nothing batch visibility. No per-command acknowledgement or matching engine application is performed by this benchmark. The production-style per-command `JournaledOrderBook` adapter remains unchanged; group sync is not connected to it.

## Follow-up requirements

Before any claim about batching in a live engine, implement explicit committed-batch boundaries and durable acknowledgement semantics; test process/power-failure windows, crash consistency of partially written batches, concurrent-writer exclusion and checkpoints. Repeat the benchmark on isolated hardware with longer durations and randomize configuration order to reduce runner effects.
