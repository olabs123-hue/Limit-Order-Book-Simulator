# Durable ordered batch retries and reconstructed receipts

This experimental API adds **one ordered client stream of batch sequence numbers** to `JournaledBatchOrderBook`. It does **not** provide arbitrary UUID-based client request deduplication, multi-client namespaces, or an external response protocol.

## Request contract

The caller supplies `executeBatchWithSequence(sequence, commands)` with sequence numbers **1, 2, 3, ...** in order. Each number is a *stable batch request identity*, not an order ID or the number of commands in a batch.

- **New request:** The sequence must equal `committedBatches()+1`. The existing full-batch preflight validates the proposed command sequence; the framed batch is written and `fsync`ed before matching applies it. The result is `Receipt {batch_sequence, duplicate=false, trades}`.
- **Retry of an already committed sequence:** Every command's canonical serialized encoding must match its stored committed batch, in the exact same order. No further journal append or matching happens. The result is `Receipt {same sequence, duplicate=true, original trades}`.
- **Same sequence, different contents:** Reject with `std::invalid_argument` instead of silently accepting a conflicting request.
- **Missing/skipped sequence:** Reject until the preceding sequence has been committed.
- **Ambiguous failure:** The in-process executor fails closed after an uncertain journal write or a simulated crash immediately after `fsync`. Reopen the journal, replay valid committed batches, then retry the same sequence and exact command sequence. If the frame exists, the reconstructed trade receipt is returned; if it was discarded as an incomplete terminal frame, it can be submitted again as the next sequence.

The version-2 BEGIN/COMMIT frames already encode the sequence numbers. The on-disk wire format is unchanged. `CommittedBatchJournal::batchAt(sequence)` exposes the *validated exact commands* in each recovered batch. Startup replay also reconstructs matching trade outcomes for each committed batch, enabling a historical receipt to be returned after a lost response without applying its effects twice.

## Example

```cpp
loblog::framed::JournaledBatchOrderBook engine("/tmp/lob-batches.log");
std::vector<loblog::Command> commands{
    {loblog::Kind::Submit, 123, 1, 10000, 10}
};
auto first = engine.executeBatchWithSequence(1, commands);
// first.duplicate == false
auto retry = engine.executeBatchWithSequence(1, commands);
// retry.duplicate == true; no new order or file write
```

## Scope and limitations

- This is a **single-writer, globally ordered stream** per journal. It has no built-in client ownership, authentication, concurrency control beyond cooperative POSIX `flock`, request TTL, batch-result GC or bounded historical ID retention. A later network gateway must enforce which client owns each sequence and how retry requests are authenticated.
- `executeBatch` remains as a legacy convenience API; it consumes batch sequence numbers but does not expose a receipt carrying their identity. An external caller who wants retries must consistently use `executeBatchWithSequence` and preserve their next sequence.
- Trade receipts are reconstructed through deterministic replay from the beginning at startup, not stored as separate durable response objects. Replay assumes the exact same deterministic matching implementation and compatible binary encoding across restarts; a software upgrade could change results unless versioned replay compatibility is maintained.
- Matching outcomes are not a trading settlement guarantee. There is no account ledger, downstream delivery, network acknowledgement, external exactly-once protocol, distributed transaction, or physical power-loss validation.
- The receipt cache is in-memory and scales with the number of historically committed batches and trades. Restart replay is also unbounded; snapshotting and checkpointed receipt indexes are future work.
- On a post-`fsync` application exception, only an explicit reopen/replay can determine authoritative state; the instance will not process more requests.
- This milestone is a **prototype correctness feature**; earlier throughput benchmarks do not measure the retry protocol.

## Verification

`tests/batch_retry_test.cpp` checks duplicate success without reapplication, recovery after a simulated lost response, trade receipt reconstruction, sequence-gap/zero-sequence conflicts, and coexistence with the legacy API. CI runs CTest and ASan/UBSan. Verify the latest pull request's completed GitHub Actions results before stating that these checks passed.
