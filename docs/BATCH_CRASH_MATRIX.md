# Framed batch crash-boundary test matrix

This report describes the deterministic recovery tests in `tests/batch_failure_matrix_test.cpp`.

## Tested surface

A version-2 frame with two commands contains a 24-byte BEGIN, two 32-byte command records, and a 24-byte COMMIT: **112 bytes**. Every one of its **112 incomplete trailing prefixes** is tested by first writing two valid batches to a temporary file, then truncating the second batch to a precise byte boundary and reopening the journal.

For each incomplete prefix, the test checks that:

- The earlier complete batch (sequence 1) remains accessible.
- **No command from the interrupted second batch is replayed.**
- The incomplete suffix is removed and the on-disk length returns to the earlier committed boundary.
- A new batch can be appended and recovered using the next correct sequence number.

Additional tests check that a fully present second frame is recovered; bit flips across representative header, payload and footer offsets fail closed without truncating the file; and a **separate child process** cannot obtain a second cooperating writer lock while the parent holds it.

## Important distinction

These tests manipulate local file bytes and simulate outcomes consistent with interrupted writes. They **do not** emulate power loss, disk-controller cache reordering, durable directory creation, torn sector writes, or adversarial corruption that recalculates checksums. They do not prove filesystem or hardware crash consistency, nor do they establish a client acknowledgement contract.

A complete and valid batch visible after restart is replayed, even if the original caller was interrupted before receiving success. A truncated terminal batch is discarded. A fully sized but invalid batch is rejected, not silently repaired.

## Verification

The test target `batch_failure_matrix_tests` is registered under CTest and therefore runs in the repository's normal Linux CI and ASan/UBSan jobs. Verify the current pull request's completed GitHub Actions results before treating the full matrix as passed.

This matrix applies only to the `CommittedBatchJournal` version-2 framed format; it does not cover the older `LOB1` per-record journal.
