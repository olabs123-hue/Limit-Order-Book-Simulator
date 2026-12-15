# Final pre-merge engineering audit — Limit Order Book Simulator

**Date:** 2026-12-15  
**Scope:** stacked pull requests #1–#9, plus this trade-by-trade audit branch. These are prototype and test-evidence claims, not production-grade guarantees.

## What can be demonstrated

| Area | Evidence in repository | Boundary |
|---|---|---|
| Matching and FIFO semantics | GoogleTest checks, independent reference-book differential testing, deterministic replay | Synthetic tests, single process |
| Order identifiers and integer pricing | Lifetime uniqueness checks, integer-cent price levels, copy-safe cancellation index | Supported positive tick/ID ranges, not every possible instrument |
| Modifications | Cancel/reduce/amend tests preserving or relinquishing FIFO | Allocation/exception transactional rollback not guaranteed |
| Per-command WAL | 32-byte command records, CRC32, fsync, replay and tail repair tests | POSIX, no coordinated external settlement |
| Committed batch framing | Version 2 BEGIN/payload/COMMIT frames and CRC | Complete frames may be replayed after missing client acknowledgement |
| Failure boundaries | Exhaustive incomplete 112-byte two-command frame prefixes, representative corruption checks, cooperating writer lock | Not physical power-loss emulation or protection against noncooperating writers |
| Integrated matching | Batch preflight against deep-copied book, append/fsync, active matching | Extra allocations and lifetime-ID copying |
| Durable retry | Monotonic batch sequence, exact-command conflict rejection, reconstructed receipt after restart | One ordered writer stream; no client authentication or network protocol |
| Benchmark evidence | Raw GitHub-hosted runner artifacts and workload reports | Short synthetic experiments; hardware-sensitive, not production SLOs |
| Exact trade-trace equality | New deterministic mixed-batch test with ID/price/qty comparison and restart/retry checkpoints | Limited deterministic seeded workloads, no independent settlement pipeline |

## Identified open risks (must not overclaim)

1. **Client integration:** There is no authenticated network gateway, stable per-client namespace, external acknowledgements or downstream ledger settlement. The ordered batch sequence is not a distributed exactly-once guarantee.
2. **Long-lived performance:** Startup rebuilds command history and receipts; preflight copies all lifetime-used IDs and resting book state. Snapshots/checkpoints and garbage collection are not implemented.
3. **Persistence limits:** Newly created journal path lacks dedicated directory fsync; POSIX advisory locking is cooperative; there is no hardware power-cut or filesystem fault injection beyond deterministic file manipulations.
4. **In-memory exception safety:** The matching engine does not universally guarantee transactional rollback on memory allocation failure; fail-closed/replay behavior reduces subsequent processing risk but does not replace a complete transactional safety design.
5. **Benchmark generalization:** Integrated benchmark includes a shallow, repeatedly cleared book; multi-instrument/multi-thread workloads, diverse price levels, long runs and throughput distributions are not established.
6. **PR topology:** All changes are stacked, rather than merged to main, and need review of combined diffs before release.

## Pull request dependency order

- #1: matching correctness, integer pricing, amendments, differential testing
- #2: POSIX command journal and replay
- #3: experimental group-fsync journal and performance evidence
- #4: explicitly framed committed-batch log
- #5: integration of framed batches and matching
- #6: iterator-safe state clone preflight optimization
- #7: exhaustive deterministic incomplete-frame test matrix
- #8: matched integrated mixed-order benchmark
- #9: ordered durable retry sequences and reconstructed trade receipts
- #10: exact trade-by-trade integrated audit and pre-merge engineering review (this branch)

## Review and merge checklist

1. Check the **latest head SHA's** build/test, sanitizer and evidence jobs for each PR, not older successful SHA runs.
2. Review the public APIs and potential ABI consequences, especially OrderBook copy construction and separate v1/v2 log file formats.
3. Confirm branch targets and dependency order. Merge #1 into main, then #2 (after its base updates), continuing through #10. GitHub may automatically retarget stacked pull requests when their base is merged; verify target and diff after each merge.
4. Re-run full CI on the consolidated main branch. Inspect uploaded benchmark artifacts and retain only narrowly scoped measurable claims in README/CV.
5. Tag a release only after verifying recovery and benchmarks on the merged final SHA.

This audit itself does not authorize merging and is not a claim that every possible failure mode has been tested.
