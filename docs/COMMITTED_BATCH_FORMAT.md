# Experimental committed-batch journal — format and recovery

This document describes an **educational POSIX batch-log experiment**. The format in `committed_batch_journal.h` is **distinct from** the older `LOB1` record file in `durable_command_log.h`; old files must not be opened with the new decoder. The new component is not wired into the live `JournaledOrderBook` API.

## On-disk layout

Each batch is a contiguous sequence:

```text
24-byte BEGIN frame  |  N × 32-byte LOB1 commands  |  24-byte COMMIT frame
```

The BEGIN and COMMIT frames encode a separate 32-bit magic (`LBH2` / `LBC2`), version 2, monotonically increasing unsigned 64-bit sequence number, command count and CRC32 of the command payload. All multi-byte integers are little endian. The batch limit is 4,096 commands. Each inner command is independently validated and checksummed using the existing LOB1 record codec.

## Write and acknowledgment boundary

1. Validate every command and prepare the entire framed batch in memory.
2. Append the BEGIN frame, all commands, then the COMMIT frame.
3. Call `fsync` **once** for the file. Only on success does `appendCommitted` return and expose commands to the caller.
4. A write or sync error marks the journal unusable until reopen/recovery. The caller cannot safely assume whether the batch was persisted after an ambiguous error.

The experiment holds a nonblocking **exclusive `flock`** on the journal file while open, rejecting a second participating writer on Linux/macOS. This lock is advisory: it does not prevent non-cooperating processes modifying the file. Newly created journal directory entry persistence is not ensured by a separate directory `fsync`.

## Recovery rules

- Complete BEGIN, exactly N command records, and complete matching COMMIT frame with valid CRC: accept the entire batch into the replay sequence.
- Truncated BEGIN, command payload or COMMIT **at end of file**: truncate the entire incomplete batch back to its starting offset and synchronize that repair.
- Any complete but invalid BEGIN, payload, CRC, sequence number or COMMIT: **fail closed** rather than silently dropping corruption.
- Valid complete frames observed after a process crash **may** be recovered even if the process crashed before receiving an `fsync` return. They are treated as committed by the frame protocol; a missing client acknowledgement must not be interpreted as proof of rollback.

The commitment decision is defined for **complete frames on the recovered file**; it is not a guarantee against faulty storage hardware, uncoordinated external writers, power-loss reordering, mid-file corruption or bit rot.

## Verification

`tests/committed_batch_journal_test.cpp` covers two committed batches and replay, partially written COMMIT footer, truncated trailing header, a full corrupt payload, pre-write batch rejection and second-writer exclusion. CI compiles/runs under the main test suite and ASan/UBSan.

## Remaining work

This class intentionally returns stored `Command` objects rather than applying them to `OrderBook`. A later integration needs **batch-level command validation against speculative intermediate book state**, deterministic replay of committed batches, an explicit client-acknowledgment contract, and crash injection at every individual write/sync phase. No performance or exchange durability claim is made by the framing tests alone. The previous group-fsync microbenchmark is a **different non-framed** journal experiment and its throughput does not apply to this format.
