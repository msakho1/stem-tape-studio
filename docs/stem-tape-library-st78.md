# STEM TAPE st78 — Multi-Song Library & Playlist

How more than one song is stored, selected and changed on the SP-1, what was
verified and how, and what has not been.

| | |
|---|---|
| Firmware | `st78` (`firmware/stemtape_player`) |
| Predecessor | `st77` (`1e5e600`), awaiting hardware test |
| Companion protocol | [`stem-tape-library-protocol.md`](stem-tape-library-protocol.md) |
| Controls | [`stem-tape-hardware-control-reference.md`](stem-tape-hardware-control-reference.md) §3.2, §12A |
| Build identity, RAM, CI | §12 |

**Status of every claim in this document** is one of:

- **AUTOMATED** — a host test that links the production source proves it.
- **MODELLED** — derived by arithmetic from the format or the source; not run.
- **HARDWARE** — measured on the device.

Nothing in st78 is HARDWARE yet. The firmware has been compiled and its gates
are green; it has not been flashed.

---

## 1. Summary

- Up to **64 songs**, each a contiguous extent of the unchanged planar v1.3
  PCM format, plus an ordered **playlist** and a persistent **selection**.
- **FUNCTION + VOL+** next song · **FUNCTION + VOL−** restart · again within
  2 s, previous (and each further press inside the window goes back one more).
- A companion drives the library with one new USB verb, `L`.
- The existing single-song companion workflow keeps working, byte for byte,
  until a companion asks for a library. Installing st78 writes nothing to
  storage.
- Reordering rewrites two 512-byte blocks. No audio moves.
- Every change to the library is atomic under power loss; unverified audio
  is never reachable.

---

## 2. Storage architecture

### 2.1 Map of the eMMC (512-byte blocks)

```
block      0 ..    4    inherited Looper metadata (read only, never written)
           5 .. 2047    spare
        2048 .. 2112    CATALOG COPY A   1 header + 64 record blocks
        2113 .. 2177    CATALOG COPY B   1 header + 64 record blocks
        2178, 2179      SELECTION STATE  A, B
        2180 .. 4095    spare
        4096, 4097      v1.3 index A, B  (legacy; zeroed by migration)
        4098 .. 4111    spare
        4112 .. end     SONG POOL        audio, 16-block sectors
```

Blocks 1–4095 have been spare in every layout this device has had; a v1.3
song never starts below 4112. That is why the catalog can be added without
moving anything that is already there.

The **song pool** is the two v1.3 "song regions" taken as one. Its size is
computed at boot from the card's own `SEC_COUNT`
(`st11_storage_layout_compute()`, unchanged).

### 2.2 A song

One contiguous extent of `16 × ceil(frames / 510)` blocks, aligned to a
16-block sector from the pool start, in the planar v1.3 format exactly as
st77 plays it. The streamer reads it through the same `st_pl_group_block()`
arithmetic; nothing in the read path changed.

Each song has a 512-byte **record** in a numbered **slot** (0–63):

| Field | |
|---|---|
| stable **song ID** | `u32`, assigned once, never reused |
| storage location | `start_block`, `block_count` |
| `frames`, `sector_count`, `sample_rate`, `channels`, `bit_depth` | format |
| `bpm_q8`, `downbeat_frame` | timing |
| `stem_checksums[4]`, `song_checksum` | FNV-1a, as in v1.3 |
| `content_id[16]` | the companion's own identity for the content |
| `title[96]`, `artist[96]` | UTF-8 |
| `added_generation` | when it was committed |

Duration is `frames / sample_rate`. The wire layout is
[`stem-tape-library-protocol.md`](stem-tape-library-protocol.md) §7.

### 2.3 The catalog

A header block and the record blocks. The header holds:

- `generation` — increases with every change
- `next_song_id`
- `song_count` and the **playlist**: an array of slot numbers, in play order
- for each used slot, the **CRC of that record's descriptor**
- the pool geometry it was written for
- its own CRC

The playlist is the only place order lives. It says nothing about where audio
is, so reordering it moves no audio.

**Free space is computed, never stored**: it is whatever no committed record
claims. There is no free list to corrupt, and an upload that never committed
leaves nothing behind to clean up.

### 2.4 Why a change cannot be torn

The catalog exists twice.

1. The new catalog is written into the copy that is **not** current: every
   record first, each read back and compared; then a cache flush; then the
   header — one block.
2. **That header write is the commit.** Before it lands, the other copy is
   still the library. After it lands, the new one is, because its generation
   is higher. A torn header fails its own CRC; a torn record fails the CRC the
   header holds for it. Either way that copy is not a candidate.
3. The change is then **mirrored** into the other copy, one generation on, so
   that at rest both describe the same library.

The mirror is what makes falling back safe. Without it, deleting a song and
then losing the newer catalog copy would resurrect a record pointing at an
extent that had since been given to another upload. So **an upload is not
given space until the mirror is complete** (`st_lib_upload_begin()` finishes
it first, or fails).

RAM is updated only after the commit has landed.

### 2.5 Allocation

Best fit: the smallest free extent that holds the song, lowest address on a
tie. No compaction. `INFO` reports total, used, free and the **largest free
extent**, which is the biggest song that can be uploaded right now.

### 2.6 Upload

`BEGIN` allocates an extent. Sectors arrive through the unchanged `U` verb —
received, CRC-checked, written, **read back**, CRC-checked again — and may only
land inside that extent. Each read-back sector is folded into four running
stem hashes (the same accumulation the v1.3 path uses,
`st_song_acc_*` in `st_ab_session.c`). `COMMIT` compares those hashes with the
descriptor's and only then writes the catalog.

A replacement is written **beside** the song it replaces, which stays
playable until the commit; then its space is freed. The song keeps its ID and
its playlist position.

### 2.7 Selection

A separate pair of blocks holds `(sequence, selected song ID)`; the newer
valid one wins. It is keyed by **song ID**, so it follows the song through
reorders and inserts. It is written at each song change and by `SELECT`. On
v1.3 storage nothing is written.

### 2.8 What reads and writes storage

| | Thread | Path |
|---|---|---|
| mount, record reads | streamer | `emmc_read_blocks()` |
| catalog, selection, migration writes | streamer | `lib_meta_write()` → `st_lib_meta_write_allowed()`: the catalog area, or zeros to the two v1.3 index blocks. Nothing else. |
| song audio | streamer | `xfer_bulk_write_sector()` → `st_lib_upload_allows()`: inside the open upload's extent |

`emmc_write_blocks()` has exactly three call sites in the image; the
persistence safety gate allows exactly those three functions.

---

## 3. Capacity

### 3.1 The arithmetic (MODELLED — exact, from the format)

Four stems × stereo × 16-bit × 48 kHz, in 2048-byte groups of 510 frames:

| | |
|---|---|
| per sector (8192 bytes) | 510 frames = 10.625 ms |
| per second | 771 012 bytes |
| per minute | 46.26 MB (44.12 MiB) |
| a 3:30 song | 161.9 MB (154.4 MiB) |

```
pool_blocks   = 2 × floor((device_blocks − 4112) / 32) × 16
usable bytes  = pool_blocks × 512            ≈ device − 2 MiB
minutes       = usable bytes / 46 260 706
max songs     = min(64, what fits)
```

### 3.2 The actual device (NOT YET MEASURED)

**The capacity of the eMMC in this SP-1 is not recorded anywhere in the
repository**, and this cycle had no hardware. The firmware reads it from the
card (`EXT_CSD SEC_COUNT`) at every boot and reports it three ways:

- `L` `INFO`: `device_blocks`, `total_blocks`, `free_blocks`
- the boot log: `LIB: mode=… pool=<start>+<blocks>`
- `Q`: `deviceBlocks` (unchanged — the companion's device screen already shows it)

What the repository does establish (HARDWARE, from earlier cycles): a real
248.5 MiB song was uploaded and played, so one v1.3 half-region is at least
that large and the pool at least ~497 MiB.

For orientation only — **MODELLED** for the common eMMC densities, using each
density's typical `SEC_COUNT`:

| Nominal eMMC | Typical usable | Four-stem audio | 3:30 songs | 2:30 songs |
|---|---|---|---|---|
| 4 GB | ~3.6 GiB | ~84 min | 24 | 33 |
| 8 GB | ~7.3 GiB | ~169 min | 48 | 64 (the cap) |
| 16 GB | ~14.6 GiB | ~338 min | 64 (the cap) | 64 (the cap) |

On 8 GB or more the 64-song cap can bind before the storage does. It is a
compile-time constant (`ST_LIB_MAX_SONGS`); each additional slot costs 13
bytes of RAM and two blocks of flash. Raising it to 128 would cost 832 bytes
of RAM — see §9.

**First thing to read off the hardware:** `total_blocks` from `INFO`.

---

## 4. Migration from single-song storage

**Installing st78 changes nothing on the eMMC.** With no catalog present the
device mounts whatever the v1.3 A/B index describes as a library of zero or
one song ("LEGACY mode"): it plays, it can be restarted from the front panel,
the existing companion uploads to it exactly as before, and st77 flashed back
finds its storage untouched.

Migration is one explicit companion command, `L` `INIT` with `ADOPT_LEGACY`:

1. both catalog headers are blanked (they are already blank on a device that
   never had a library);
2. a catalog of one song is written — a record **pointing at the existing
   extent**. No audio is read, moved or re-uploaded;
3. it is mirrored;
4. only then are the two v1.3 index blocks zeroed.

A power cut before step 2's header leaves v1.3 storage with its song. After
it, the library. Between 2 and 4 both exist and the catalog wins. The gate
cuts the power at every write of this sequence.

A v1.3 song the library's own rules would not accept (its checksum-of-checksums
does not add up) is refused with `LEGACY_UNSAFE` and nothing is written.

**It is one-way.** After migration `Q` reports format 1.4, a v1.3-only
companion goes read-only, and a pre-st78 firmware sees blank storage.

---

## 5. Song navigation

### 5.1 The gesture

Hold **FUNCTION**, press a **Volume** button. One press, one action — a tap
acts when it is released; a press held past 120 ms acts at 120 ms; holding
longer does nothing more.

| Press | Action |
|---|---|
| FUNCTION + VOL+ | **Next** song. From the last, wraps to the first. |
| FUNCTION + VOL− | **Restart** the current song. Opens a 2 s window. |
| FUNCTION + VOL− again inside the window | **Previous** song. From the first, wraps to the last. The window starts again. |
| …and again inside the window | previous again, as many times as wanted |
| FUNCTION + VOL− after the window has closed | restart (of whatever song is now selected) |

- The window is `ST_NAV_BACK_WINDOW_MS = 2000`, measured from the accepted
  press (`st_songnav.h`).
- FUNCTION may stay held between presses, or be released and pressed again
  inside the window.
- A **next** closes the window: restart → next → VOL− restarts the song just
  arrived at; it does not go back past it.
- Presses made while a song is still loading count from where the previous
  press was going, so five quick presses are five songs.
- **Empty playlist**: nothing changes; the "empty" lights show.
- **One song**: next, previous and restart all restart it.

### 5.2 Who owns FUNCTION + Volume

| Priority | Condition | FUNCTION + VOL± does |
|---|---|---|
| 1 | a loop is active | resizes the loop (unchanged) |
| 2 | the FX overlay is open, no loop | walks the FX target (unchanged) |
| 3 | neither | **song navigation** |

A **latched effect with the overlay closed does not take the gesture** — only
the overlay being open does.

Verified against the implementation, and enforced three ways: an active loop
consumes the FUNCTION press so the branch navigation lives in is never
entered; the open overlay spends the press on its target walk and clears the
edge; and navigation re-checks `st_fnvol_owner()` itself. A loop starting,
the overlay opening or a transfer beginning **cancels a pending "previous"**.

Unchanged: Volume without FUNCTION is master volume. FUNCTION + rocker is
master scratch/scrub. FUNCTION + a fader is stem scratch. FUNCTION + both
Volume buttons opens the FX overlay.

### 5.3 The power-off hold

Navigation cannot trigger or delay the FUNCTION power-off.
`power_hold_service()` runs first in every control pass, from the pins; a
Volume button down is another control down and stops the 5 s clock by itself,
exactly as it always has. Navigation is not consulted and the power service
names no navigation state (the wiring check holds both).

The gate proves it from every navigation state: with FUNCTION still held and
the Volume button released, the device powers off at the ordinary 5 s — **to
the millisecond it would with navigation removed** — and thirty seconds of
navigating with FUNCTION held never powers it off.

---

## 6. Song transitions

### 6.1 Sequence

```
control   accepts the press; moves its target; signals the streamer
streamer  raises the hold
audio     next block: renders normally, ramps the block linearly to zero   (anti-click)
audio     following blocks: silence; heads stopped, reel at rest; acknowledges
streamer  drops the loop pins
          reads and re-validates the song's record
          checks its geometry; reads and validates group 0 of all four stems
          publishes it through the reload fence
audio     rebuilds the four streams at frame 0; empties the FX rack; resets pitch (next/previous only)
streamer  primes the read-ahead ring
          records the selection
          lowers the hold
audio     next block: plays — if the transport was playing
```

- **Transport state is preserved.** Playing → the new song plays from its
  beginning. Stopped → the new song is selected and stays stopped. Restart
  while stopped returns to the beginning without starting.
- **The four stems start together**: one `stem_streams_init()` puts all four
  heads at frame 0 on the same block, with one shared transport, exactly as at
  boot.
- **A playing song starts as any PLAY does** — from rest, on the reel's own
  350 ms spin-up. That ramp is the fade-in.
- **Rapid presses** are folded in: the streamer takes the newest target each
  time round, so the song that ends up selected is the one the accepted
  presses add up to.
- **If the wanted song cannot be loaded** (record or audio header does not
  validate), the previous song is loaded again from its beginning and the
  "failed" lights show. If nothing can be loaded, nothing is selected and the
  transport stops.
- **End of song is unchanged**: the song stops. There is no automatic advance.

The gap between the fade and the new song is **not measured**. MODELLED: three
audio blocks (16 ms) plus the eMMC time for about one record read, the
read-ahead ring's worth of 2 KB group reads, and one block write.

**The device measures it.** The `STLIB` diagnostic line reports
`gap=<last>,<longest>` in milliseconds — from the moment the output was held
to the moment it was released — so the first hardware session turns this from
a model into a number (§11, C3).

**The lights do not blink "no song" during a change.** While a change is in
flight the frame underneath stays what it was (beat while playing, gauge
while stopped) and the confirmation is drawn over it.

### 6.2 What persists and what resets

| | Next / Previous | Restart | Why |
|---|---|---|---|
| Play / stop state | **kept** | **kept** | |
| Master volume | **kept** | **kept** | |
| Stem volumes (faders) | **kept** | **kept** | mixer |
| LED brightness, device prefs | **kept** | **kept** | |
| FX: which effects are latched | **kept** | **kept** | a performance setting, like the mixer |
| FX: each effect's parameter | **kept** | **kept** | |
| FX: target (master / which stem) | **kept** | **kept** | |
| FX: audio history — echo line, stutter fragment, filter state | **cleared** | **cleared** | no sound of the last song in the next |
| Pitch (semitone offset) | **reset to 0** | **kept** | a different song starts at its own pitch; the same song keeps the one you set |
| Half speed | **reset** | **kept** | as pitch |
| Loop | **cleared** | **cleared** | position-dependent — and navigation is only reachable with no loop active |
| Reverse (per stem) | **cleared** | **cleared** | position-dependent |
| Master scratch / scrub in progress | **ended** | **ended** | |
| Stem scratch in progress | **ended** | **ended** | |
| Playhead | **frame 0** | **frame 0** | |
| Tempo for beat lights and looping | the new song's BPM and downbeat | unchanged | |
| Solo (a Track button held) | follows the button | follows the button | it is a held gesture, not a state |

A song change made over USB (`SELECT`, or a transfer that changed the
library) is treated as next/previous: pitch resets.

---

## 7. LED feedback

Confirmations use the **four Track LEDs only** (T1–T4, left to right). The
four side LEDs are never touched — they keep the beat while playing and the
battery gauge while stopped. Each pattern replaces the Track row for its
duration and is then gone; whatever was underneath is back on the next frame.

| Event | Pattern | Timing | Total |
|---|---|---|---|
| **Next** | one light runs **T1 → T2 → T3 → T4** | 45 ms each | 180 ms |
| **Previous** | one light runs **T4 → T3 → T2 → T1** | 45 ms each | 180 ms |
| **Restart** | all four on, then the bar collapses toward T1: **T1234 → T123 → T12 → T1** | 50 ms each | 200 ms |
| **Empty playlist** | the two outer lights, **T1 + T4**, on – off – on | 80 ms each | 240 ms |
| **Failed** | **all four**, three flashes | 50 ms on / 50 ms off | 250 ms |
| **Loading** | **T2 + T3** steady at 43 % (level 110 / 255) | from the end of the confirmation until the song is in | usually not visible |

Full brightness is level 255. All lights not named are off for the duration.

Priority: power-on, power-off and transfer displays outrank these. Everything
else is drawn underneath. An FX acknowledgement cannot coincide with one —
that needs the overlay open, and with it open the gesture is the overlay's.

Source: `st_led_mvp.h` (`ST_LED_NAV_*`), `st_led_mvp.c` (`layer_nav()`).
**AUTOMATED**: `tests/test_st_led_mvp.c` checks every frame of every pattern
in three contexts and that the side row is untouched. How it looks is
hardware's (§11, D).

---

## 8. USB protocol

[`stem-tape-library-protocol.md`](stem-tape-library-protocol.md) is the whole
specification. In brief:

- **Discovery**: bit 12 of the `Q` reply's flags = "answers `L`".
  `formatMinor` 3 = v1.3 storage, 4 = library.
- **`L`** — `INFO`, `LIST`, `GET`, `INIT`, `BEGIN`, `COMMIT`, `ABORT`,
  `DELETE`, `REORDER`, `SELECT`, `UPLOAD_STATUS`, `VERIFY`, `STATS`. Framed and
  CRC'd both ways.
- Song audio travels in the unchanged `U` verified-sector verb.
- The device is authoritative: IDs, addresses, order, selection, generation.
- Mutating commands carry `expect_generation`; a stale host gets `STALE`.

### Transfer architecture

Not optimised in this cycle, and nothing in it stands in the way of
optimising later:

| Later work | What st78 leaves open |
|---|---|
| pipelined reception / credit-based flow control | the `U` verb is unchanged; a new verb or a windowed variant can be added beside it and announced in `STBC` |
| batched sequential writes | an upload owns one contiguous extent, written in order |
| shared upload / playback memory | the upload already reuses a loop-pin buffer as its sector scratch; `L` uses the same one |
| batch uploads | each song is an independent `BEGIN`…`COMMIT` |
| lossless compression | `format_minor`, 28 reserved descriptor bytes, and an unchanged framing |

Preserved: CRC-32 on every sector, read-back verification, the sequence and
retry rules, and recovery from an interrupted transfer (the library is
unchanged; that song is sent again).

**Throughput diagnostics** (new): per upload — sectors accepted, retried,
refused; elapsed time; time spent receiving, programming and verifying; the
slowest sector. `L` `STATS`, and the `STLIB` diagnostic line:

```
STLIB m=<mode> n=<songs> sel=<position> gen=<generation> mir=<0|1>
      nav=<asked>,<done>,<failed> gap=<last ms>,<longest ms>
      up=<sectors ok>,<retries>,<refused>
      ms=<elapsed>,<receiving>,<programming>,<verifying> mx=<slowest sector ms>
```

Sustained rate = `up[0] × 8192 × 1000 / ms[0]` bytes per second.

---

## 9. Resources

| | st77 | st78 | |
|---|---|---|---|
| Library RAM | — | **1 024 bytes** static | `st_lib_t` 868 + upload 52 + verify 72 + stats 32. Bounded by the 64-slot constant, not by songs stored. AUTOMATED: asserted ≤ 1 024. |
| Handoff flags | — | 32 bytes | eight atomics |
| Control-thread navigation state | — | ~24 bytes | |
| Audio held in RAM for the library | — | **0** | no song is ever loaded whole |
| ADC conversions per control pass | 3 | **3** | 10 `ladder_read()` sites, unchanged (wiring check) |
| `emmc_write_blocks()` call sites | 2 | 3 | the one metadata adapter |
| Streamer thread stack | 4 096 | 4 096 | the boot block's two 512-byte index buffers were removed from its frame; library work uses the transfer scratch, not the stack |

Image size, total RAM used/free against the 32 768-byte floor, and the
audio-path stack frames are the build's own figures: §12.

**Not measured:** the streamer thread's stack high-water mark with the new
paths (§11, F2).

---

## 10. Known limitations

1. **Not hardware-tested.** Everything here is AUTOMATED or MODELLED.
2. **The device's capacity is unmeasured** (§3.2).
3. **64 songs at most.**
4. **No defragmentation.** Free space can be split so that it adds up to more
   than a song yet no single extent holds it. `INFO` reports the largest free
   extent; the remedy is deleting and re-uploading.
5. **A replacement needs free space for the new copy** while the old one is
   still there. Otherwise: delete, then upload — which gives the song a new ID.
6. **An upload cannot be resumed** once transfer mode has ended (idle 15 s,
   `X`, unplug, power loss). That song is sent again; committed songs are safe.
7. **Song-change gap is unmeasured**, and a playing song starts on the 350 ms
   reel spin-up, like PLAY. There is no crossfade and no gapless change.
8. **No automatic advance** at the end of a song (as specified).
9. **The last selection can be lost on a hard power cut.** It is written at
   the change but sits in the eMMC's write cache until the ordinary power-off
   flush. The library itself is flushed at every commit and is not at risk.
10. **Release FUNCTION last.** If FUNCTION is lifted before a quick Volume tap
    is released, that tap is a master-volume step, not a navigation — the same
    rule the loop resize and FX target walk have always had.
11. **Rolling both Volume buttons under FUNCTION** inside 120 ms is the FX
    overlay's entry chord, not a next-then-previous.
12. **A torn first-ever catalog header** on never-initialised storage leaves
    the device reporting CORRUPT with no songs. Nothing is lost (there was
    nothing); `INIT` with FORCE clears it. Every later commit has an older
    copy to fall back to.
13. **Migration is one-way** (§4).
14. **Metadata cannot be edited in place**; a title change is a replacement
    upload.
15. **The inherited Looper "window shift"** that FUNCTION + VOL± used to reach
    is gone. It acted on a Looper recording this firmware never has.
16. **Media rot in a song's PCM** is not detected at play time (the format
    has no per-group CRC, as before). `VERIFY` detects it on demand.
17. **Streamer stack headroom** with the new paths is not measured (§9).

---

## 11. Hardware acceptance checklist

Targeted at what only hardware can say. Use the new companion where a step
needs `L`; steps marked **(old companion)** use the existing build.

### A. Nothing regressed (st78 on storage it has never written to)

| # | Do | Expect |
|---|---|---|
| A1 | Flash st78 over st77 with a song on the device. Power on. | The song plays as before. Boot log shows `LIB: mode=1 songs=1`. |
| A2 | **(old companion)** Connect; upload a different song. | Works exactly as on st77. |
| A3 | FUNCTION + VOL−. | Restart lights; the song restarts. |
| A4 | FUNCTION + VOL+. | Chase T1→T4; the same song restarts (one-song playlist). |
| A5 | Master scratch, scrub, stem scratch, loop + resize, FX overlay + target walk, pitch, half speed, reverse. | All exactly as st77 / st76. |
| A6 | Hold FUNCTION alone 5 s. | Powers off at 5 s. |

### B. Capacity and migration

| # | Do | Expect / record |
|---|---|---|
| B1 | New companion: connect, read storage. | **Record `total_blocks` and `device_blocks`.** This is the device's real capacity. |
| B2 | "Upgrade to song library" (INIT + ADOPT). | Succeeds in well under a second. The song is still there, same title, and plays. |
| B3 | Power-cycle. | `LIB: mode=2 songs=1`. Song plays. |
| B4 | **(old companion)** Connect. | Reports read-only / unsupported format. Makes no changes. |

### C. Playlist and navigation

| # | Do | Expect |
|---|---|---|
| C1 | Upload four more songs (batch). | Each commits. Storage figures add up. **Record `STATS` bytes/s and the rx / write / verify split.** |
| C2 | Stopped: FUNCTION + VOL+ ×4, then once more. | Steps through the playlist in order, wraps to the first. Stays stopped. |
| C3 | Playing: FUNCTION + VOL+. | Old song ends without a click; chase lights; new song starts from its beginning, all four stems together, on the reel spin-up. The side LEDs keep the beat (no flash of the battery gauge). **Record `STLIB gap=` (last and longest, ms), and judge the gap by ear.** |
| C4 | Playing: FUNCTION + VOL− once. | Restarts. |
| C5 | FUNCTION + VOL−, VOL− within 2 s. | Restart, then previous. |
| C6 | VOL− five times, each within 2 s of the last. | Five songs back, wrapping. |
| C7 | VOL−, wait 3 s, VOL−. | Restart, restart. |
| C8 | VOL−, release FUNCTION, press FUNCTION + VOL− within 2 s. | Previous. |
| C9 | FUNCTION + hold VOL+ for 5 s. | **One** song. |
| C10 | FUNCTION + five fast VOL+ taps. | Lands five songs on. |
| C11 | Power-cycle on song 3. | Comes back on song 3. |

### D. Lights

| # | Do | Expect |
|---|---|---|
| D1 | Next / previous while stopped and while playing. | A single light running the right way; side LEDs unaffected (gauge when stopped, beat when playing). |
| D2 | Restart. | All four, collapsing to T1 — clearly not the chase. |
| D3 | Delete every song; FUNCTION + VOL+. | T1 + T4 blink twice. Nothing else happens. |
| D4 | Are 180–250 ms long enough to read? Too long? | Note it. The four durations are constants. |

### E. Arbitration

| # | Do | Expect |
|---|---|---|
| E1 | Latch a loop; FUNCTION + VOL±. | Loop resizes. Song does not change. |
| E2 | Open FX overlay; FUNCTION + VOL±. | FX target walks. Song does not change. |
| E3 | Latch an effect, close the overlay; FUNCTION + VOL+. | **Next song.** The effect is still latched on the new song. |
| E4 | Latched echo, playing; next song. | No tail of the old song in the new one. |
| E5 | Pitch +2, next song. Pitch +2, restart. | Next: pitch back to 0. Restart: still +2. |
| E6 | FUNCTION + VOL−, then start a loop, drop it, FUNCTION + VOL− within 2 s. | Restart (not previous). |
| E7 | During master scratch / stem scratch, press a Volume button. | No song change. |
| E8 | FUNCTION + both Volume buttons. | FX overlay opens. No song change. |

### F. Robustness

| # | Do | Expect |
|---|---|---|
| F1 | Unplug USB mid-upload of song N. Reconnect. | Songs 1…N−1 present and playable; N absent; free space as before N began. |
| F2 | After a full upload session and twenty song changes, read the diagnostic stack line. | **Record the streamer thread's unused stack.** It must not be near zero. |
| F3 | Drag-reorder five songs in the companion. | Instant; no upload. Front-panel order matches. |
| F4 | Replace a song with a different mix. | Same position, same ID; the new audio plays. |
| F5 | Fill the device until an upload is refused. | Refused at BEGIN with the free figures, before any audio is sent. |
| F6 | Hold FUNCTION, navigate every 3 s for 30 s. Then hold FUNCTION alone. | Never powers off while navigating; powers off 5 s after the last press. |
| F7 | Battery power-off, power-on, mid-playlist. | Library intact. |

---

## 12. Build identity and verification

### 12.1 The binary

| | |
|---|---|
| Build tag | **`st78`** (boot banner `STEMTAPE BUILD st78`) |
| Built at commit | `be3390c3e7719675cecb88466dc26d18e51e4b8e` |
| CI run | [47703836398](https://github.com/msakho1/stem-tape-studio/actions/runs/47703836398) — four jobs green (`build` 19 steps, `stemtape-player` 89, `stemtape-m0` 24, `release-report` 4) |
| Binary | `stemtape_player.bin`, **153,364 bytes**, in the run's `stemtape-player-audit` artifact |
| SHA-256 | `2fb66920bd1e990ef9046c0c6e2dcc692816946d54c5a3cb2e162c1183ea82cc` |
| Branch | `claude/stemtape-m0-safety-audit-1vg9pq` |

The firmware source is `0bd34ee` (st78) plus `be3390c` (one fix to how an
open upload is closed on the quiesce-timeout exit; see 12.4). Commits after
`be3390c` on the branch are documentation only and build nothing.

### 12.2 Resources against st77 (from the linked image — AUTOMATED)

| | st77 (`1e5e600`) | st78 (`be3390c`) | Change |
|---|---:|---:|---:|
| Binary | 142,364 B | 153,364 B | +11,000 B |
| Flash used | — | 153,364 B of 892 KB (16.8 %) | |
| RAM used | 224,990 B | 226,014 B | **+1,024 B** |
| RAM free | 37,154 B | **36,130 B** | −1,024 B |
| RAM floor (gate) | 32,768 B | 32,768 B | unchanged; 3,362 B of headroom |
| "stemtape" RAM category | — | 2,449 B of a 4,096 B cap | `g_lib` is 868 B of it |
| `stem_audio_block` stack frame | 396 B | 396 B | 0 |
| `stem_render_run` stack frame | 252 B | 252 B | 0 |
| `st_fx_process_block` stack frame | 100 B | 100 B | 0 |
| `ladder_read()` call sites | 10 | 10 | 0 |
| `emmc_write_blocks()` call sites | 2 | 3 | +1 (`lib_meta_write()`) |

The RAM increase is exactly the library's static state (§9). No audio buffer
grew and none was added.

### 12.3 Automated verification (CI run 47703836398)

| Gate | Result |
|---|---|
| Song library, `tests/test_song_library.c` | 27 cases, 396 checks, 0 failures |
| Song navigation, `tests/test_song_nav.c` | 18 cases, 111 checks, 0 failures |
| LED acceptance matrix, `tests/test_st_led_mvp.c` | 16 cases, 566 checks, 0 failures |
| Song-library mutations | **31 of 31** turn the gate red |
| Song-navigation mutations | **28 of 28** turn a gate red |
| The 15 existing mutation suites | **300 of 300** still red (12 + 11 + 5 + 11 + 8 + 6 + 25 + 7 + 36 + 6 + 12 + 55 + 39 + 38 + 29) |
| Mutations in total | **359 across 17 suites** |
| Every existing host gate (scratch, scrub, stem scratch, loop, reverse, FX, transport, power, LED…) | green — 52 host test programs |
| Wiring check, including the new section N | GATE PASSED |
| Persistence safety gate | PASS — every `emmc_write_blocks` call site is inside one of the 3 allowed adapters |
| Symbol gate | `lib_meta_write`, `st_lib_mount`, `st_lib_get_song`, `st_lib_meta_write_allowed`, `st_lib_upload_allows`, `st_lib_proto_handle`, `st_fx_reset` present |
| RAM inventory | PASS — 36,130 B free, floor 32,768 B |
| Transfer-quiesce gate and its self-test | PASS — all 13 mutants caught |
| Power liveness, declared-before-use, link closure, classic-source absence | PASS |

What the power-cut sweep covers (cut points = writes × 3 failure modes):

| Transaction | Writes | Cut points | Neither-before-nor-after |
|---|---:|---:|---:|
| upload a song | 52 | 156 | 0 |
| replace a song | 52 | 156 | 0 |
| delete | 2 | 6 | 0 |
| reorder | 2 | 6 | 0 |
| delete / upload after many generations | 2 / 52 | 6 / 156 | 0 |
| migrate a v1.3 song | 8 | 24 | 0 |
| first init on blank storage | 6 | 18 | 0 (one torn-header point fails closed to CORRUPT — §10.12) |

### 12.4 What the gates found on the way

Recorded because a gate that never fails has not shown it can.

1. **The catalog header bound nothing.** It stored a CRC taken over each
   record block. A record embeds a descriptor that ends in its own CRC, and a
   CRC taken across data followed by that data's own CRC no longer depends on
   the data: it was the same value for every intact record in a slot. An
   older, well-formed record of a replaced song was accepted under a newer
   header. `test_a_stale_record_is_not_the_library` caught it; the header now
   holds each descriptor's own CRC. Mutation LB-2 re-introduces it.
2. **Falling back a generation could resurrect a deleted song's extent** after
   that extent had been reused. Review of the first sweep's design; fixed by
   mirroring every commit and refusing to allocate until the mirror is done
   (§2.4). `test_freed_space_is_not_reused_while_an_older_copy_claims_it`.
3. **A damaged copy was taken for a good mirror** when its header still read.
   Caught by the corruption test; mount now treats any copy it had to fall
   back from as bad.
4. **A quick tap could have been missed.** Navigation was first written on a
   raw three-pass debounce, which sat behind the FX chord detector's 120 ms
   hold-back. Found by reading the routing before it shipped; navigation now
   uses the same one-per-press edge as loop resize and the FX target walk.
5. **The side LEDs would have flashed the battery gauge mid-playback** at
   every song change. Found by review; fixed in `led_service()`.
6. **The first CI build failed one step**: the transfer-quiesce gate's
   self-test removes the escape's four lines by exact text, and a call had
   been inserted between them. The escape is back to exactly what it was.

### 12.5 What is not verified

- Anything on hardware: how a change sounds, the length of the gap, the look
  of the lights, the feel of the gesture, real eMMC timing and failure
  behaviour, upload throughput, the device's capacity, the streamer thread's
  stack high-water mark.
- `main.c` itself is not executed by any host test. Its half is held by the
  wiring check (text and order) and by the gates that link the code it calls.
- A real companion: no client for the `L` verb exists yet. The protocol was
  exercised by the host test's own client and by the example frames in the
  specification, which that same code generated.
