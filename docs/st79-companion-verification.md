# st79 companion fast-upload verification

## Scope

Capability-gated streaming between library BEGIN and COMMIT; the descriptor,
planar image, content ID, playlist, existing U sender, and single-song A/B
workflow remain unchanged. No firmware binary or release approval was added.

## Regression evidence

Command: `bunx vitest run --maxWorkers=2`

```text
Test Files  64 passed (64)
     Tests  743 passed (743)
```

The new stream test file contains 46 cases: firmware fixtures, fragmented ACKs,
garbage/CRC resync, cumulative verification, negotiated windows, fixed frame
pool reuse, cache read counts, live keepalive exclusion, payload retransmission,
RESEND after END, lost ACK queries, CLOSED recovery, three-close U fallback,
storage-error fallback, UNKNOWN_OP, capability matrix, BAD_SEQ hash-state
recovery, cancellation, failed recovery replies, cache exceptions, fragmented
DATA, four-second silence and fifteen-second END deadlines, event-driven
transport wakeup/disconnect, measured rate and report values.

`Sp1Transport.read()` and `sendSectors()` have no body changes. Required
capability flags and `evaluate()` have no changes. The numeric documentation
appendix now includes informational `FAST_UPLOAD | 13 | no`.

## Browser evidence

Playwright Chromium drove `/device` using an injected byte-level serial port
through the real Sp1Transport, Sp1Session, LibraryClient and IndexedDB library.
This is simulated hardware, not a physical SP-1 throughput measurement.

Desktop upload:

```json
{"baudRate":115200,"bufferSize":65536}
{"songs":[1],"endCount":1,"maxOutstanding":6,"streamActive":false}
```

A 40-sector, 327680-byte stored image uploaded, appeared in the playlist,
read back through Verify, and copied its XSTATS/companion report. The advanced
toggle negotiated `rxChunk:64`. The report had `fellBackToU:false` and
`sectors:40`. The firmware upload lesson displayed the last measured rate.
Post-correction page errors: `[]`.

At 420×757, three injected STALL closures finished through U with
`fellBackToU:true`; cancellation sent CLOSE then ABORT, left zero catalog songs
and no open upload, and preserved a resumable local queue. Both states had
zero horizontally overflowing elements and page errors `[]`.

## Limitations

Actual USB throughput, eMMC timing, firmware receive-chunk A/B comparison,
power-loss behavior and disconnect recovery on a physical st79 SP-1 remain
hardware acceptance items. Mock rates must not be quoted as hardware rates.
The last measured rate is session-local, and the USB A/B toggle is not persisted.
The uploader does not wrap its serial port with the diagnostic flight recorder;
there is no production 8 KiB per-frame hex trace on this path.