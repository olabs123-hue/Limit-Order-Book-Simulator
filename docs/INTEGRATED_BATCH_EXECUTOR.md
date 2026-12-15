# Framed-batch matching executor: correctness prototype

The optional `journaled_batch_order_book.h` integrates the **version-2 committed-batch** journal with the C++17 `OrderBook`.

## Commit and recovery contract

1. With an exclusive advisory file lock held by `CommittedBatchJournal`, replay all previously committed commands into a separate temporary `OrderBook` and validate/apply the **entire proposed batch** in order there. Any duplicate ID, invalid amend/cancel/reduce, invalid tick price or invalid command is rejected before the proposed batch is persisted.
2. Write the BEGIN frame, all command records, and the COMMIT frame; `fsync` the file once.
3. After `appendCommitted` succeeds, apply the accepted commands in order to the active in-memory matching engine, collecting trade results. **No client acknowledgment API is implemented.**
4. If append or in-memory application reports an exception, fail closed; refuse further work until the process reopens the log and reconstructs the book by replaying **only fully framed committed batches**.
5. Test-only crash injection directly after the completed journal append proves restart replay can apply a batch even when the former process did not apply it. A child-process `fork` test uses `_exit` to bypass normal destructor cleanup at this same boundary.

## Testing

`tests/journaled_batch_order_book_test.cpp` covers successful multi-batch state reconstruction, matching fills, order reduction and repricing, invalid late commands that must reject the whole batch before journal I/O, canceling an order submitted earlier in the same batch, unique ID enforcement across recovery, and both test-injected and abrupt-child-exit post-sync recovery.

## Important constraints

- **Performance:** The preflight is intentionally conservative and O(history + current batch) per submitted batch. It replays all prior accepted commands to avoid copying the production book's linked-list iterators. It is not a low-latency matching-engine design. No new throughput measurements apply to it.
- **Durability:** No atomic client response/acknowledgement handshake exists; a complete batch may survive an interruption even if the caller never received success. Client retry deduplication needs an external request ID and an explicit result protocol.
- **Failure modes:** The tests model an abrupt process exit immediately after the journal returns from `fsync`. They do not simulate sudden power loss, filesystem corruption, simultaneous uncooperative writers or crashes at every write syscall. Only complete batches on the recovered file are replayable. Per-command or all-or-nothing trading settlement is not provided.
- **Compatibility:** Version-2 framed files are not compatible with the original `LOB1` journal. This prototype must not be advertised as a production trading service.

Future improvements: constant-time or transactional preview state (instead of replaying the entire history), explicit batch request/result IDs and durable outcome replay, a failpoint matrix around BEGIN/payload/COMMIT/`fsync`, and realistic mixed submit/cancel/amend performance tests.
