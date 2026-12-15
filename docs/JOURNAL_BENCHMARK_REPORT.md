# Journal execution overhead — reproducible CI observations

**Date:** 2026-12-15  
**Commit:** `78acc396187904f8b96f04e05d9834bd3fdcc378`  
**Raw run:** [GitHub Actions #49625326552](https://github.com/olabs123-hue/Limit-Order-Book-Simulator/actions/runs/49625326552), job `journal-benchmark-evidence`. The workflow uploads the raw lines and runner metadata under `lob-journal-overhead`.

## Method

The test compares two single-threaded, single-process configurations on one GitHub-hosted Linux runner, each executing the same **1,200 deterministic commands** per trial: 800 non-crossing order submissions and 400 cancellations. Bid prices are 99.00 and ask prices are 101.00; no fills are expected. The benchmark creates fresh book state in each trial, does not time construction, journaling recovery or external APIs, and times commands with `steady_clock` (including measurement overhead). Three repeated trials are reported, not pooled.

- **In-memory:** `OrderBook::addOrder` and `cancelOrder`, with ordinary matching-engine validation.
- **Journaled:** `JournaledOrderBook::execute`, including command validation, the fixed 32-byte journal append, **`fsync` after each command**, and in-memory application. The journal is newly created and not reopened during the timed section.
- The journaled executor validates resting order IDs with average-O(1) indexed lookup. Command validation differs across implementations, so the measured overhead is **not solely an fsync cost**.

## Observed results

| Trial | Mode | Wall commands/s | p50 (ns) | p99 (ns) | p99.9 (ns) | Max (ns) |
|---|---|---:|---:|---:|---:|---:|
| 1 | In-memory | 8,638,750 | 60 | 1,282 | 3,024 | 5,879 |
| 1 | Journaled | 3,788.05 | 222,766 | 324,660 | 12,898,525 | 15,740,120 |
| 2 | In-memory | 8,752,290 | 90 | 340 | 1,132 | 1,873 |
| 2 | Journaled | 3,635.81 | 222,295 | 376,848 | 16,567,409 | 20,367,871 |
| 3 | In-memory | 12,093,100 | 60 | 230 | 751 | 1,312 |
| 3 | Journaled | 3,216.03 | 224,679 | 919,878 | 15,578,346 | 40,028,762 |

The **median p50 across trials** is 60 ns for in-memory and **222,766 ns (approximately 0.223 ms)** for journaled execution. These figures apply to this specific lightweight workload and shared CI hardware only.

## Engineering interpretation and limitations

The per-command `fsync` design imposes substantial throughput overhead, trading raw command rate for a stronger persistence boundary. It is not appropriate to compare these results to sustained exchange matching throughput or to claim a universal latency guarantee. Three runs are not enough to establish statistically stable p99 or p99.9 under production conditions. The in-memory command costs are near the clock-resolution/measurement-overhead scale, while journaled tail measurements show strong outliers consistent with an uncontrolled shared runner.

**Do not quote the in-memory result as the throughput of a durable exchange or the journaled result as an end-to-end service latency.** This benchmark excludes market data ingress, networking, risk checks, client acks, crash recovery and concurrent writers.

For future work: compare batched fsync versus per-command fsync under the same workload; record a larger distribution and clock overhead; benchmark mixed crossing fills and larger resting books; add a controlled local hardware run before any resume performance claim.
