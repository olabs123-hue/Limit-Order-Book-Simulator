# Framed-batch matching executor: correctness prototype

The optional `journaled_batch_order_book.h` integrates the **version-2 committed-batch** journal with the C++17 `OrderBook`.

## Commit and recovery contract

1. With an exclusive advisory file lock held by `CommittedBatchJournal`, deep-copy the current in-memory `OrderBook` and the lifetime ID set, then validate/apply the **entire proposed batch** in order on that copy. The deep-copy constructor rebuilds all cancellation iterators, preserving FIFO queues and avoiding references into the original book. Any duplicate ID, invalid amend/cancel/reduce, invalid tick price or invalid command is rejected before the proposed batch is persisted.
2. Write the BEGIN frame, all command records, and the COMMIT frame; `fsync` the file once.
3. After `appendCommitted` succeeds, apply the accepted commands in order to the active in-memory matching engine, collecting trade results. **No client acknowledgment API is implemented.**
4. If append or in-memory application reports an exception, fail closed; refuse further work until the process reopens the log and reconstructs the book by replaying **only fully framed committed batches**.
5. Test-only crash injection directly after the completed journal append proves restart replay can apply a batch even when the former process did not apply it. A child-process `fork` test uses `_exit` to bypass normal destructor cleanup at this same boundary.

## Testing

`tests/journaled_batch_order_book_test.cpp` covers successful multi-batch state reconstruction, matching fills, order reduction and repricing, invalid late commands that must reject the whole batch before journal I/O, canceling an order submitted earlier in the same batch, unique ID enforcement across recovery, and both test-injected and abrupt-child-exit post-sync recovery.

## Important constraints

- **Performance:** The preflight now copies current resting price levels, their orders, and all historical unique order IDs, then simulates the proposed batch. Its preparation is O(resting orders + unique lifetime IDs) expected, plus the proposed batch's matching operations; it no longer replays every historical command for each batch. This still allocates and grows with the lifetime ID set and is **not** a zero-allocation low-latency matching engine. No new throughput measurements apply to it.
- **Durability:** No atomic client response/acknowledgement handshake exists; a complete batch may survive an interruption even if the caller never received success. Client retry deduplication needs an external request ID and an explicit result protocol.
- **Failure modes:** The tests model an abrupt process exit immediately after the journal returns from `fsync`. They do not simulate sudden power loss, filesystem corruption, simultaneous uncooperative writers or crashes at every write syscall. Only complete batches on the recovered file are replayable. Per-command or all-or-nothing trading settlement is not provided.
- **Compatibility:** Version-2 framed files are not compatible with the original `LOB1` journal. This prototype must not be advertised as a production trading service.

Future improvements: bounded lifetime ID archival, transactional preview state without full copies, explicit batch request/result IDs and durable outcome replay, a failpoint matrix around BEGIN/payload/COMMIT/`fsync`, and realistic mixed submit/cancel/amend performance tests.
