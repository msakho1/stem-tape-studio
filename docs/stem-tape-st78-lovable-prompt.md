# Lovable prompt — STEM TAPE multi-song library (firmware st78)

Copy everything below the line into Lovable. It is self-contained: every
command, byte layout, status code, timeout and LED frame the companion needs is
in it. Nothing has to be inferred from the firmware.

---

## Build: the STEM TAPE song library and device playlist

The SP-1's new firmware (**st78**) can hold up to **64 songs** and an ordered
**playlist**, and the player moves between songs from the front panel. Build
the companion side: a persistent library of prepared songs, a device playlist
the user arranges by drag and drop, batch upload, add / replace / delete,
storage reporting, the selected-song indicator, sync and transfer progress,
recovery from interruption — and the updated Firmware page lessons for the new
front-panel gestures.

**The SP-1 is the authority.** It assigns song IDs, decides where audio is
stored, and owns the playlist order and the selection. The companion asks and
is told. Never compute a block address or a song ID in the companion.

### Ground rules

1. **Do not change the existing single-song workflow.** `src/sp1/upload.ts`,
   the A/B index code (`activeIndex.ts`, `stemIndex.ts`), `compatibility.ts`
   and their tests must keep passing unmodified in behaviour. Firmware older
   than st78 has only that workflow. Add the library beside it.
2. **Branch on capability, never on a version string.** §2 below.
3. **Reuse what exists**: `Sp1Transport` / `Sp1Session` (`src/sp1/protocol.ts`),
   the bulk `U` writer (`src/sp1/bulkTransfer.ts`), `crc32.ts`, the planar
   song-image builder and the FNV-1a checksums already used for the STIX
   record. The song image and its checksums are **unchanged**.
4. All integers little-endian. Text is UTF-8, NUL-padded, not guaranteed
   NUL-terminated; truncate on a character boundary.
5. Put the new protocol code in `src/sp1/library/` with a mock device and unit
   tests using the byte fixtures in §9.

---

## 1. What to build

### 1.1 Local song library (persistent)

A persistent collection of **prepared songs** in the companion (IndexedDB —
the prepared planar image is large, keep it out of memory and out of
localStorage). For each: title, artist, BPM, downbeat, duration, the prepared
song image, its four stem checksums and song checksum, its size in blocks,
and a **`contentId`**: the first 16 bytes of the SHA-256 of the planar song
image. `contentId` is how a local song is recognised on a device (§7.1).

Preparing a song (the existing stem-import and `prepare` pipeline) adds it to
this library. It can then be sent to any number of devices without preparing
it again.

### 1.2 Device view

When a device is connected, show:

- **Storage**: total, used and free in bytes, a bar, and "largest song that
  fits" (from `largest_free_blocks`). Song count as `n / 64`.
- **The device playlist**, in device order: position, title, artist, duration,
  BPM, size. The **selected song** is marked (it is the one the SP-1 will
  play).
- Per song: **Select**, **Replace…**, **Delete**, **Verify**.
- **Drag and drop to reorder.** On drop, send the whole new order (§5.9). No
  audio is re-sent — say so in the UI ("Reordering is instant").
- **Add songs**: pick one or many from the local library → batch upload
  (§7.4), with a queue showing per-song and overall progress, bytes/s, and
  time remaining.
- Each local song shows whether it is **on this device** (matched by
  `contentId`), and device songs with no local match show as **device only**
  (metadata visible; can be selected, verified, deleted; cannot be downloaded).
- A diagnostics drawer: firmware build tag, protocol version, storage mode,
  generation, and the last upload's `STATS` (§5.13).

### 1.3 Storage modes — three screens

After connecting, the device is in one of these (§2):

| Mode | Show |
|---|---|
| **Legacy firmware** (flag bit clear) | the existing single-song UI, unchanged. A note: "Update the SP-1 firmware to st78 for multiple songs." |
| **st78, v1.3 storage** (`mode 1`) | the existing single-song UI still works. Above it, a card: **"Upgrade this SP-1 to a song library"** — explain it keeps the current song, is instant, and is one-way (older companion builds and older firmware will no longer manage the device). Button → `INIT` with `ADOPT_LEGACY`. If the reply is `LEGACY_UNSAFE`, offer "Upgrade without keeping the current song" (`INIT` flags `0`) or cancel. |
| **st78, library** (`mode 2`) | the full device view (§1.2). |
| **st78, corrupt** (`mode 3`) | "The song library on this SP-1 cannot be read." One action: **Erase and start a new library** → confirm → `INIT` with `FORCE` (flags `0x02`). |

### 1.4 Firmware page

Update `src/guide/lessons.hardware.ts` (section `songs`, "Song management"),
`HW_FIRMWARE_BUILD` → `"st78"`, and the control tables. §8 has the exact
gestures, rules and LED frames.

---

## 2. Capability discovery

Send `Q` and parse the `STCP` reply exactly as today. Two things are new.

**(a) Flag bit 12.** `flags` is the `u32` at offset 12 of the 96-byte
capability structure. Add to `CAP_FLAG`:

```ts
MULTI_SONG: 1 << 12   // 0x1000 — this firmware answers the 'L' verb
```

**(b) `formatMinor`** (`u16` at offset 10): `3` = v1.3 single-song storage,
`4` = song library.

```
no STCP reply / wrong firmwareId         -> not Stem Tape: read-only (as today)
(flags & 0x1000) == 0                    -> LEGACY FIRMWARE: existing workflow only.
                                            NEVER send 'L' — old firmware ignores the
                                            byte and would misread what follows.
(flags & 0x1000) != 0                    -> send L INFO, then by INFO.mode:
      1  v1.3 storage    2  library    3  corrupt    0  unavailable (read-only)
```

The existing `evaluate()` in `compatibility.ts` requires `formatMinor === 3`.
**Leave it as it is** — it is what correctly keeps the single-song writer away
from a library device. Add a separate `evaluateLibrary()` for the new path.

---

## 3. The `L` verb — framing

Used only inside transfer mode (after `SP1XFER!`), like every other verb.
One request, one reply; the device never sends anything unsolicited.

**Request**

| Offset | Size | |
|---|---|---|
| 0 | 1 | `0x4C` (`'L'`) |
| 1 | 1 | `op` |
| 2 | 2 | `len` — payload length, u16, 0…336 |
| 4 | `len` | payload |
| 4+len | 4 | CRC-32 of bytes 1…3+len (`op`, `len`, payload — not the `'L'`) |

**Reply**

| Offset | Size | |
|---|---|---|
| 0 | 1 | `0x6C` (`'l'`) |
| 1 | 1 | `op` (echo) |
| 2 | 1 | `status` (§4) |
| 3 | 2 | `len` — u16, 0…336 |
| 5 | `len` | payload |
| 5+len | 4 | CRC-32 of bytes 1…4+len (`op`, `status`, `len`, payload) |

CRC-32 is the one in `crc32.ts` (IEEE, reflected `0xEDB88320`, init and final
XOR `0xFFFFFFFF`).

Write the whole request in one `write()`. Read 1 byte:

- `0x6C` → read 4 more, then `len + 4`. Verify the CRC. Check `op` echoes.
- `0x45` (`'E'`) → the device lost framing. Wait 50 ms, `drain()`, resend once.
- anything else / timeout → `drain()`, treat as a transport error.

**Timeouts (host side)**

| Command | Timeout |
|---|---|
| INFO, LIST, GET, SELECT, ABORT, UPLOAD_STATUS, STATS | 2 000 ms |
| BEGIN, COMMIT, DELETE, REORDER, INIT | 15 000 ms |
| VERIFY | 10 000 ms |

The device leaves transfer mode by itself after **15 s** without a command,
which **discards an open upload**. The session's existing keep-alive
(`startKeepalive`, a ping every 7 s) covers idle UI time; keep it running
whenever a device view is open, and pause it only while a command is in
flight (use the existing `CommandLock`).

**Never send `SP1XFER!` while already in transfer mode** — its `X` byte is
the exit command.

---

## 4. Status codes

| # | Name | Meaning | UI / action |
|---|---|---|---|
| 0 | OK | | |
| 1 | BAD_CRC | request CRC, or the song descriptor's CRC, is wrong | resend once; then a bug |
| 2 | BAD_LENGTH | wrong payload length | bug |
| 3 | UNKNOWN_OP | not in this firmware | hide the feature |
| 4 | NOT_LIBRARY | v1.3 storage; needs a library | offer Upgrade |
| 5 | ALREADY_INIT | INIT without FORCE on a library | refresh |
| 6 | CORRUPT | library unreadable | offer Erase |
| 7 | NOT_FOUND | no song with that ID | resync |
| 8 | FULL | 64 songs already | "Delete a song first" |
| 9 | NO_SPACE | no free extent that large. **Payload: `free_blocks:u32`, `largest_free_blocks:u32`** | §7.3 |
| 10 | BUSY | that song is being replaced by the open upload | abort or finish the upload |
| 11 | NO_UPLOAD | COMMIT with no upload open | restart that song from BEGIN |
| 12 | INCOMPLETE | fewer sectors accepted than described | UPLOAD_STATUS, send the rest, COMMIT again |
| 13 | VERIFY_FAILED | audio on flash does not match the checksums | ABORT; upload that song again |
| 14 | BAD_SONG | descriptor invalid | bug |
| 15 | STALE | `expect_generation` is out of date | resync, let the user retry |
| 16 | IO | eMMC error | retry once; then "device storage fault" |
| 17 | BAD_ORDER | REORDER list is not a permutation | resync |
| 18 | UNAVAILABLE | no usable storage | read-only |
| 19 | LEGACY_UNSAFE | the existing song cannot be kept | offer upgrade without it |
| 20 | BAD_ARG | argument out of range | bug |

**Every changing command is all-or-nothing**, including across a power cut.
After any failure or lost reply the library is exactly as it was, or the
change is complete. If a reply is lost: `INFO` — a different `generation`
means it was applied.

---

## 5. Commands

### 5.1 `0x01` INFO

Request: empty. Reply: 64 bytes.

| Off | Type | Field |
|---|---|---|
| 0 | u16 | `libProtoVersion` (1) |
| 2 | u8 | `mode`: 0 unavailable, 1 v1.3 storage, 2 library, 3 corrupt |
| 3 | u8 | `maxSongs` (64) |
| 4 | u16 | `songCount` |
| 6 | u16 | `selectedPosition` (0xFFFF = none) |
| 8 | u32 | `selectedSongId` (0 = none) |
| 12 | u32 | `generation` |
| 16 | u32 | `poolStartBlock` (informational) |
| 20 | u32 | `totalBlocks` |
| 24 | u32 | `usedBlocks` |
| 28 | u32 | `freeBlocks` |
| 32 | u32 | `largestFreeBlocks` |
| 36 | u32 | `deviceBlocks` |
| 40 | u16 | `blockBytes` (512) |
| 42 | u16 | `blocksPerSector` (16) |
| 44 | u8 | `uploadOpen` |
| 45 | u8 | `legacyBlank` |
| 46 | u16 | `maxPayload` (336) |
| 48 | 8 bytes | `buildTag`, ASCII, NUL-padded (`"st78"`) |
| 56 | u32 | `nextSongId` (informational) |
| 60 | u32 | reserved |

Bytes = blocks × 512.

### 5.2 `0x02` LIST

Request: empty. Reply: `generation:u32`, `count:u16`, `reserved:u16`, then
`count` × `songId:u32` **in playlist order**.

### 5.3 `0x03` GET

Request: `songId:u32`. Reply: `position:u16`, `reserved:u16`, 320-byte song
descriptor (§6). **Verify the descriptor's own CRC.**

### 5.4 `0x04` INIT

Request: `flags:u32` — `0x01` ADOPT_LEGACY (keep the v1.3 song as song 1),
`0x02` FORCE (permit erasing an existing or corrupt library).
Reply: `generation:u32`, `firstSongId:u32` (1 if adopted, else 0).

One-way. After it, drop every cached song ID for that device.

### 5.5 `0x05` BEGIN

Request: `expectGeneration:u32` (0 = don't check), `blockCount:u32`,
`replaceSongId:u32` (0 = new song).
Reply: `startBlock:u32`, `blockCount:u32`, `sectorCount:u32`.

`blockCount = 16 × ceil(frames / 510)`.

Then send the song image with the **existing `U` writer**, sectors in order:
`seq = 0…sectorCount−1`, **`destBlock = startBlock + 16 × seq`**, 8192 bytes
each, same CRC and retry handling as today.

Only one upload is open at a time; a new BEGIN replaces it. A replacement's
old audio stays playable until COMMIT, so the new copy needs its own space.
On `NO_SPACE` the reply payload is `freeBlocks:u32`, `largestFreeBlocks:u32`.

### 5.6 `0x06` COMMIT

Request: `position:u16`, `reserved:u16` (0), 320-byte descriptor.
`position` = where a **new** song goes: 0 = first, `0xFFFF` = append. Ignored
for a replacement (it keeps its place).
Reply: `songId:u32`, `generation:u32`, `position:u16`, `reserved:u16`.

`OK` means the device re-read every sector from flash, the four stem hashes
match your descriptor, and the catalog is flushed. **Do not send `F`** — it is
not needed (harmless if sent).

### 5.7 `0x07` ABORT

Request: empty. Reply: empty. Always OK.

### 5.8 `0x08` DELETE

Request: `expectGeneration:u32`, `songId:u32`. Reply: `generation:u32`.

### 5.9 `0x09` REORDER

Request: `expectGeneration:u32`, `count:u16`, `reserved:u16`, then every song
ID once, in the new order. `count` must equal the device's song count.
Reply: `generation:u32`. No audio moves.

### 5.10 `0x0A` SELECT

Request: `songId:u32`. Reply: `position:u16`, `reserved:u16`. Persistent.
The SP-1 loads the song (stopped, at its start) when transfer mode ends.

### 5.11 `0x0B` UPLOAD_STATUS

Request: empty. Reply (20 bytes): `open:u8`, `hashValid:u8`, `reserved:u16`,
`startBlock:u32`, `blockCount:u32`, `nextSeq:u32`, `replaceSongId:u32`.
`hashValid == 0` → ABORT and restart that song.

### 5.12 `0x0C` VERIFY

Request (8 bytes): `songId:u32`, `maxSectors:u16` (1…64), `restart:u8`,
`reserved:u8`.
Reply (12 bytes): `state:u8` (0 running, 1 passed, 2 failed), 3 reserved,
`sectorsDone:u32`, `sectorsTotal:u32`.

First call `restart = 1`, then `restart = 0` until `state ≠ 0`. Use
`maxSectors = 64`. Show `sectorsDone / sectorsTotal`.

### 5.13 `0x0D` STATS

Request: empty. Reply: ten u32 — `sectorsOk`, `retries`, `errors`,
`elapsedMs`, `rxMs`, `writeMs`, `verifyMs`, `maxSectorMs`, `sectorBytes`
(8192), `bytesPerSecond`. The device's own measurement of the current or last
upload. Reset by BEGIN.

---

## 6. Song descriptor (320 bytes)

| Off | Type | Field | When sending (COMMIT) |
|---|---|---|---|
| 0 | u32 | `songId` | 0 |
| 4 | u32 | `startBlock` | 0 |
| 8 | u32 | `blockCount` | = BEGIN's |
| 12 | u32 | `frames` | frames per stem |
| 16 | u32 | `sectorCount` | `ceil(frames / 510)` |
| 20 | u32 | `sampleRate` | 48000 |
| 24 | u16 | `channels` | 2 |
| 26 | u16 | `bitDepth` | 16 |
| 28 | u32 | `bpmQ8` | `round(bpm × 256)`; 0 = unknown |
| 32 | u32 | `downbeatFrame` | must be < frames |
| 36 | u32×4 | `originalFrames` | per stem |
| 52 | u32×4 | `stemChecksums` | FNV-1a 32 per stem, order vocal, drums, bass, instrument — as for STIX |
| 68 | u32 | `songChecksum` | FNV-1a 32 of the 16 bytes at offset 52 — as for STIX |
| 72 | u16 | `formatMajor` | 1 |
| 74 | u16 | `formatMinor` | 3 |
| 76 | u32 | `addedGeneration` | 0 |
| 80 | 16 bytes | `contentId` | first 16 bytes of SHA-256(song image) |
| 96 | 96 bytes | `title` | UTF-8, NUL-padded |
| 192 | 96 bytes | `artist` | UTF-8, NUL-padded |
| 288 | 28 bytes | reserved | zero |
| 316 | u32 | `crc32` | CRC-32 of bytes 0…315 |

These are the STIX record's values with 96-byte text fields and a
`contentId`. Reuse the existing STIX builder's numbers; do not recompute them
a second way.

`duration = frames / 48000` seconds. `bpm = bpmQ8 / 256`.

---

## 7. Flows

### 7.1 Connect and sync

```
handshake (existing) → Q → flag bit 12?  → L INFO
mode 2:
  if INFO.generation === cached.generation for this device → reuse cached list
  else LIST, then GET every id (or just the ids not cached)
  cache { generation, order, descriptors } keyed by device
  always take selectedSongId from INFO (it changes without the generation)
match device songs ↔ local songs by contentId
  (a song adopted from v1.3 storage has an all-zero contentId:
   match it by songChecksum + frames instead)
```

Never upload a song whose `contentId` is already on the device; offer
"already on device" instead.

Device identity for the cache: use what the app already uses to tell devices
apart (USB serial / port info); if none, key the cache on
`deviceBlocks + ":" + first songId's addedGeneration` and treat any mismatch
as "resync".

### 7.2 Upload one song

```
BEGIN(expectGeneration = G, blockCount, replaceSongId = 0)  → startBlock, sectorCount
for seq in 0…sectorCount−1:  U(seq, startBlock + 16·seq, image.subarray(seq·8192, …))
COMMIT(position, descriptor)                                → songId, generation G′
store songId against the local song for this device; G = G′
```

Progress = `seq / sectorCount`. After COMMIT, call STATS once and keep the
figures for the diagnostics drawer.

### 7.3 Not enough space (`NO_SPACE`, payload `freeBlocks`, `largestFreeBlocks`)

- `blockCount > freeBlocks` → "Not enough space. Free
  `(blockCount − freeBlocks) × 512` bytes."
- `blockCount ≤ freeBlocks` but `> largestFreeBlocks` → "There is enough free
  space in total, but it is split into pieces smaller than this song. Delete a
  song next to free space, or delete and re-add songs." (The firmware does not
  move audio.)
- When **replacing**: also offer "Delete the current version first" → DELETE,
  then BEGIN with `replaceSongId = 0`, COMMIT at the old position. Warn: the
  song gets a new ID; update the local record.

Check before starting where you can: disable "Add" for a song larger than
`largestFreeBlocks × 512`, with the reason.

### 7.4 Batch upload

A queue of §7.2. Each song commits independently, so an interrupted batch
keeps every finished song. Order by size, largest first, when the queue's
total is more than half the free space. Stop the queue on `FULL`; on
`NO_SPACE` skip that song with the §7.3 message and continue. Overall
progress = bytes committed + bytes of the current song sent, over total bytes.

### 7.5 Replace

BEGIN with `replaceSongId = id`; same upload; COMMIT (position ignored). ID
and playlist position are kept.

### 7.6 Delete, reorder, select

One command each (§5.8–5.10), each with `expectGeneration` where it has one.
Update the UI optimistically; on `STALE` roll back, resync, and tell the user
the device changed.

### 7.7 Interruption and reconnection

| What happened | Device state | Do |
|---|---|---|
| a `U` failed | upload open | existing `U` retry rules |
| serial hiccup, device still powered, < 15 s | still in transfer mode | send `P`. Reply → alive: `UPLOAD_STATUS`, continue from `nextSeq`. No reply → it has left transfer mode. |
| left transfer mode (15 s idle, `X`, unplug, power loss) mid-upload | upload gone, **library unchanged** | re-enter (`SP1XFER!` → Q → INFO), resync, restart **that song** from BEGIN. Finished songs are safe. |
| reply to COMMIT / DELETE / REORDER / INIT lost | applied, or not | INFO: generation changed → applied; LIST to confirm |

Persist the upload queue (which local songs were going to which device, at
which positions) so that after a reconnect the UI offers **"Resume: 3 songs
left"** and resumes after a resync, skipping any whose `contentId` is now on
the device.

### 7.8 Leaving

Send `X` when the device view closes or the user disconnects.

---

## 8. Firmware page — song navigation

Add to the `songs` section of `src/guide/lessons.hardware.ts`. Status:
`"implemented"` (st78 is not hardware-validated yet). Set
`HW_FIRMWARE_BUILD = "st78"`.

### 8.1 The gestures (exact rules)

| Gesture | Result |
|---|---|
| Hold **FUNCTION**, press **VOL+** | **Next song.** From the last song, wraps to the first. |
| Hold **FUNCTION**, press **VOL−** | **Restart** the current song. |
| …press **VOL−** again **within 2 s** | **Previous song.** From the first, wraps to the last. Each further VOL− inside 2 s goes back one more; the 2 s restarts each time. |

- One press = one action. A quick tap acts when released; a held press acts
  after 120 ms; holding longer does nothing more.
- Works while playing (the new song starts playing from its beginning, on the
  normal tape spin-up) and while stopped (the new song is selected and stays
  stopped).
- FUNCTION can stay held between presses, or be released and pressed again
  within the 2 s.
- After a **next**, VOL− restarts the new song (it does not go back past it).
- **Release FUNCTION last.**
- Not available while a loop is active (there FUNCTION + VOL± resizes the
  loop) or while FX mode is open (there it steps the FX target). A latched
  effect with FX mode closed does **not** block it.
- At the end of a song playback stops; it does not advance by itself.
- The selected song is remembered when the SP-1 is switched off.
- Does not affect the 5 s FUNCTION power-off: pressing Volume pauses that
  countdown; FUNCTION held alone still powers off.

**Kept across a song change**: play/stop state, master and stem volumes,
latched effects and their settings, FX target, brightness.
**Reset**: loop, reverse, any scratch, the *sound* inside the effects (echo
tail, stutter). **Pitch and half speed reset on next/previous, and are kept on
restart.**

### 8.2 LED confirmations

Track LEDs only (T1–T4). The four side LEDs keep doing what they were doing
(beat while playing, battery gauge while stopped). Levels are 0…255; in
`hardwareTimeline.ts` divide by 255. Each pattern ends by returning the Track
row to what it showed before.

| Event | T1 T2 T3 T4 over time | Total |
|---|---|---|
| **Next** | one light, T1→T2→T3→T4, **45 ms** each | 180 ms |
| **Previous** | one light, T4→T3→T2→T1, **45 ms** each | 180 ms |
| **Restart** | `████` → `███·` → `██··` → `█···`, **50 ms** each | 200 ms |
| **Empty playlist** | T1+T4 on 80 ms, off 80 ms, on 80 ms | 240 ms |
| **Failed to load** | all four on/off/on/off/on, **50 ms** each | 250 ms |
| **Loading** | T2+T3 at 110/255, steady, only if a load outlasts the confirmation | — |

Exact frames (ms from the press being accepted):

```
NEXT       0–44   255   0   0   0      PREVIOUS   0–44     0   0   0 255
          45–89     0 255   0   0                45–89     0   0 255   0
         90–134     0   0 255   0               90–134     0 255   0   0
        135–179     0   0   0 255              135–179   255   0   0   0

RESTART    0–49   255 255 255 255      EMPTY      0–79   255   0   0 255
          50–99   255 255 255   0               80–159     0   0   0   0
        100–149   255 255   0   0              160–239   255   0   0 255
        150–199   255   0   0   0

FAILED     0–49   255 255 255 255
          50–99     0   0   0   0
        100–149   255 255 255 255
        150–199     0   0   0   0
        200–249   255 255 255 255
```

These are steps, not fades. With the existing `{ k: "seq", pts }` (piecewise
linear) express a step as two adjacent points, e.g. T1 in NEXT:
`[[0,1],[44,1],[45,0]]`; T2: `[[0,0],[44,0],[45,1],[89,1],[90,0]]`. If that is
awkward, add a `{ k: "steps"; pts: [number, number][] }` LedSpec that holds
each level until the next point — and note it in `hardwareTimeline.ts`.

Because 180 ms is too fast to study, play the lesson animation at reduced
speed and set `timingNote` ("LED confirmation slowed 4× — on the SP-1 it takes
0.18 s").

### 8.3 Lessons to add (section `songs`)

1. **Next song** — hold FUNCTION, tap VOL+; NEXT lights; caption "Next song.
   From the last song it wraps to the first."
2. **Restart the song** — hold FUNCTION, tap VOL−; RESTART lights.
3. **Previous song** — hold FUNCTION, tap VOL−, tap VOL− again inside 2 s;
   RESTART lights then PREVIOUS lights; show the 2 s window as a shrinking
   bar. Then a third VOL−: PREVIOUS again.
4. **What a song change keeps** — the keep / reset list of §8.1 as a table.
5. Replace the existing "no on-device song selection" text wherever it
   appears.

Also update the control summary table and the "FUNCTION + Volume" row of the
gesture-priority content: **loop active → resize · FX mode open → FX target ·
otherwise → song navigation**.

---

## 9. Test fixtures

Real bytes from the firmware's protocol code. Use them for the frame
builder/parser tests and the mock device. Test device: pool of 1 280 blocks
at block 4112, one v1.3 song of 96 blocks.

```
INFO request                     4C 01 00 00 25 B3 83 FE
INFO reply (v1.3 storage)        6C 01 00 40 00
                                 01 00 01 40 01 00 00 00 01 00 00 00 00 00 00 00
                                 10 10 00 00 00 05 00 00 60 00 00 00 A0 04 00 00
                                 A0 04 00 00 10 15 00 00 00 02 10 00 00 00 50 01
                                 73 74 37 38 00 00 00 00 02 00 00 00 00 00 00 00
                                 62 59 60 CF
  → version 1, mode 1, max 64, count 1, selPos 0, selId 1, generation 0,
    poolStart 4112, total 1280, used 96, free 1184, largest 1184,
    deviceBlocks 5392, 512, 16, uploadOpen 0, legacyBlank 0, maxPayload 336,
    "st78", nextSongId 2

INIT (ADOPT) request             4C 04 04 00 01 00 00 00 1E DE 0E 4A
INIT reply                       6C 04 00 08 00 02 00 00 00 01 00 00 00 FC DD 9D 91
  → generation 2, firstSongId 1

BEGIN request (gen 2, 80 blocks, new)
                                 4C 05 0C 00 02 00 00 00 50 00 00 00 00 00 00 00 18 41 BC 77
BEGIN reply                      6C 05 00 0C 00 70 10 00 00 50 00 00 00 05 00 00 00 A5 41 53 54
  → startBlock 4208, blockCount 80, sectorCount 5
  → U frames: seq 0→4208, 1→4224, 2→4240, 3→4256, 4→4272

UPLOAD_STATUS request            4C 0B 00 00 F3 36 14 F3
UPLOAD_STATUS reply              6C 0B 00 14 00 01 01 00 00 70 10 00 00 50 00 00 00
                                 05 00 00 00 00 00 00 00 D7 45 9E 81
  → open 1, hashValid 1, start 4208, blocks 80, nextSeq 5, replace 0

COMMIT request (append)          4C 06 44 01 FF FF 00 00 <320-byte descriptor> <crc32>
COMMIT reply                     6C 06 00 0C 00 02 00 00 00 04 00 00 00 01 00 00 00 9C 44 12 45
  → songId 2, generation 4, position 1

LIST request                     4C 02 00 00 7C 0D C5 FC
LIST reply                       6C 02 00 10 00 04 00 00 00 02 00 00 00 01 00 00 00
                                 02 00 00 00 14 AB 11 B5
  → generation 4, count 2, ids [1, 2]

GET request (song 2)             4C 03 04 00 02 00 00 00 7E 4F 1C 9D
GET reply                        6C 03 00 44 01 01 00 00 00 <320-byte descriptor> <crc32>
  → position 1; descriptor starts 02 00 00 00 (id 2) 70 10 00 00 (start 4208) 50 00 00 00 (80 blocks)

REORDER request (gen 4, [2, 1])  4C 09 10 00 04 00 00 00 02 00 00 00 02 00 00 00 01 00 00 00 AA BA 7B E8
REORDER reply                    6C 09 00 04 00 06 00 00 00 88 D9 97 C4        → generation 6

SELECT request (song 2)          4C 0A 04 00 02 00 00 00 AD 0A 84 08
SELECT reply                     6C 0A 00 04 00 00 00 00 00 B7 81 73 6F        → position 0

VERIFY request (song 2, 64, restart)
                                 4C 0C 08 00 02 00 00 00 40 00 01 00 DE 0D 60 B2
VERIFY reply                     6C 0C 00 0C 00 01 00 00 00 05 00 00 00 05 00 00 00 89 BB F7 85
  → state 1 (passed), 5 of 5

DELETE request (stale gen 1, song 1)
                                 4C 08 08 00 01 00 00 00 01 00 00 00 A6 77 85 B6
DELETE reply                     6C 08 0F 00 00 CE B0 AC EF                    → status 15 STALE

DELETE request (gen 6, song 1)   4C 08 08 00 06 00 00 00 01 00 00 00 BF 7E 40 BC
DELETE reply                     6C 08 00 04 00 08 00 00 00 25 AE E2 E8        → generation 8

BEGIN request (too large)        4C 05 0C 00 00 00 00 00 00 6A 18 00 00 00 00 00 1C BF E2 0E
BEGIN reply                      6C 05 09 08 00 B0 04 00 00 50 04 00 00 C4 9A 51 65
  → status 9 NO_SPACE, freeBlocks 1200, largestFreeBlocks 1104
```

The generation moved 2 → 4 → 6 → 8: it increases by more than one per
command. **Compare generations for equality only.**

### Mock device (for tests)

Implement in the test harness, to match the firmware:

- statuses and payloads exactly as §4–§5;
- IDs start at 1, increase, are never reused; a replacement keeps its ID;
- allocation is **best fit** (smallest free extent that holds the song;
  lowest address on a tie), extents aligned to 16 blocks from `poolStart`;
- `expectGeneration` → STALE; generation increases on every change;
- COMMIT validation order: descriptor CRC → BAD_CRC; descriptor fields →
  BAD_SONG; sector count → INCOMPLETE; stem hashes → VERIFY_FAILED;
- deleting the selected song selects the song now at that position (the last
  one if it was last); otherwise the selection follows its song;
- an upload is discarded by `X`, by a new BEGIN, and by 15 s of silence.

### Tests to write

- frame build/parse against every fixture above, including CRCs;
- the `'E'` path and the lost-reply path;
- capability branching: flag clear → no `L` byte is ever written;
- sync: generation cache hit skips LIST/GET; `contentId` matching; the
  zero-`contentId` fallback;
- upload, replace, delete, reorder, select against the mock, including STALE,
  NO_SPACE (both sub-cases), FULL, VERIFY_FAILED, INCOMPLETE → resume;
- batch: interruption after song 2 of 5 keeps songs 1–2 and resumes with 3;
- **the existing single-song test suite still passes unchanged.**

---

## 10. Do not

- Do not send `L` to firmware without flag bit 12.
- Do not modify the v1.3 A/B upload path or relax `evaluate()`.
- Do not compute block addresses or song IDs in the companion.
- Do not re-send audio to reorder.
- Do not treat `generation` as a counter.
- Do not offer: downloading a song as audio, editing a title without
  re-uploading, defragmenting, resuming an upload after transfer mode ended,
  or auto-advance — the firmware does none of these.
- Do not send `SP1XFER!` while already in transfer mode.
