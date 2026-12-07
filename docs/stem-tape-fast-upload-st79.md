# STEM TAPE st79 — Fast Upload Stream and the Scrub Ceiling

The authoritative firmware document for st79. Two changes, both on top of
st78, which is otherwise untouched:

1. **A streamed upload path** (`L` `STREAM`) that replaces one-sector
   stop-and-wait with a six-sector receive window, multi-sector eMMC
   programs, and cumulative acknowledgements. The st78 `U` path is still
   there and unchanged.
2. **A learned ceiling on sustained fast-forward / rewind** so that a scrub
   storage cannot quite feed settles at a steady speed instead of being
   thrown between the limit and the governor's cap every refill.

Every statement below is labelled by where it comes from:

| Label | Meaning |
|---|---|
| **SOURCE** | read from the code that is in the build |
| **HOST** | proved by a host test that links the production source |
| **MODEL** | computed from the source, a disassembly or a simulation — *not* measured |
| **PUBLISHED** | measured by someone else, on other hardware, and cited |
| **HARDWARE** | measured on a physical SP-1 |

**Nothing in st79 has been run on a physical SP-1 yet.** Every throughput
figure for st79 in this document is MODEL. §9 is how to replace them with
HARDWARE numbers.

---

## 1. Identity

| | |
|---|---|
| Build tag | **`st79`** (boot banner `STEMTAPE BUILD st79`) |
| Firmware source commit | `a7c6644` — *st79: fast upload stream, table CRC-32, and a ceiling for the sustained scrub*; `db06eac` — *the scrub's ceiling waits for a pattern, not a second deep cap* |
| Built at | `db06eac4f891bb24b280e4820a91b2e9f819b883` (CI run 47729934345, four jobs green) |
| Binary | 161,664 B, SHA-256 `dfc7eb1a63aea9f79d2f3548f1b683a4849e7a3c3c87dc97aa05f9608cc37140` |
| Artifact | `stemtape-player-audit` of that run → `zephyr.bin` |
| Baseline | `st78`, `be3390c` — 153,364 B, SHA-256 `2fb66920bd1e990ef9046c0c6e2dcc692816946d54c5a3cb2e162c1183ea82cc` (hardware-tested, accepted) |
| Zephyr | v4.3.1 **plus one patch**: `firmware/stemtape_player/patches/zephyr-cdc-acm-rx-large-transfers.patch` (§4.4) |

---

## 2. Where st78's upload time went

st78 through the companion: **about 122 KB/s** (the companion's own estimate
of ~12 minutes for an 87.8 MB song — HARDWARE, measured by the companion,
not by the device). That is one 8,192-byte sector every ~67 ms. Per sector:

| Stage | Cost per sector | Source of the figure |
|---|---|---|
| USB receive, 128 packets of 64 bytes, each handed driver thread → USB stack thread → system work queue → application, one at a time | ≈ 28 ms | PUBLISHED: Zephyr issue #99779 / PR #114373 measured this exact receive path at **288 kB/s** on a full-speed controller. Not our measurement. |
| CRC-32 of the received sector, bit at a time | ≈ 8.2 ms | MODEL: ≈ 64 cycles/byte from the Cortex-M4 disassembly of the st78 routine, at 64 MHz |
| eMMC program, 16 blocks | ≈ 7–9 ms | MODEL: never measured on this device |
| eMMC read-back, 16 blocks | ≈ 3.2 ms | HARDWARE (earlier release): `650 + 159 × blocks` µs |
| CRC-32 of the read-back, bit at a time | ≈ 8.2 ms | MODEL, as above |
| Stem checksums | < 1 ms | MODEL |
| Companion: reply noticed on an 8 ms polling timer, next sector fetched from IndexedDB, next `U` sent | ≈ 4–10 ms | SOURCE (`Sp1Transport.read()` polls with `setTimeout(8)`; `sendSectors()` awaits each sector) |
| **Sum** | **≈ 60–68 ms** | consistent with the observed ≈ 67 ms |

Three things dominate, in this order: **the one-packet-at-a-time USB receive
path, the bit-at-a-time CRC (run twice), and stop-and-wait itself** (nothing
is received while the card works, and the card is idle while bytes arrive).
The eMMC is *not* the bottleneck in st78.

The USB controller is **Full Speed** (12 Mb/s). The bus ceiling for bulk data
is 19 packets × 64 B per 1 ms frame = **1.216 MB/s** (theoretical; a real
host schedules somewhat less). The stretch target of 1 MB/s is therefore
within ~18 % of what the wire can carry at all, before any storage work.

---

## 3. What changed

| | st78 (`U`) | st79 (`STREAM`) |
|---|---|---|
| Sectors in flight | 1 | up to **6** (the window) |
| Flow control | stop-and-wait | window from cumulative acks; USB NAK underneath |
| USB receive | one 64-byte transfer at a time | transfers of up to **1,024 bytes** while a frame is in flight (patched class), straight into the sector's slot — no copy |
| CRC-32 | bit at a time, ≈ 64 cycles/byte | slicing-by-4 table, ≈ 9 cycles/byte (MODEL), identical values (HOST) |
| CRC of the incoming sector | after it has all arrived | incrementally, as the bytes arrive, on the receive side |
| eMMC program | 16 blocks per command | up to **48 blocks** (3 sectors) per command |
| Read-back | 16 blocks | the same burst, one command |
| Receive and storage | strictly alternate | overlap: the receiver fills slots while the streamer programs others |
| Acknowledgement | one 12-byte reply per sector | one 12-byte ack per burst, cumulative |
| Destination address | sent by the host, checked | **computed by the device** (`start + 16 × seq`) |
| New RAM | — | **none for the window** (§5) |

What did **not** change (SOURCE, and held by HOST tests):

- `BEGIN` allocates the extent; `COMMIT` compares the four stem checksums
  with the descriptor and writes the catalog transactionally to both copies.
- Every sector is programmed, **read back from the card**, CRC-32'd against
  the CRC the host declared, and only then folded into the stem checksums —
  from the read-back bytes, in order. The same `st_lib_upload_sector()` call
  `U` makes.
- An upload that is incomplete, out of order, or whose stem checksums do not
  match never commits; a song that did not commit is not in the catalog and
  cannot be selected or played.
- The song image is the same planar 48 kHz / 16-bit PCM. No compression of
  any kind was added (§10).
- SHA-256: as in st78, the content ID is computed by the companion and
  stored in the descriptor; the device never computed SHA-256 and still does
  not. The device's content check is the four per-stem 32-bit checksums plus
  per-sector CRC-32.

---

## 4. Architecture

### 4.1 The wire

```
L BEGIN  →  L STREAM  →  DATA DATA DATA … END  →  L COMMIT
                              ↑ acks, whenever the device has something to say
```

Frame, host → device (16-byte header, then 8,192 payload bytes for DATA):

| Off | Size | Field |
|---|---|---|
| 0 | 1 | `0xA6` |
| 1 | 1 | `0x59` |
| 2 | 1 | type: `1` DATA · `2` END · `3` QUERY · `4` CLOSE |
| 3 | 1 | `0` |
| 4 | 4 | `seq` u32 LE — DATA: sector index; END: number of sectors sent |
| 8 | 4 | DATA: CRC-32 of the payload; otherwise `0` |
| 12 | 4 | CRC-32 of bytes 0…11 |

Ack, device → host (12 bytes):

| Off | Size | Field |
|---|---|---|
| 0 | 1 | `0xA7` |
| 1 | 1 | status: `0` PROGRESS · `1` DONE · `2` RESEND · `3` CLOSED |
| 2 | 1 | reason (RESEND, CLOSED) |
| 3 | 1 | receive slots free, 0…6 |
| 4 | 4 | `next_seq` u32 LE — **every sector below it is on flash, read back, matched and hashed; nothing at or above it is** |
| 8 | 4 | CRC-32 of bytes 0…7 |

The complete protocol — the `STREAM` and `XSTATS` commands, the rules, the
reasons, timeouts, recovery and test vectors — is
`docs/stem-tape-library-protocol.md` §14.

### 4.2 The window: six slots, two bursts of three

The host may send DATA `seq` only while `seq < next_seq + 6`. Sector `seq`
lives in slot `seq mod 6` of a 49,152-byte buffer. The streamer takes up to
three *contiguous* received sectors, programs them with one multi-block
write, reads them back with one multi-block read into the same slots,
checks each, and releases them. While one burst of three is on the card the
other three slots are free to receive into — that overlap is the point.

A host that ignores the window loses nothing: the receiver stops taking
bytes (it disables the CDC receive interrupt), the endpoint NAKs, and the
host's write waits. The streamer re-enables it when a slot frees (HOST: "a
host that ignores the window loses nothing").

### 4.3 Who touches what, and when

| Party | Thread | Does |
|---|---|---|
| Receiver | system work queue (cooperative) — `cdc_rx_isr()` | header assembly, payload straight into the slot, running CRC |
| Service | streamer thread (preemptible) — `xfer_fast_service()`, `xfer_fast_burst()` | take a burst, program, read back, CRC, hash, release, acknowledge |

The streamer cannot preempt the work queue. The work queue can preempt the
streamer, so the streamer holds the scheduler lock around each of its short
bookkeeping calls into `st_fastup.c` — **never across an eMMC operation**.
A slot belongs to exactly one side at a time: the receiver until the
sector's CRC has matched, the service from `st_fu_take()` to
`st_fu_release()`. `st_fastup.c` itself has no lock, no clock and no I/O,
which is what lets the host test run it.

Whether USB reception and eMMC transfers can genuinely run at once on this
board was checked in the drivers rather than assumed (SOURCE): the USB
device controller receives by its own DMA from its interrupt into the armed
buffer; the eMMC moves data on SPIM3 by DMA with the streamer waiting on a
semaphore or polling. They share no peripheral and no lock. What they share
is one CPU and one bus — see the anomaly note in §8.

### 4.4 The Zephyr patch

Stock Zephyr v4.3.1's CDC ACM class arms exactly one 64-byte OUT transfer,
waits for it, hands it up through two threads, and arms the next. The nRF
USB driver underneath can already fill a large buffer across many packets
from its interrupt. The patch lets the class use that — **only when the
application says how many bytes are certain to arrive**:

- `st_cdc_acm_rx_expect` — bytes the host is certain to send without
  stopping (the rest of the frame in flight; `0` between frames);
- `st_cdc_acm_rx_chunk` — the largest transfer the class may arm (set when a
  stream opens, zeroed when it closes).

The class arms `min(expect − already buffered, FIFO space, chunk, 1024)`,
rounded down to whole packets, from its own single 1,024-byte buffer. With
either word at zero — everywhere outside a stream — it behaves exactly as
stock.

Why "certain to arrive": a multi-packet transfer completes on a short
packet or when its buffer is full. A CDC host sends no zero-length packet,
so a transfer armed for more bytes than are coming would sit holding the
ones that did. The application's promise is the remainder of an 8,208-byte
frame it has already seen the header of; the HOST test "the USB hint never
promises bytes that are not coming" checks that promise at every byte
position of every piece size.

The patch is applied by CI before the build, the build fails if it does not
apply, and the audit bundle carries the patch, its hash and the resulting
diff (which must be that one file).

**This patch has been compiled and linked by CI; it has not been run on
hardware.** If it misbehaves, `STREAM` with `rx_chunk = 64` selects the
stock receive path at run time without reflashing (§9.3).

---

## 5. Memory

### 5.1 The window is memory transfer mode already vacated

The receive window is the first six sectors of the loop-pin pool
(`g_stem_loop_pin_bufs`, 65,536 contiguous bytes = 8 sectors). The pool's
last sector has been the transfer scratch since st78. Entering transfer mode
already drops both loop pins and completes the quiesce handshake before the
first command is served, and leaving it refills the playback rings from
scratch — so the pool is unowned for exactly the lifetime of a transfer
session, and **nothing needs restoring** on exit.

| Guarantee | Held by |
|---|---|
| The window and the scratch do not overlap; the window fits the pool | two `_Static_assert`s in `main.c` |
| No stream is serviced before the audio and streamer threads are quiesced | `xfer_fast_service()` is called below the quiesce gate; wiring check section O |
| The stream is closed and the class's words zeroed on every exit path | `lib_xfer_exit()`; wiring check section O |
| The burst writer is the stream's only route to the card, and it is bounded | strict persistence gate (`ALLOWED_WRITE_FUNCS`), symbol gate |
| No allocation: every buffer is static | SOURCE — no heap call was added |

### 5.2 RAM, stack and buffers against st78

| | st78 | st79 | Δ |
|---|---|---|---|
| RAM used | 226,014 B | 227,458 B | +1,444 B |
| RAM free (floor 32,768 B) | 36,130 B | 34,686 B | |
| Application (`stemtape`) writable data (limit 4,096 B) | 2,449 B | 2,698 B | |
| Receive window | — | 49,152 B, **reused** (loop-pin pool) | 0 |
| USB receive buffer (patched class) | 64 B per transfer from the shared pool | + one 1,024-byte buffer | +1,024 B (`net_buf_data_st_cdc_rx_pool`) plus its `net_buf` header |
| Stream state (`g_fu`, statistics) | — | static | in the row above |
| CRC table | — | 4,096 B, **flash** (const) | 0 RAM |
| Flash (BIN) | 153,364 B | 161,664 B | +8,300 B (4 KiB of it the CRC table) |
| Largest stack frames (audio / render / streamer) | 396 / 252 / 100 B | 396 / 252 / 100 B — unchanged | |

(These are the linker's numbers from CI; they do not depend on hardware.)

The margin above the 32,768 B floor is now **1,918 B** (it was 3,362 B).
The floor holds, and nothing in st79 allocates at run time, but the next
feature that needs static RAM has less than 2 KB before the floor says no.

The first st79 build (`a7c6644`, CI run 47724960870) compiled, linked and
passed its RAM budget, and failed one gate — the scratch renders (§6.3). It
was never a release candidate; `db06eac` is the build.

---

## 6. Sustained fast-forward and rewind

> **Superseded.** Hardware testing of st79 found the sustained shuttle still
> defective. The ceiling described in this section could rise again during
> a hold and therefore wandered; the gate's tolerance was too loose to show
> it. st80 replaces it — see `docs/stem-tape-shuttle-st80.md`. The text
> below is kept as the record of what st79 shipped.

### 6.1 What was compared

`st_scratch.h` and `st_transport.h` are **byte-identical** between st73 (the
accepted reference) and st78. The audio path in `main.c` differs only by the
st77/st78 hooks around it. So nothing in the scrub's own code regressed —
the velocity target (1.5×), the envelope, the resampler and the governor are
the ones st73 shipped.

### 6.2 The cause (MODEL — inferred, not measured on hardware)

The scrub asks for 1.5×. The governor caps the tape's speed each block so
the playhead never reaches the end of what is in memory. When storage can
feed 1.5×, the cap is never the limit and the scrub is steady. When it
*almost* can, the model of the production code shows a cliff:

| Streamer budget per audio block | Scrub speed (model of production code) |
|---|---|
| ≥ 3,700 µs | 1.494× steady (σ 0.010) — st73's sound |
| 3,500 µs | 1.41 → 1.44 → 1.47 → 1.23 → **0.41** → … repeating every ~6 blocks (≈ 31 Hz), σ 0.39 |

A swing between 1.5× and 0.4× thirty times a second is a warble. The
trigger is consistent with the streamer having less headroom than it had at
st73: st74/st75 added telemetry on that path, st77 added the stem-scratch
hooks (the render frame grew 228 → 252 B), and a comment in `main.c` records
an earlier hardware measurement of the streamer being about three points
short of real time under load. **That the device is in this regime during a
scrub is an inference from the model matching the description; it was not
measured.** §9.5 is how to measure it.

### 6.3 The correction — scrub only

`st_scr_ceiling()` in `st_scratch.h` gives the scrub a ceiling that starts
at 1.5× and is lowered only when storage shows, **persistently**, that it
cannot hold what is being asked:

- A cap more than 1/16 under the speed the tape would have had this block is
  "deep". At full speed a deep cap is only *watched*: a healthy scrub meets
  a few on arriving (turning from a forward scrub straight into a backward
  one, st73 is capped deep twice in nine blocks while the ring refills, then
  runs at 1.5× untouched). Deep caps that keep coming — each within 32
  blocks of the last — for **48 blocks (256 ms)** are the pattern, not an
  arrival, and the ceiling then goes halfway from where the tape was toward
  the *gentlest* of them.
- A lowered ceiling settles onto any cap below the tape, with no tolerance,
  so the same small easing does not recur every refill.
- After each drop it waits before trying for more, doubling 64 → 512 blocks,
  and rises 1/64 per block only on a whole window of evidence showing an
  eighth of headroom (or caps that would carry 1.5× itself).
- It is forgotten the moment the scrub ends or changes direction.
- The governor still has the last word: speed = min(ceiling, cap).

It applies to the sustained scrub **only**. Strokes, master scratch, stem
scratch, the stationary hold and the release never consult it (HOST: the
scratch gate's existing 20 cases pass unchanged, and mutation SC-7 — "a
stroke is held under the ceiling" — turns it red).

**What the first CI run caught.** The first version of the rule dropped the
ceiling on a *second* deep cap within 32 blocks. The scratch-render gate —
which renders a fixed set of gestures through the production code and
requires the audio to be byte-identical to an independent re-creation of
st73 — failed: in the render's backward scrub entered straight from a
forward one, that rule held a healthy scrub at 1.31× where st73 runs at
1.5×. The rule was changed to the persistence test above, the renders are
byte-identical to st73 again for all three sources, and the case is now in
the scratch gate with a mutant (SC-16) that re-introduces the first rule.

| | Model result (HOST, scratch gate and render gate) |
|---|---|
| Storage that keeps up | **sample-for-sample st73/st78**: the ceiling never moves; renders byte-identical |
| Healthy storage, forward scrub then straight into backward (and the reverse) | ceiling never lowered; back at 1.5× |
| Streamer at 3,500 µs, from the first block of a scrub | the ceiling first comes down ≈ 0.4 s in (block 72–75); until then the scrub behaves as st78 did |
| Streamer at 3,500 µs, 8 s forward scrub after settling | 0.929× … 1.157×, mean 1.084×, ceiling lowered 3 times — against st78's 0.41× … 1.47× every six blocks |
| Streamer at 3,500 µs, 8 s backward scrub after settling | 1.069× … 1.132×, mean 1.097×, ceiling not lowered again |
| Storage recovers mid-scrub | the ceiling climbs back to 1.5× |

So where st78 warbled, st79 should — after the first ~0.4 s of a scrub — run
at a steady ≈ 1.08–1.10×: **slower than 1.5×, but even**. If the device is
*not* in the starved regime, st79's scrub is st78's exactly, and the warble
has another cause this change does not address. The `STSCR2` line says
which (§9.5).

---

## 7. Throughput: modelled, not measured

All st79 rows are **MODEL**. Units: 1 KB = 1,000 B, 1 MB = 1,000,000 B.

| Configuration | Modelled rate | Basis |
|---|---|---|
| st78 `U` | ≈ 122 KB/s | HARDWARE (companion's estimate) |
| st79 stream, **patch not effective** (`rx_chunk = 64`) | ≈ 250 KB/s | receive stays near the PUBLISHED 288 kB/s; storage overlaps it instead of adding to it |
| st79 stream, large USB transfers working | ≈ 500–750 KB/s | per sector of streamer time: program ≈ 7–9 ms (MODEL, unmeasured) + read-back ≈ 2.8 ms (HARDWARE law) + CRC ≈ 1.2 ms + receive-side CRC ≈ 1.2 ms sharing the one CPU |
| Full-speed bus ceiling | 1,216 KB/s | USB 2.0 arithmetic; unreachable in practice |

Once the receive path is fixed, **the eMMC program time becomes the
bottleneck**, and it is the one stage that has never been measured on this
device. The 500 KB/s target is plausible, 800 KB/s is at the optimistic edge
of the model, and 1 MB/s would need the card to program a sector in under
5 ms — the model does not predict that.

### Expected upload times

| Song | st78 (≈ 122 KB/s) | 250 KB/s | 500 KB/s | 750 KB/s | 1 MB/s |
|---|---|---|---|---|---|
| 87.8 MB | ≈ 12 min 0 s | ≈ 5 min 51 s | ≈ 2 min 56 s | ≈ 1 min 57 s | ≈ 1 min 28 s |
| 162 MB | ≈ 22 min 8 s | ≈ 10 min 48 s | ≈ 5 min 24 s | ≈ 3 min 36 s | ≈ 2 min 42 s |

`COMMIT` adds the catalog writes; how long they take is reported as
`commit_ms` and has not been measured. There is no second pass over the
audio at commit: verification happened sector by sector, from the card. An
optional `L VERIFY` re-hash from flash, if the companion runs one, reads at
roughly 2 MB/s (MODEL from the HARDWARE read law), so on the order of 45 s
to a minute for 87.8 MB — it is a separate step and is not included in the
table.

---

## 8. Known limitations

1. **Nothing here is hardware-measured.** Throughput, the scrub's behaviour
   and the Zephyr patch's behaviour on a real host are all unverified.
2. **The Zephyr patch is new code in the USB receive path.** It is inert
   outside a stream, and a stream can be opened without it
   (`rx_chunk = 64`), but inside a stream it is the path every byte takes.
3. **nRF52840 anomaly 198 exposure rises.** SPIM3 (the eMMC's data path)
   can corrupt a transmitted byte when another DMA peripheral is active at
   the wrong moment; USB DMA now runs *during* eMMC programs, where in st78
   they alternated. A corrupted program is caught — by the card's CRC status
   or by the read-back CRC-32 — and repeated; it cannot be counted or
   committed. It would show as `rty` / `rs` above zero in `STFUP`, and as
   lost throughput. If it is frequent, that is a finding to act on.
4. **The companion decides the real number.** The device can only receive
   as fast as the browser writes. The Lovable prompt asks for pre-built
   frames, no per-sector `await` on the hot path, and an event-driven reader
   in place of the 8 ms poll.
5. **Six slots is all the idle memory there is** without touching playback
   buffers that would then have to be restored. With a card that pauses for
   longer than three sectors take to arrive, the link stalls for that pause.
6. **A scrub that storage cannot feed is now steady but slower** (≈ 1.08× in
   the model, not 1.5×), and only after about 0.4 s: the ceiling has to tell
   a pattern from an arrival, and for that long a starved scrub still
   behaves as st78's did. Restoring 1.5× under load means recovering
   streamer headroom, which is a different and larger change.
7. **No resumption across transfer sessions** (unchanged from st78): leaving
   transfer mode discards an open upload. Within a session, a closed stream
   can be reopened at `next_seq`.
8. **No compression.** See §10.

---

## 9. Hardware acceptance checklist

Flash st79. Everything in st78's checklist should still pass; the items
below are the new ones.

### 9.1 Nothing regressed (5 minutes)

- [ ] Boots, banner `STEMTAPE BUILD st79`, the st78 library is intact and plays.
- [ ] Song navigation, restart, LEDs, master scratch, stem scratch, loop, FX: as st78.
- [ ] **An st78-era companion (no stream support) still uploads a song** through `U`.
- [ ] Power-off hold works during an upload (`U` and stream), at any point.

### 9.2 The stream works (with the updated companion)

- [ ] Upload the 87.8 MB song. It commits, appears in the playlist, plays correctly end to end.
- [ ] Read `L XSTATS` (or the `STFUP` line) and record:

| Field | Meaning | Record |
|---|---|---|
| `mode` (`m=`) | `2` = the stream carried it | |
| `total_ms` (`ms=`, third) | BEGIN → COMMIT reply | |
| word 23 | **sustained end-to-end bytes/s, including commit** | |
| word 22 | stream-only bytes/s | |
| `commit_ms` (`ms=`, second) | the COMMIT itself | |
| `write_us` / `read_us` / `crc_us` / `hash_us` / `ack_us` / `idle_us` (`us=`) | where the streamer's time went | |
| `rx_us`, `rx_bytes`, `rx_calls` (`rx=`) | receive-side time (copy + CRC) | |
| `big=` | large USB transfers and their bytes — **`0,0` means the patch is not taking effect** | |
| `resends`, `write_retries` (`rs=`, `rty=`) | should be 0 on a healthy run | |
| `rx_waits` (`wait=`) | times the host outran the window | |
| `burst_max_us` (`bmx=`) | the slowest program + read-back | |

- [ ] `write_us ÷ bursts` is the eMMC program cost that was never measured. Record it.
- [ ] Upload the 162 MB song; same readings.
- [ ] Batch of three songs: all commit, order correct.

### 9.3 The A/B that isolates the USB patch

- [ ] Upload the same song with `rx_chunk = 64` (the companion's diagnostics
      toggle; `ch=64`, `big=0,0`). The difference in word 22 between this and
      the default run is what the patch is worth. If the default run is
      unstable and this one is not, ship with 64 and report it.

### 9.4 Interruption

- [ ] Pull the cable mid-stream. Reconnect: the previous library is intact, the partial song is not listed.
- [ ] Power off mid-stream. Same.
- [ ] Close the companion tab mid-stream; within about 30 s (10 s for the stream to give up on the host, then the 15 s transfer-mode idle) the device leaves transfer mode by itself and plays, library intact.
- [ ] Upload with storage nearly full: refused at `BEGIN` with `NO_SPACE`, nothing changed.

### 9.5 Fast-forward and rewind

Hold FUNCTION + rocker forward for 5 s, then backward for 5 s, with a song
playing. Then read `STSCR2`:

| Field | Meaning |
|---|---|
| `ceil=a,b,c` | ceiling now, lowest it reached, times it was lowered — in 1/256 (384 = 1.5×) |
| `vmin=` | slowest the scrub ran after reaching speed, same units |
| `gov=` | blocks the governor capped |

- [ ] Sounds steady in both directions (the ear's verdict; this cannot be tested by CI).
- [ ] If `ceil=384,384,0`: storage kept up, the scrub is st73's, and any remaining warble has another cause — report it with the `gov=` value.
- [ ] If `c > 0`: the device *was* in the starved regime (this confirms §6.2); `b` is the speed it settled at.
- [ ] Master scratch, stem scratch, stationary hold, release, loop and reverse under the hand: as st78.

---

## 10. Compression — considered, not done

Lossless compression would help only if the device could decompress faster
than the link delivers, and it would put a decoder on the playback path or
require a decompress-to-PCM pass during upload on a CPU that is already the
shared resource. Typical lossless ratios on mastered music are 0.6–0.7; the
receive path was losing far more than that to overhead. It is not
"demonstrably beneficial" until the measured bottleneck is the wire itself,
which §9.2 will show or rule out. Nothing lossy was considered.

---

## 11. Test evidence

| Gate | What it holds | Result |
|---|---|---|
| `tests/test_fast_upload.c` | the stream against a modelled companion, wire and failing card | 18 cases, 13,605 checks, 0 failures |
| `tests/test_crc32.c` | table CRC ≡ bitwise CRC | 3,256 checks |
| `tests/test_scratch_gate.c` | scrub ceiling + every earlier scratch case | 21 cases, 6,058 checks, 0 failures |
| Scratch renders | production scratch ≡ independent st73 model, byte for byte, 3 sources | identical (mix, vocal, drums) |
| `tests/test_song_library.c` | st78 library, unchanged | passes |
| Fast upload / CRC / ceiling mutations | 68 mutants, each must compile and turn its gate red | all 68 red |
| All earlier mutation suites | 17 suites | all 359 mutants red |
| Wiring check section O | `main.c` is held to what the host test transcribes | 13 items |
| Quiesce gate self-test | transfer never lands under a live thread | 13 mutants caught |
| RAM floor / ADC ceiling | ≥ 32,768 B free; exactly 10 `ladder_read()` sites | 34,686 B free; 10 call sites, unchanged |
| CI | four jobs | `stemtape-player`, `build`, `stemtape-m0`, `release-report` — all success (run 47729934345) |

Power-cut sweep through a streamed upload (HOST): 52 catalog/audio writes,
156 cut points (never lands / lands torn / lands as garbage): 150 leave the
library as it was, 6 leave it with the new song, **0 torn**.
