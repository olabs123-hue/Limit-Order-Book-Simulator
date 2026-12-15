# Limit Order Book — architecture and portfolio walkthrough

The repository contains an educational **single-threaded C++17 price-time-priority matching engine** and a separate POSIX durable batch execution prototype. No exchange, brokerage, settlement ledger or market connectivity is provided.

## System architecture

```mermaid
flowchart LR
  A["Ordered batch commands"] --> B["Preflight on deep-copied OrderBook"]
  B --> C["Framed V2 journal + CRC32"]
  C --> D["fsync commit boundary"]
  D --> E["Price/time matcher"]
  E --> F["Trade receipts"]
  C --> G["Reopen and validate journal"]
  G --> H["Replay book and reconstruct receipts"]
  H --> I["Same-sequence retry without re-execution"]
```

### Matching data structures

Bid levels: descending `std::map<int64_t, std::list<Order>>` ordering with a descending comparator. Ask levels: ascending map. Orders at a price level form FIFO lists. `std::unordered_map` tracks order ID to level/list iterator for average O(1) cancellations. Prices are validated at a 0.01 tick grid and indexed as signed 64-bit cents internally; public order and trade interfaces remain doubles. A set tracks all used order IDs, including orders already filled or cancelled.

### Persistence and recovery

Two log designs coexist for demonstrations. The older 32-byte per-command LOB1 log syncs each command. The separate version-2 batch framing wraps LOB1 command records with a BEGIN and COMMIT marker, sequence and CRC32; sync occurs once after writing the batch. Complete valid frames are replayed; incomplete terminal batches are truncated in recovery, whereas complete corrupt frames cause an error. The integrated executor preflights a proposed batch against a deep clone of current state before journaling, then applies commands to the live engine only after successful sync. A distinct ordered sequence-based retry API compares a caller's exact candidate commands against committed commands and reconstructs trade receipts on restart.

### Demonstration

From the repository root on Linux or macOS:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
./build/lob_demo
./build/lob_durable_batch_demo
```

The durable demo submits a resting sell of 10 units at 100.00, then a buy of 6 at 100.00. After a clean journal reopen, retrying the second batch returns the original trade, keeps two committed batches, and leaves a resting sell quantity of 4. The temporary journal is removed. No external deployment is required.

### Evidence versus claims

| Demonstrated behavior | Grounded source | Qualification |
|---|---|---|
| Exact matching semantics and replay | GoogleTest, independent reference comparison, `tests/integrated_trade_trace_audit_test.cpp` | Finite deterministic seeded tests |
| Torn-frame recovery | `tests/batch_failure_matrix_test.cpp` | File truncation/bit corruption simulation, not real power cut |
| Retry of committed batch | `tests/batch_retry_test.cpp` | One ordered writer stream, no authentication |
| Integrated durability throughput | `docs/INTEGRATED_BATCH_RESULTS.md` | 18.1K–22.3K synthetic commands/s, three short CI trials |
| Preflight speed improvement | `docs/PREFLIGHT_STATE_CLONE_BENCHMARK.md` | ~2.7× for a specific CPU-only preparation microbenchmark |
| Consolidated build, sanitizer and evidence jobs | [Merged main CI](https://github.com/olabs123-hue/Limit-Order-Book-Simulator/actions/runs/49633593539) | Verifies tested code/workflows, not hardware/production safety |

**Remaining limitations:** no long-running production SLOs, checkpoint/compaction scheme, fully transactional allocator-exception guarantees, multi-client API, durable outbound trade delivery, settlement, real exchange feed, physical power-loss study, or all-filesystem portability. Version-1 and version-2 journals are different formats. Do not present this as production exchange technology or assert exactly-once settlement.
