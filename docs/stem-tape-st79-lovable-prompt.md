# Lovable prompt — STEM TAPE fast upload stream (firmware st79)

Copy everything below the line into Lovable. It is self-contained: every
byte layout, rule, timeout and fixture the companion needs is in it. Nothing
has to be inferred from the firmware.

---

## Build: the fast upload stream for the SP-1 song library

Firmware **st79** adds a faster way to send a song's audio to the SP-1. The
multi-song library you built for st78 stays exactly as it is — same `L`
commands, same descriptor, same playlist, same UI. Only **how the sectors
travel between `L BEGIN` and `L COMMIT`** changes, and only when the device
says it supports it.

```
today (st78):  L BEGIN → U, U, U … one sector per round trip → L COMMIT     ≈ 122 KB/s
st79:          L BEGIN → L STREAM → DATA DATA DATA … END → L COMMIT
                                      ↑ 12-byte acks, cumulative
```

Today each sector waits for the device to receive, write, read back, verify
and reply before the next is sent. The stream keeps **up to six sectors in
flight** and the device acknowledges them in batches.

The firmware's own targets are 500 KB/s (first), 800 KB/s (preferred),
1 MB/s (stretch). **None of those is measured yet** — the device reports its
real figure (§7), and the companion must display the measured one, never a
target.

### Ground rules

1. **Nothing existing changes behaviour.** `sendSectors()` and
   `uploadSong()` in `src/sp1/library/flows.ts`, `LibraryClient` in
   `src/sp1/library/client.ts`, `writeSectorBulk` in `src/sp1/protocol.ts` /
   `src/sp1/bulkTransfer.ts`, the single-song A/B workflow, the local
   library (`src/sp1/library/localLibrary.ts`), playlist management and the
   whole UI keep working and keep their tests. The `U` path stays in the
   code: it is the fallback and the only path for st78 firmware.
2. **Branch on capability** (§1), never on the build tag.
3. **The stream is an optimisation, never a requirement.** Any failure to
   open or keep a stream falls back to `U` for the rest of that song. An
   upload must never fail *because* the stream failed.
4. All integers little-endian. CRC-32 is the one in `src/sp1/crc32.ts`
   (IEEE, same as zlib).
5. New code goes in `src/sp1/library/stream.ts` (+ tests in
   `src/sp1/library/__tests__/stream.test.ts`); extend
   `src/sp1/library/frame.ts`, `client.ts`, `flows.ts` and `mockDevice.ts`
   as described. Do not put stream logic in the React components.

---

## 1. Capability discovery

Two places. Use both.

**`Q` reply flags** (the `u32` you already parse; bit 12 is `CAP_MULTI_SONG`):

```ts
CAP_FAST_UPLOAD = 1 << 13   // 0x00002000
```

Add it to `CAP_FLAG` (wherever bit 12 is defined — `src/sp1/generatedProtocol`
/ `compatibility.ts`). It must not affect any existing compatibility verdict:
it is informational for the old workflow.

**`L INFO` bytes 60–63** (previously reserved, zero on st78). Extend
`LibInfo` / `parseInfo` / `encodeInfo` in `frame.ts`:

| Off | Size | Field | |
|---|---|---|---|
| 60 | u8 | `streamVersion` | `0` = no stream · `1` = this document |
| 61 | u8 | `streamWindow` | `6` |
| 62 | u16 | `streamRxChunkMax` | `1024` (diagnostic) |

```
useStream = (flags & 0x2000) !== 0 && info.streamVersion === 1 && info.streamWindow >= 1
```

Anything else → `U`, exactly as today. If `streamVersion` is a number you
do not know (2, 3…), use `U`.

| Firmware | Companion | Result |
|---|---|---|
| st78 | new | bit 13 clear → `U` (today's behaviour, unchanged) |
| st79 | old (no stream code) | works unchanged: `U` is untouched on st79 |
| st79 | new | stream, with `U` as fallback |

---

## 2. New `L` commands

Add to `OP` in `frame.ts`: `STREAM: 0x0e`, `XSTATS: 0x0f`. Add status
`BAD_SEQ: 21` to `LSTATUS`. `timeoutFor()` → 2 000 ms for both.

### 2.1 `0x0E` STREAM — open the stream

Requires an open upload (after `BEGIN`). Request, 8 bytes:

| Off | Size | Field | |
|---|---|---|---|
| 0 | u32 | `firstSeq` | the first sector you will send: `0` after `BEGIN`; `nextSeq` when resuming |
| 4 | u16 | `rxChunk` | **send `0`** (device chooses). The diagnostics toggle in §7 sends `64` |
| 6 | u16 | `flags` | `0` |

Reply `OK`, 16 bytes:

| Off | Size | Field | |
|---|---|---|---|
| 0 | u32 | `nextSeq` | = `firstSeq` |
| 4 | u16 | `window` | `6` — **use this value, do not hard-code** |
| 6 | u16 | `burst` | `3` (informational) |
| 8 | u16 | `rxChunk` | what the device settled on |
| 10 | u16 | `frameBytes` | `8208` |
| 12 | u8 | `headerBytes` | `16` |
| 13 | u8 | `ackBytes` | `12` |
| 14 | u8 | `streamVersion` | `1` |
| 15 | u8 | reserved | |

If `frameBytes !== 8208 || headerBytes !== 16 || ackBytes !== 12 ||
streamVersion !== 1`: send the canonical CLOSE frame (§3.1), follow §5, and
use `U`.

Errors:

| Status | Do |
|---|---|
| `UNKNOWN_OP` (3) | no stream in this build → `U` |
| `NO_UPLOAD` (11) | the upload was lost → restart the song from `BEGIN` |
| `BAD_SEQ` (21), payload `nextSeq:u32, hashValid:u8, 3 reserved` | `hashValid === 1` → `STREAM` again at `nextSeq`. `hashValid === 0` → `ABORT`, restart the song |
| `BAD_ARG` (20) | bug |

**After `OK` the port is not in command mode.** The next bytes you write
must be stream frames; the next bytes you read are acks. No `L`, `P`, `U`
until `DONE` or `CLOSED`.

### 2.2 `0x0F` XSTATS — the device's measurements

Request empty. Reply 96 bytes = 24 × `u32`. Add `parseXStats()`:

| # | Name | |
|---|---|---|
| 0 | `mode` | 0 none · 1 `U` · 2 stream |
| 1 | `sectors` | verified through the stream |
| 2 | `bursts` | eMMC programs |
| 3 | `resends` | |
| 4 | `dropped` | frames discarded |
| 5 | `rxWaits` | times the host outran the window |
| 6 | `rxCalls` | |
| 7 | `rxBytes` | |
| 8 | `rxUs` | µs receiving (copy + CRC) |
| 9 | `writeUs` | µs programming the eMMC |
| 10 | `readUs` | µs read-back |
| 11 | `crcUs` | µs CRC of the read-back |
| 12 | `hashUs` | µs stem checksums |
| 13 | `ackUs` | µs sending acks |
| 14 | `idleUs` | µs the device had nothing received to write — **time waiting on the link / the companion** |
| 15 | `streamMs` | |
| 16 | `burstMaxUs` | |
| 17 | `commitMs` | |
| 18 | `totalMs` | `BEGIN` → `COMMIT` reply |
| 19 | `rxChunk` | |
| 20 | `writeRetries` | |
| 21 | `blocks` | |
| 22 | `streamBytesPerSecond` | |
| 23 | `totalBytesPerSecond` | **the sustained end-to-end rate, verification and commit included** |

Call it **after `COMMIT` has replied** (words 17, 18, 23 are zero before).
On `UNKNOWN_OP`, fall back to the existing `STATS`.

---

## 3. The stream

### 3.1 Frames you send

16-byte header; DATA is followed by exactly 8,192 payload bytes (one frame =
8,208 bytes).

| Off | Size | Field | |
|---|---|---|---|
| 0 | 1 | `0xA6` | |
| 1 | 1 | `0x59` | |
| 2 | 1 | `type` | `1` DATA · `2` END · `3` QUERY · `4` CLOSE |
| 3 | 1 | `0` | |
| 4 | u32 | `seq` | DATA: sector index. END: total sector count |
| 8 | u32 | `payloadCrc` | DATA: `crc32(payload)`. Others `0` |
| 12 | u32 | `headerCrc` | `crc32(bytes 0…11)` |
| 16 | 8192 | payload | DATA only — the same bytes `img.sector(seq)` gives `U` today |

There is **no destination block** in a frame. Do not compute one.

QUERY and CLOSE are constants — send exactly these bytes:

```ts
export const FU_QUERY = Uint8Array.from([0xA6,0x59,0x03,0x00, 0,0,0,0, 0,0,0,0, 0x35,0x8F,0xDA,0x04]);
export const FU_CLOSE = Uint8Array.from([0xA6,0x59,0x04,0x00, 1,0,0,0, 0,0,0,0, 0xD2,0x94,0xAC,0x2A]);
```

### 3.2 Acks you receive

Always 12 bytes.

| Off | Size | Field | |
|---|---|---|---|
| 0 | 1 | `0xA7` | |
| 1 | 1 | `status` | `0` PROGRESS · `1` DONE · `2` RESEND · `3` CLOSED |
| 2 | 1 | `reason` | §3.5 |
| 3 | 1 | `free` | free slots, informational |
| 4 | u32 | `nextSeq` | **every sector below this is on flash, read back and verified** |
| 8 | u32 | `crc` | `crc32(bytes 0…7)` |

Ack parser: accumulate received bytes; while ≥ 12 are buffered, if byte 0 is
`0xA7` **and** the CRC matches, consume 12 and deliver; otherwise discard
one byte and try again (count it as `ackResyncBytes` for diagnostics).

| Status | Meaning | You |
|---|---|---|
| PROGRESS | `nextSeq` moved, or a reply to QUERY | `acked = max(acked, nextSeq)`; update progress |
| DONE | every sector verified; stream over; **command mode** | go to `COMMIT` |
| RESEND | the device needs `nextSeq` again | `acked = next = nextSeq; endSent = false` — send from there again, in order |
| CLOSED | stream over; **upload still open**; below `nextSeq` stands | stop writing; §5 |

### 3.3 The window — the whole of flow control

```
send DATA seq   only while   seq < acked + window
```

`acked` starts at `firstSeq`, `window` comes from the `STREAM` reply (6).
**Do not wait for an ack per sector.** Keep sending while the window is
open; stop when it is full; continue when an ack moves it.

### 3.4 Rules (each one is a firmware behaviour, not a preference)

1. **Hold the command lock for the whole stream** — from before `STREAM` is
   written until `DONE`/`CLOSED` handling has finished. The 7 s keep-alive
   `P` ping (`Sp1Session.startKeepalive`) must not be able to write. The
   device does not need pinging during a stream: it stays in transfer mode
   while one is open.
2. **Sectors strictly in order** from `firstSeq`.
3. **One `write()` per frame**: build the 8,208 bytes in one `Uint8Array`
   and write it once. Never write a header and its payload separately, and
   never `await` anything slow between the two halves of a frame — a frame
   that takes more than 3 s to arrive closes the stream.
4. **END once, after the last DATA**, `seq` = `sectorCount`. If RESEND
   arrives after END, resend from `nextSeq` and send END again.
5. **After END write nothing at all** — no QUERY, no CLOSE, no command —
   until DONE or CLOSED. Allow 15 s.
6. **Before every write, process every ack already received.** Never write
   after a CLOSED has been parsed.
7. **Silence.** No ack for 1 s while sectors are outstanding and END has not
   been sent → write `FU_QUERY` (at most once per second). No ack for 4 s
   (15 s after END) → stop, and go to §5 *without* a CLOSED.
8. **Cancel** (user pressed Cancel, tab closing): if END has not been sent,
   write `FU_CLOSE`, wait up to 1 s for CLOSED, then §5 and `ABORT`.
9. **Never pause for longer than 10 s between frames** while the window is
   open. If preparing the next frame can be slow (IndexedDB), prepare ahead
   (§4.2).

### 3.5 Reasons

| # | Name | With | Meaning | User-facing |
|---|---|---|---|---|
| 1 | `PAYLOAD_CRC` | RESEND | a sector arrived damaged | silent (count it) |
| 2 | `WRITE` | RESEND | the card refused a write | silent (count it) |
| 3 | `READBACK` | RESEND | the card could not be read back | silent (count it) |
| 4 | `VERIFY` | RESEND | read-back ≠ sent | silent (count it) |
| 5 | `FRAMING` | CLOSED | the byte stream is out of step | silent; resume |
| 6 | `BOUNDS` | CLOSED | a sector past the song's extent | bug; fall back to `U` |
| 7 | `STALL` | CLOSED | the companion stopped sending | silent; resume |
| 8 | `STORAGE_GAVE_UP` | CLOSED | the same sector failed 4 times | "The SP-1's storage reported an error" → fall back to `U` once, then fail the song |
| 9 | `END_SHORT` | CLOSED | END's count was wrong | bug; resume |
| 10 | `SEQUENCE` | RESEND | a sector went missing | silent (count it) |
| 11 | `HOST` | CLOSED | you sent CLOSE | — |

---

## 4. Implementation in the companion

### 4.1 Transport: an event-driven read, and a bigger buffer

`Sp1Transport.read()` in `src/sp1/protocol.ts` polls every 8 ms
(`setTimeout(r, 8)`). That is fine for commands and **must not be used for
acks** — 8 ms is a quarter of a window at the target rate.

- **Leave `read()` exactly as it is** (it is deliberately verbatim from the
  Tape Looper companion and existing tests depend on it).
- Add to `Sp1Transport`:

  ```ts
  /** Resolves as soon as at least one byte is buffered, or at the deadline
   *  (returning an empty array). Never polls. */
  readAvailable(timeoutMs: number): Promise<Uint8Array>
  ```

  Implement it by having `pump()` resolve a pending waiter when it appends
  bytes. It takes everything buffered and empties the buffer. Reject on
  `closed` / `streamEnded` exactly as `read()` does.
- Extend `LibraryLink` (`client.ts`) with `readAvailable`, and implement it
  in the session adapter and in `MockLibraryDevice`.
- In `src/routes/device.tsx` the port is opened with
  `port.open({ baudRate: BAUD_RATE })`. Add **`bufferSize: 65536`** (Web
  Serial's default is 255 bytes). Do the same in
  `src/diagnostics/firmwareConsole.ts` only if it shares that port object.
  Widen the `SerialLikePort.open` option type accordingly.
- If the diagnostic trace (`src/diagnostics/trace.ts`, the recording port)
  wraps this port, it must not copy or hex-format 8 KB frames per write
  during a stream: record one coalesced entry per stream (bytes, frames,
  duration) plus every ack.

### 4.2 Frames prepared ahead

`PreparedImage.sector(seq)` is async (IndexedDB, 512 KiB chunks). On the hot
path that `await` is the companion's bottleneck.

Build a small **frame cache** in `stream.ts`:

- A frame is one `Uint8Array(8208)`: header at 0, payload at 16,
  `payloadCrc` and `headerCrc` filled in. Build it once.
- Keep frames for `[acked, acked + 4 × window)` — the window itself plus
  read-ahead. A frame is dropped only when `acked` passes it (a RESEND
  needs the frames from `nextSeq` again, and they must come from the cache,
  not from IndexedDB).
- A background filler keeps the cache topped up, reading the image in runs
  (ideally one 512 KiB chunk → 64 sectors at a time) rather than sector by
  sector. If `PreparedImage` can expose
  `sectors(from, count): Promise<Uint8Array>`, add it (keep `sector()`);
  otherwise call `sector()` in the filler, off the send loop.
- Reuse buffers (a pool of `4 × window` frames) instead of allocating 8 KB
  per sector.

### 4.3 The send loop

```ts
// src/sp1/library/stream.ts
export interface StreamResult {
  outcome: "done" | "closed" | "silent";
  nextSeq: number;          // from the last ack
  reason: number;           // for "closed"
  resends: number; queries: number; ackResyncBytes: number;
}

export async function streamSectors(
  link: LibraryLink,            // already inside link.run(): the lock is held by the caller
  img: PreparedImage,
  firstSeq: number,
  window: number,
  onVerified: (nextSeq: number) => void,
  signal?: AbortSignal,
): Promise<StreamResult>
```

Logic (single async function; `readAvailable` is the only thing it waits on
when the window is full):

```
acked = next = firstSeq;  endSent = false;  lastHeard = now;  lastQuery = 0
loop:
    drain parsed acks:                         // rule 6
        PROGRESS: acked = max(acked, a.nextSeq); lastHeard = now; onVerified(acked)
        RESEND:   acked = next = a.nextSeq; endSent = false; resends++; lastHeard = now
        DONE:     return { outcome: "done", nextSeq: a.nextSeq }
        CLOSED:   return { outcome: "closed", nextSeq: a.nextSeq, reason: a.reason }
    if signal.aborted and !endSent: write FU_CLOSE; wait ≤ 1 s for CLOSED; return closed
    if next < total and next < acked + window:
        await link.write(frameCache.get(next)); next++
        continue                                // back to the top: acks first
    if next == total and !endSent:
        await link.write(END(total)); endSent = true
        continue
    // window full, or everything sent: wait for the device
    bytes = await link.readAvailable(250); feed the ack parser
    if nothing parsed:
        quiet = now - lastHeard
        if quiet > (endSent ? 15000 : 4000): return { outcome: "silent", nextSeq: acked }
        if !endSent and quiet > 1000 and now - lastQuery > 1000: write FU_QUERY; lastQuery = now
```

Also poll the ack parser non-blockingly at the top of each iteration (take
whatever `pump()` has buffered) so acks arriving *while* frames are being
written are seen without waiting.

`onVerified` drives the progress bar: **progress is `nextSeq × 8192`
verified bytes**, not bytes written.

### 4.4 `sendSectors()` and `uploadSong()` in `flows.ts`

Keep `sendSectors()` (the `U` loop) as it is, and add the stream in front of
it:

```ts
async function sendSectorsFast(client, img, from, onProgress): Promise<number /* nextSeq reached */>
```

```
closes = 0
seq = from
while seq < img.sectorCount:
    r = await client.stream(seq, img, onVerified)        // §4.5
    if r.outcome == "done": return img.sectorCount
    // closed or silent → §5
    await sleep(600); link.drain()
    st = await client.uploadStatus()                     // retry once after 600 ms on LinkError
    if !st.open || !st.hashValid: throw (caller ABORTs and restarts the song)
    seq = st.nextSeq
    closes++
    if r.reason == STORAGE_GAVE_UP or closes >= 3: return seq   // caller finishes with U
return seq
```

In `uploadSong()`:

```
b = await client.begin(...)
if useStream:
    reached = await sendSectorsFast(client, img, 0, onProgress)
    if reached < img.sectorCount:
        st = await client.uploadStatus()
        await sendSectors(client, st.startBlock, st.nextSeq, img, onProgress)   // U fallback
else:
    await sendSectors(client, b.startBlock, 0, img, onProgress)                 // today's path
commit ...                                                                       // unchanged
```

The existing `INCOMPLETE` → `uploadStatus()` → resend → `COMMIT` recovery
and the `VERIFY_FAILED` → `ABORT` rule stay exactly as they are; the resend
inside it may use the stream.

After `COMMIT`: `client.xstats()` (fall back to `client.stats()` on
`UNKNOWN_OP`), and return it in `UploadOutcome` (add
`xstats: XStats | null`; keep `stats`).

`runBatch()` needs no change: it calls `uploadSong()` per song.

### 4.5 `LibraryClient`

- `streamOpen(firstSeq, rxChunk = 0)` → parsed reply; throws `LibraryError`
  as usual (`BAD_SEQ` carries a payload — add a `badSeqDetail(e)` helper
  like `noSpaceDetail`).
- `xstats()`.
- `stream(firstSeq, img, onVerified, signal?)`: **one `link.run()`** that
  writes the `STREAM` request, reads its reply, and — on `OK` — runs
  `streamSectors()` inside the same lock, returning its `StreamResult`.
  It must not go through `call()`'s retry loop once the stream is open.
  `MUTATING_OPS` is unchanged (`STREAM` does not change the catalog).

### 4.6 Progress and UI

No visual redesign. Within the existing upload progress UI:

- `UploadProgress.bytesSent` = verified bytes (`nextSeq × 8192`).
- Show the live rate (verified bytes ÷ elapsed, smoothed over ~2 s) and the
  remaining-time estimate from it. Replace the fixed 122 KB/s estimate with
  the measured rate once ≥ 2 s of data exists; before that, estimate from
  the last completed upload's `totalBytesPerSecond` if known, else the old
  figure.
- Phases stay `begin → sending → committing → done`.
- After the upload, the existing diagnostics panel
  (`src/device/SongLibraryPanel.tsx` shows `UploadStats`) additionally shows
  the `XStats` breakdown (§7).
- Wording: say "fast transfer" only in diagnostics. A fallback to `U` is not
  an error and shows no warning — just the slower rate.

---

## 5. Recovery, precisely

**After CLOSED, or after silence (rule 7), or after any exception inside the
stream:**

1. Stop writing. Release nothing yet (keep the lock until step 3 is done).
2. Wait **600 ms**. `link.drain()`.
3. `L UPLOAD_STATUS`. If it times out or answers `E`/garbage: wait 600 ms,
   drain, try once more. If that fails too: `LinkError` (existing handling —
   the outcome is unknown; reconnect and resync as today).
4. `open && hashValid` → resume at `nextSeq` (stream again, or `U` per §4.4).
   Otherwise `ABORT` and restart the song from `BEGIN`.

**Disconnect / power loss / tab closed mid-stream:** exactly as today.
Leaving transfer mode discards the open upload; the catalog is untouched and
the partial song was never listed. On reconnect, sync as usual
(`INFO` + `LIST`); the existing batch-resume logic re-queues the song.

**An incomplete song can never appear on the device** — that is enforced by
the firmware at `COMMIT`, not by the companion. Do not add companion-side
"repair" of partial uploads.

---

## 6. Mock device and tests

### 6.1 `MockLibraryDevice` (`src/sp1/library/mockDevice.ts`)

Add, behind an option `stream: boolean` (default **false** so every existing
test still exercises `U`):

- `INFO` bytes 60–63; `Q` flag bit 13.
- `STREAM` with the errors of §2.1; `XSTATS`.
- Stream mode: parse frames from written bytes (they may arrive split across
  writes at any byte boundary — test that); verify `headerCrc` (bad →
  CLOSED `FRAMING`); DATA: verify `payloadCrc` (bad → RESEND `PAYLOAD_CRC`,
  discard following frames until `nextSeq` arrives); accept only
  `seq == nextExpected`; a seventh unverified sector is **not consumed**
  until one is verified; "verify" sectors in bursts of up to 3 on a
  simulated clock; emit cumulative acks; END only at the right count and
  with nothing owed; after CLOSED discard input until 250 ms of simulated
  quiet; QUERY → ack; CLOSE → CLOSED `HOST`.
- Fault options: `damageSeq`, `dropAcks: n`, `writeFailSeq` (+ count),
  `closeAtSeq` with a reason, `stallAcksMs`.
- Sectors accepted by the stream and by `U` feed the **same** upload state
  (`nextSeq`, stem checksums): mixing them must commit.

### 6.2 Tests to write (`stream.test.ts`, and additions to `flows.test.ts`)

1. Header/ack builders and parser against **every fixture in §8**.
2. `FU_QUERY` and `FU_CLOSE` equal the §8 bytes; neither contains
   `0x50 0x52 0x57 0x4D 0x46 0x58 0x51 0x55 0x4C` (`P R W M F X Q U L`).
3. Happy path: a 40-sector song commits; ≤ `window` sectors ever
   outstanding; exactly one END; `COMMIT` sent only after DONE.
4. No command byte is written between `STREAM`'s reply and DONE/CLOSED
   (assert on the mock's write log; run a keep-alive timer during the test).
5. A damaged sector → RESEND → resent from `nextSeq` → commits; the frames
   came from the cache (count `img.sector()` calls).
6. Lost acks → QUERY → completes.
7. RESEND after END → END sent again → DONE.
8. CLOSED (`STALL`) mid-song → 600 ms → `UPLOAD_STATUS` → second stream at
   `nextSeq` → commits.
9. Three CLOSED → the rest goes by `U` → commits.
10. `STORAGE_GAVE_UP` → `U` immediately.
11. `STREAM` → `UNKNOWN_OP` → whole song by `U`.
12. Capability matrix: bit 13 clear → **no `STREAM` byte is ever written**
    (same style as the existing "L is never sent to old firmware" test,
    using `client.sent`).
13. `BAD_SEQ` with `hashValid 0` → `ABORT`; with `1` → reopened at `nextSeq`.
14. Cancel mid-stream → `FU_CLOSE` → `ABORT`; the mock's library is unchanged.
15. Acks split across reads at every byte boundary; one garbage byte before
    an ack is skipped.
16. Progress callback is monotonic and equals verified bytes.
17. All existing tests pass unmodified with `stream: false`.

---

## 7. Diagnostics panel additions

Show after each upload (from `XSTATS`), labelled "measured by the SP-1":

- **Sustained rate** = `totalBytesPerSecond` (KB/s and MB/s), and
  `totalMs` — this is the headline number.
- Stream rate = `streamBytesPerSecond`; `commitMs`.
- Where the device's time went, as a bar or percentages of
  `streamMs × 1000`: `writeUs`, `readUs`, `crcUs`, `hashUs`, `ackUs`,
  `idleUs` ("waiting for data"), and `rxUs` separately ("receiving").
- Counters: `mode`, `sectors`, `bursts`, `resends`, `dropped`, `rxWaits`,
  `writeRetries`, `burstMaxUs`, `rxChunk`.
- From the companion: its own wall-clock rate, `queries`, `resends`,
  `ackResyncBytes`, time spent in `img.sector()`/cache fills, and whether
  the song fell back to `U`.

Add one **advanced toggle** in the diagnostics drawer, off by default and
not persisted: *"USB receive: 64-byte transfers (A/B test)"*. When on,
`STREAM` is sent with `rxChunk = 64`. It exists so the firmware's USB
change can be measured on real hardware; it does nothing else.

Add a **"Copy upload report"** button that copies the XSTATS words, the
companion's counters, song size and browser/OS as text — this is what gets
sent back to firmware development.

---

## 8. Fixtures (generated by the firmware's own code)

```
DATA  seq=7  payloadCrc=0x12345678    A6 59 01 00 07 00 00 00 78 56 34 12 DF 0E C3 84
DATA  seq=0  payload[i]=(7*i+3)&0xFF  A6 59 01 00 00 00 00 00 BF F7 5E B6 F2 02 8F F3
             → crc32(payload) = 0xB65EF7BF
END   seq=6                           A6 59 02 00 06 00 00 00 00 00 00 00 8C ED 77 2D
QUERY                                 A6 59 03 00 00 00 00 00 00 00 00 00 35 8F DA 04
CLOSE                                 A6 59 04 00 01 00 00 00 00 00 00 00 D2 94 AC 2A

ack PROGRESS free=5 nextSeq=42        A7 00 00 05 2A 00 00 00 D6 F1 C5 C2
ack DONE     free=6 nextSeq=6         A7 01 00 06 06 00 00 00 34 90 F6 C9
ack RESEND   reason=1 free=4 nextSeq=2   A7 02 01 04 02 00 00 00 3B 9D E0 C6
ack CLOSED   reason=7 free=6 nextSeq=3   A7 03 07 06 03 00 00 00 97 41 B2 74
ack CLOSED   reason=11 free=6 nextSeq=5  A7 03 0B 06 05 00 00 00 30 DE 1B 26

L STREAM request (firstSeq 0, rxChunk 0, flags 0)
      4C 0E 08 00 00 00 00 00 00 00 00 00 1E DA 26 2A
L STREAM reply OK (nextSeq 0, window 6, burst 3, rxChunk 1024, frame 8208, hdr 16, ack 12, v1)
      6C 0E 00 10 00 00 00 00 00 06 00 03 00 00 04 10 20 10 0C 01 00 27 04 C4 4A
L STREAM reply BAD_SEQ (nextSeq 0, hashValid 1)
      6C 0E 15 08 00 00 00 00 00 01 00 00 00 69 5A 2E E6
L XSTATS request
      4C 0F 00 00 2F 9E 1D F4
```

Example sequence (six sectors, the third damaged in transit):

```
→ L STREAM (firstSeq 0)                ← OK (window 6)
→ DATA 0   → DATA 1   → DATA 2 (damaged)   → DATA 3   → DATA 4   → DATA 5   → END 6
← PROGRESS nextSeq=1
← PROGRESS nextSeq=2
← RESEND   reason=1 nextSeq=2          (3, 4, 5 and the END were discarded by the device)
→ DATA 2   → DATA 3   → DATA 4   → DATA 5   → END 6
← PROGRESS nextSeq=3
← PROGRESS nextSeq=4
← PROGRESS nextSeq=5
← DONE     nextSeq=6
→ L COMMIT                             ← OK (songId, generation, position)
→ L XSTATS                             ← 96 bytes
```

---

## 9. Firmware page

No new front-panel gesture in st79. Two text changes only:

- In the hardware timeline (`src/guide/hardwareTimeline.ts`) add **st79**:
  "Faster song uploads (streamed transfer). Fast-forward and rewind hold a
  steady speed when storage cannot keep up." Do not state a speed.
- Where upload time is described in the lessons, say it depends on the
  firmware and show the measured rate from the last upload if there is one.

---

## 10. Do not

- Do not remove or alter the `U` path, `sendSectors()`, the A/B workflow, or
  any existing test's expectations.
- Do not send `STREAM` unless bit 13 **and** `streamVersion === 1`.
- Do not send any command while a stream is open; do not let the keep-alive
  fire.
- Do not send a destination block, and do not compute one.
- Do not use `Sp1Transport.read()` (8 ms poll) for acks.
- Do not `await img.sector()` on the send path; do not allocate per frame.
- Do not write anything after END except in response to RESEND.
- Do not treat a RESEND or a fallback to `U` as an error in the UI.
- Do not show a target speed as if it were measured.
- Do not compress or transform the song image: it is the same planar PCM
  image, byte for byte, with the same checksums and the same `contentId`.
- Do not persist the A/B diagnostics toggle.
