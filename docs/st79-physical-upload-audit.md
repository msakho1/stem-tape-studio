# ST79 physical-upload audit (read-only)

## Status

Reviewed companion commit `87b7430`. No transfer or application code was changed.

The supplied physical result is an 89.3 MB song in approximately 5 minutes 8
seconds (308 seconds). The physical upload report, XSTATS reply, STREAM reply,
and serial trace were not supplied and are not present in repository telemetry.
Therefore the actual transfer path and remaining bottleneck are **not yet
established**. The figures below derived only from size and duration are
estimates, not device measurements.

## 1. What the elapsed-time observation proves

For decimal megabytes and kilobytes:

```text
89,300,000 bytes / 308 s = 289,935.065 B/s = 289.935 kB/s
289.935 / 288 = 1.006719  (0.6719% above 288 kB/s)
89.3 MB at exactly 288 kB/s = 310.069 s
89.3 MB at the previous nominal 122 kB/s U rate = 731.967 s (12 min 11.967 s)
```

The result is remarkably close to 288 kB/s and is 2.377 times the nominal 122
kB/s U baseline. That makes ST79 with a CDC/link limit plausible, but elapsed
time alone cannot distinguish full ST79, mixed ST79 + U, or a different U run.

Protocol framing overhead cannot explain the five-minute duration:

```text
ST79 DATA: 8208 / 8192 - 1 = 0.195312%
U request: 8209 / 8192 - 1 = 0.207520%
```

At the observed rate the link uses 2.319 Mbit/s, 19.329% of USB Full Speed's
12 Mbit/s signaling rate. Payload alone at 12 Mbit/s would take 59.533 seconds;
that is a theoretical bound, not an expected CDC application throughput.

## 2. Exact path-selection logic

`src/sp1/library/flows.ts:185-187`:

```ts
export function useFastUpload(flags: number, info: LibInfo | null): boolean {
  return (flags & CAP_FLAG.FAST_UPLOAD) !== 0 && info?.streamVersion === 1 && (info.streamWindow ?? 0) >= 1;
}
```

`src/sp1/library/flows.ts:243-249` selects stream first only when that gate
passes, then finishes any unverified remainder through `sendSectors()` (U):

```ts
const fast = useFastUpload(client.capabilityFlags, client.negotiatedInfo);
const transfer = async (start: number, from: number) => {
  const reached = fast && !companion.fellBackToU ? await sendSectorsFast(client, img, from, companion, progress, signal) : from;
  if (reached < img.sectorCount) {
    const st = fast ? await client.uploadStatus() : null;
    if (st && (!st.open || !st.hashValid)) throw new UploadLostError("upload state was lost before fallback");
    await sendSectors(client, st?.startBlock ?? start, st?.nextSeq ?? reached, img, progress);
  }
};
```

### Definitive interpretation once the report is available

Let `totalSectors = Companion.songBytes / 8192`.

| Evidence | Established path |
|---|---|
| `XSTATS.mode === 2`, `XSTATS.sectors === totalSectors`, `Companion.fellBackToU === false` | Entire song audio used ST79 streaming |
| `XSTATS.mode === 2`, `0 < XSTATS.sectors < totalSectors`, `Companion.fellBackToU === true` | ST79 streamed a prefix; U completed the song |
| `XSTATS.mode === 1`, `XSTATS.sectors === 0` | U only; no sectors completed through ST79 |
| XSTATS unavailable, `fellBackToU === true` | A fallback occurred, but the streamed prefix requires other evidence |
| XSTATS unavailable, `fellBackToU === false` | Not sufficient to distinguish full ST79 from U selected from the outset |

`fellBackToU` alone is not a path identifier: it starts as `false` and is not
set merely because the initial capability gate chooses U.

## 3. Measurements that cannot be retrieved retroactively here

`src/sp1/library/stream.ts:177-181` defines the complete copied report:

```ts
export function uploadReport(out: import("./flows").UploadOutcome, browserOS: string): string {
  return ["STEM TAPE upload report", `Browser / OS: ${browserOS}`, `Song size: ${out.companion.songBytes} bytes`,
    `XSTATS (measured by the SP-1): ${out.xstats ? JSON.stringify(out.xstats) : "unavailable"}`,
    `Companion: ${JSON.stringify(out.companion)}`, `STATS: ${JSON.stringify(out.stats)}`].join("\n");
}
```

The reported physical run predates report persistence: its result existed only
in `client.lastUpload`, and the supplied JSON did not include it. The diagnostics
correction now saves each completed `UploadOutcome` to local storage, restores it
across refreshes/disconnections, and embeds it in downloaded diagnostic JSON.
`lastMeasuredRate` remains session-local. The original physical measurements
cannot be reconstructed retroactively.

### Requested-field availability

| Requested evidence | Current source | Available for the reported physical run? |
|---|---|---|
| Device sustained throughput | `XSTATS.totalBytesPerSecond` | No physical value supplied |
| Stream-only throughput | `XSTATS.streamBytesPerSecond` | No physical value supplied |
| Device receive timing | `XSTATS.rxUs`, `rxCalls`, `rxBytes`, `rxWaits`, `rxChunk` | No physical values supplied |
| Device storage/verification timing | `writeUs`, `readUs`, `crcUs`, `hashUs`, `ackUs`, `idleUs`, `streamMs`, `commitMs`, `totalMs` | No physical values supplied |
| Device retransmissions | `XSTATS.resends`, `dropped`, `writeRetries` | No physical values supplied |
| Companion retransmissions | `Companion.resends`, `queries`, `ackResyncBytes`, `cacheFillMs` | No physical values supplied |
| Fallback yes/no | `Companion.fellBackToU` | No physical value supplied |
| Negotiated window | `Companion.negotiatedWindow` plus verbatim `negotiations[]` from STREAM replies | Not captured for the old run; included in new reports |
| Fallback count and CLOSE reasons | `Companion.fallbacks[]` with sector, reason and CLOSE code | Not captured for the old run; included in new reports |

The specification and mock both use window 6. That is **not evidence that the
physical run negotiated 6**. Only the physical STREAM reply can establish it.

## 4. Bottleneck criteria (not a diagnosis without XSTATS)

The 288 kB/s coincidence is a strong reason to inspect CDC first, but it does
not prove that CDC is the limiter. Use the physical counters as follows:

- High `idleUs / (streamMs × 1000)` means the device waited for link/companion
  data. Combine it with `rxUs`, `rxCalls`, `rxBytes`, and `rxChunk` to assess
  CDC delivery rather than assuming the limit from the headline rate.
- Low idle time with substantial `writeUs + readUs + crcUs` points to eMMC
  programming/read-back/verification instead.
- High `rxWaits` with low idle time indicates the host outran the receive
  window; inspect device processing and storage backpressure.
- Significant `Companion.cacheFillMs` identifies IndexedDB/frame preparation
  as companion-side delay.
- `streamBytesPerSecond` substantially above `totalBytesPerSecond`, together
  with significant `commitMs`, identifies commit overhead rather than stream
  throughput as the difference.
- `resends`, `dropped`, `writeRetries`, `queries`, and ACK resync bytes must be
  checked before treating the link as clean.

No one of these branches can be selected from the supplied 308-second result.

## 5. Why the connection log falsely says no song exists

`src/routes/device.tsx:280-302` contains incompatible legacy and multi-song
branches:

```ts
setReadingDevice(true);
if (libMode === null || libMode === "v13-storage") await t.readIndex();
setLibrary(t.library);
setReadingDevice(false);
// ...
const lib = t.library;
if (lib?.active) {
  // log active legacy song
} else {
  say("No song has been written to this SP-1 yet.");
}
```

`StemTapeTransport.library` starts as `null`
(`src/sp1/transport.ts:203-205`). On st78/st79, `libMode === "library"`, so
`t.readIndex()` is deliberately skipped and `t.library` remains `null`. The
subsequent `else` therefore prints the false message even when `L INFO` and
`L LIST` report songs.

The actual multi-song state follows a separate path: `syncDevice()` calls
`client.info()`, `client.list()`, and `client.get()` in
`src/sp1/library/flows.ts:81-103`. The playlist's `info.songCount` is the
relevant evidence. The legacy connection-log message is neither a library
query nor proof that storage is empty.

## 6. Evidence required to close the audit

For a new physical run: `/device` → **last upload report** → **Copy upload
report**. The button is outside collapsed diagnostics and remains available
after disconnect and refresh. The complete text includes XSTATS, Companion,
STATS, negotiated STREAM windows, transfer path, fallback reasons,
retransmissions and measured BEGIN→COMMIT throughput. **Download diagnostic
report** includes the same persisted object and text under `libraryUpload` and
`libraryUploadReport`.

The original run cannot be recovered after its page session ended. A new
physical upload is required to close that run's path and bottleneck questions.

Until those values are supplied, the defensible conclusion is:

```text
Transfer path: UNCONFIRMED
Physical XSTATS/retransmissions/fallbacks/timing: NOT AVAILABLE IN THE SUPPLIED EVIDENCE
Negotiated window: UNCONFIRMED (6 is only the specification/mock value)
Estimated wall throughput: 289.935 kB/s for decimal 89.3 MB over 308 s
CDC bottleneck: PLAUSIBLE, NOT PROVEN
"No song has been written" log: CONFIRMED FALSE MULTI-SONG LEGACY-STATE LOG
```
