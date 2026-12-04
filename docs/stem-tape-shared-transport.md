# Stem Tape — the shared transport (st67)

st66 failed hardware validation: pitched loops crackled, a stem went missing
after a few wraps, stems stayed out of step after a loop was released, and
vocals were heard out of step with the instrumental stems with no loop
involved at all. Every host gate was green.

This document records what the review found, what st67 changes, what the new
verification does and does not show, and how to test it on the device.

**Status: built and host-verified. Not heard on hardware.**

## 1. What was wrong

The four stems were four independent tape heads. Each owned its position and
advanced it with `st_stream_advance_frames()`, which *freezes* a head whose
sector has not arrived from storage. They stayed together only as long as
nothing ever happened to one of them alone. Nine things did; all nine were
confirmed by reading the production source, and each is now a mutation that
turns the new gate red (§6).

| | Defect | Where it was | What it did |
|---|---|---|---|
| **A** | A stall moved the stems apart | `main.c`, whole-block underrun | It called `st_stream_advance_frames(.., 1)` on all four heads "to record the episode". The starved head froze; every *resident* head moved one frame. One frame of skew per stalled block, with silence playing. If the vocal stem was the late one, the other three crept ahead of it. |
| **B** | The stall was positional | `main.c`, co-location guard | It only fired for a starved head still exactly at the master's frame. After one frame of skew from A, that stem's later misses stalled nothing: it froze alone and drifted without bound. Nothing outside a loop wrap ever brought it back. |
| **C** | The loop seam mixed units | `main.c`, wrap arm | Armed when the master was within 128 *source* frames of the loop end, counting down that many *output* frames, while a separate clamp landed the master 128 output frames' worth of source before the end. Off unity those disagree. Above 1× the seam usually never armed and the wrap fell to the un-faded backstop, one lane at a time — a click per lap. Below 1× the jump came early and every lap was short. |
| **D** | One starved stem could not be refilled | `main.c`, mailbox release | The mailbox forbids the producer the slot of the consumer's held sector, and `main.c` released that hold only when *all four* stems missed. A stem that sought alone to a sector congruent (mod 6) to the one it last held could never be served while any other stem stayed resident. This is the stem that disappeared. |
| **E** | Lanes wrapped alone | `main.c`, backstop | Each forward lane was sought the moment *it* reached the loop end — a run before the master at pitch — which is exactly the lone seek D needs, invalidated one ring per lane per lap, and reset only that lane's resampler fraction. |
| **F** | A reverse release lost the fraction | `main.c`, reverse block | The rejoining lane took the master's integer frame but fraction 0. Off unity that left it a sub-sample behind for good and kept the shared resampler lane (st65) disengaged until the next wrap. |
| **G** | The producer overwrote advertised slots | `st_stem_bufmbox`, streamer | A refill wrote into a ring buffer while the mailbox still named its *old* sector, for the whole multi-millisecond read. A head that came back to that sector — a stem turned into reverse, a reverse release — acquired a buffer mid-rewrite and went on reading it after the publish. |
| **H** | A dropped pin left a stale pointer | `main.c`, residency | A stream remembers the sector it adopted. When the loop pin that was serving it was dropped or re-based — which the streamer did on every loop release and resize — the stream still said "resident", the pin lookup said no, and the code decoded `ring[active_slot]`: a slot last used for some other sector. Up to 10 ms of the wrong part of the song, on every stem, exactly at a release or resize. |
| **I** | The unity path left stale interpolator history | `main.c`, `stem_render_run()` | The 1× path neither reads nor writes the "previous frame" but left it marked valid. The next variable-rate run blended its first output from a frame that could be seconds old: a one-sample tick whenever the rate left unity or a stem was reversed again. |

Two storage inefficiencies made the pitched-loop case worse and are fixed
with them:

* While a stem was served from the loop pin, the ring was asked for the next
  sector — which the pin also held. Two of every three reads per stem per lap
  fetched bytes that were never decoded from the ring, so the first sector the
  ring really had to supply arrived late, later still at pitch.
* An urgent read (the consumer is waiting on this sector) was batched up to
  the next multiple of three, so one time in three it fetched a single
  sector, and the consumer was back one sector later behind three other
  stems.

**The st66 guard, for the record.** It excluded `END_OF_SONG` heads from the
wrap. A loop whose end is the end of the song parks the master in exactly
that state, so st66 would not have wrapped it. Not observed on hardware;
found in review; gone with the guard.

## 2. The invariant

> At every run boundary, every **ordinary** stem has the same integer song
> position and the same fractional resampler position as the master.

*Ordinary* means not reversed. *Independent* means reversed, which includes a
reversed head parked at the start of the song. Nothing else makes a stem
independent — not a late read, not a numerical difference, not a resampler
state.

Residency decides whether a stem is **audible** in a run. It never decides
**where** the stem is.

`src/st_transport.h` implements this. `main.c` calls it; the host gate links
it.

| Function | What it guarantees |
|---|---|
| `st_xport_converge()` | The invariant, checked and enforced before every run. With the rest in place it has nothing to do; `rep=` in the diagnostics counts the times it did. |
| `st_xport_adopt()` | Pin first, then ring; a sector adopted from the pin is forgotten when the pin stops covering it (H). |
| `st_xport_settle()` | A stem that is not reading its ring releases *its own* mailbox hold (D). |
| `st_xport_want()` | What to prefetch; skips what the pin already holds. |
| `st_xport_policy()` | The underrun policy (§3). By role, never by position (A, B). |
| `st_xport_wrap_arm()`, `_arm_clamp()`, `_wrap_due()`, `_wrap_jump()` | One unit system for the seam; the *boundary* ends a lap, the countdown only shapes the fade; one seek per forward stem, once (C, E). |
| `st_xport_bounds()` | Every forward lane gets the master's cursor inputs, resident or not. |
| `st_xport_commit()` | One advance, taken from the master lane, applied to every forward stem whether resident or not. |
| `st_xport_backstop()` | Forward stems wrap as a group or not at all (E). |

Supporting changes: `st_stream_advance_position()` (moves a forward head
regardless of residency), `st_stream_follow()`, `st_stream_mark_underrun()`,
`st_stream_drop_sector()`; `st_stem_mbox_producer_claim()` and the matching
re-check in `st_stem_mbox_try_acquire()` (G); `st_seam_force_due()`.

At unity, with no miss, st67 makes the same seeks at the same frames as
st64: the arm condition and countdown reduce to the old 128-and-distance, and
the unity playback hash (`0x2a737e00`) is unchanged.

## 3. The underrun policy

| This run | Verdict |
|---|---|
| every forward stem resident | **play** |
| no forward stem resident | **stall** — nothing can be played; nothing moves; no audio is skipped |
| some, not all | **stall**, coherently, for at most 10 blocks (53 ms) of one episode; after that **play on** with the missing stems silent but still moving with the master, until all are resident again |

A stall moves nobody, not even by a frame, so it cannot skew. Patience is
`ceil(3 × 16.1 ms / 5.333 ms)`: three other stems each served by one
worst-case read. It exists because a short coherent pause is the better
artefact for the ordinary case — a read a block or two late, or a reverse
release waiting on one sector: every stem re-enters together — while an
unbounded one lets a single unservable sector hold the whole mix silent.

A reversed stem never stalls the group and is never stalled by it.

**Storage cost.** A stall issues no seek and wastes no read: every missing
stem's request stays on the sector it is waiting for. Degraded playback can
waste at most the read in flight when the position leaves a sector the
missing stem never got. The read amplification seen at pitch came from E and
D (lone seeks, each invalidating a ring), not from the policy.

**Realtime cost.** Per run the transport adds four position compares, four
fraction compares and a handful of branches; nothing per sample. A silent
forward lane keeps the same cursor inputs as the others, so the shared
resampler lane stays engaged through a miss.

## 4. The loop seam at pitch

The fade takes 128 **output** frames, which is `seam_src =
st_rs_src_for_out(128, rate)` **source** frames. The transport is landed
exactly that far before the loop end and the seam armed there, counting the
output frames the remaining source will take. The jump is taken when the fade
reaches its bottom **or** the transport reaches the boundary, whichever is
first; the run bound never lets a forward stem past the boundary.

* Constant rate: every lap is exactly the loop length (gate: all laps exact
  at nine rates × five lengths × four start offsets).
* Rate rising during a fade: the transport reaches the boundary first and
  wraps there — no post-boundary material.
* Rate falling during a fade (an inertia brake): the fade bottoms out a few
  frames early and the jump is taken at zero gain. Bounded by the rate step
  across one fade; ≤ 5 source frames at 3 % of unity per block in the gate.

The previously documented source/output inconsistency is therefore resolved,
not preserved. The earlier measurement that "fixing the units alone made it
worse" came from a model that had omitted the arming clamp; it does not
describe the firmware.

## 5. Verification — what is real and what is modelled

`tests/test_transport_gate.c` (16 cases, 9,974 checks).

**Real production code**, linked or included unchanged: `st_transport.h`,
`st_stem_stream.c`, `st_stem_bufmbox.c`, `st_rs_cursor.h`, `st_resample.h`,
`st_seam.h`, `st_planar`, `st_pitch`.

**Transcribed from `main.c`**: the order in which `stem_audio_block()` calls
those functions, the reverse-request block, and `stem_render_run()`'s cursor
skeleton. The wiring check (section J) fails if `main.c` stops making those
calls in that order, moves a head or touches a mailbox hold any other way,
drops the rejoin fraction, the unity-path invalidation, the streamer's claim
or the pin-busy rule.

**Modelled**: the streamer (single-threaded; it calls the real producer
functions and completes each read after a configurable cost), the loop pin,
the control thread, and the tape. The tape's samples encode (stem, song
frame), so alignment is checked in the *rendered audio*: every audible stem
carries its own marker and the frame at the cursor, and every audible forward
stem carries the same frame.

**Why the old gates passed while the device failed.** They are
self-contained models of `main.c`. A green run proved the model, and the
model had left out the arming clamp, assumed a perfect streamer, and never
let one stem miss alone. They are retained and still green; they are not
evidence about the transport.

**Limits.** No concurrency (the audio thread never pre-empts a read in the
gate), no real storage timing, no audio. The lock-free handshake added for G
is covered by the existing two-thread mailbox test only for the paths that
test already exercised. A green gate says the logic keeps the forward stems
on one position under every sequence below; it says nothing about how the
device sounds.

Scenarios: initial and extended playback to the end of the song; every pitch
step; 400 random pitch changes plus glides and the return to unity; loops at
nine rates × five lengths × four start offsets, engaged late, with and
without the pin; a loop under a gliding rate; repeated resizing then release;
reverse engage, switch (including the master), release, inside a pitched
loop, and off the front of the song; a lone seek onto a held slot; one stem
late; one stem's storage dead for 600 ms; all stems starved; re-entry during
a refill; storage demand in an unpinned pitched loop; and a 298,524-block
soak of random pitch, loop, resize, reverse, switch and storage-fault
operations.

## 6. Mutations

`.github/scripts/stemtape_player_transport_mutations.py`. Each mutation edits
**production source** (two are compile-time switches for lines that live in
`main.c`), must compile, and must fail for a behavioural reason. The failure
text is the "before" measurement.

| # | Re-introduces | First failure |
|---|---|---|
| T-1 | A: stall advances every head | forward stem off the master 8 times, spread 1 |
| T-2 | B: commit only if resident | off the master 297 times, spread 280 frames |
| T-3 | D: release only when all four miss | 50 stalled blocks over 12 laps of a pinned loop |
| T-4 | E: backstop during a pending wrap | 6 un-seamed wraps |
| T-5 | C: arm in source frames | 11 of 11 laps short, by up to 60 frames |
| T-6 | C: count in source frames | 11 of 11 laps short, by up to 32 frames |
| T-7 | countdown alone ends the lap | 3,812 frames rendered past the loop end |
| T-8 | wrap moves only the master | off the master 33 times, spread 700 frames |
| T-9 | wrap drags a reversed stem | reversed stem moved by the wrap |
| T-10 | F: rejoin zeroes the fraction | fraction off the master |
| T-11 | invariant counted, not repaired | displaced stem not brought back |
| T-12 | patience never ends | healthy stems silent while one is dead |
| T-13 | no patience | a transient miss goes degraded |
| T-14 | G: no claim before write | 253 samples from a buffer mid-rewrite |
| T-15 | H: pin loss ignored | 14,907 wrong samples in the soak |
| T-16 | I: stale interpolator history | 18 wrong samples at unity reverse |
| T-17 | no landing on the arming frame | 6 un-seamed wraps |
| T-18 | `advance_position` freezes | off the master 297 times, spread 280 frames |

All 18 are red.

## 7. What the model says about storage, and what it cannot

In the gate's storage model (a flat 5.07 ms per read, 80 % of each block
available to the streamer) a pinned loop shows no stall after its first lap
at most rates and lengths, and a worst case of 5 stalled blocks over 12 laps
at +1.5 st for one loop position. Before the urgent-read fix in §1 the worst
case was 20 blocks over 12 laps (at +2 st); with defect D re-introduced a
pinned loop at -12 st stalls 50 blocks over 12 laps.

Those numbers are a property of the model's timing as much as of the code.
The transport claim is narrower and does not depend on timing: a sector that
is late where the pin hands back to the ring is a short, coherent stall that
moves nothing. Whether it happens on the device is what `XPORT stall=` is
for.

An unpinned loop stalls for about four reads on every wrap by construction
(169 of 4,300 blocks at 1×, 360 at +2.5 st in the model). The firmware pins
loops; this case is in the gate to bound seek and read counts, not as a
description of normal use.

## 8. Diagnostics

Three `XPORT` lines in the existing console output. The counters are plain
increments made by the audio thread on values it already has; they
accumulate from boot **with no console attached**. Nothing is printed,
allocated or read from storage on the audio path, and nothing is measured
per sample.

```
XPORT blk= run= runmx= u= l= i= stall= all= stallmx= degr=
XPORT rep=a,b,c spread=a,b wrap= bs= rwrap= seek= rel= stale= over= ausmx=
XPORT sil=a,b,c,d silmx=a,b,c,d
```

| Field | Meaning |
|---|---|
| `blk`, `run`, `runmx` | blocks, render runs, most runs in one block |
| `u`, `l`, `i` | runs on the unity path / the shared lane / walked per lane |
| `stall`, `all`, `stallmx` | stalled blocks; of which nothing was resident; longest single stall |
| `degr` | runs played with a forward stem silent |
| `rep=a,b,c` | **must be 0,0,0** — a forward stem found off the master's frame / off its fraction / having consumed a different count |
| `spread=a,b` | largest frame / fraction offset ever repaired |
| `wrap`, `bs`, `rwrap` | seamed loop wraps; un-seamed group wraps; reversed-lane wraps |
| `seek`, `rel`, `stale` | transport seeks; per-stem mailbox releases; reads that finished after the consumer stopped wanting them |
| `over`, `ausmx` | audio blocks over the 5,333 µs budget; worst block in µs |
| `sil`, `silmx` | per stem: runs rendered silent; longest silent streak |

`STEMPS miss=` (existing) still gives per-stem residency misses.

## 9. Hardware procedure

Listen with **nothing attached to the serial side**. Attach the console only
after stopping, read the three `XPORT` lines once, and note them against the
test. Power-cycle between tests to zero the counters.

1. **Plain playback**, one song end to end. Expect clean. `rep=0,0,0`,
   `stall` near 0 after start, `i=0`, `l=0`.
2. **Pitch alone**: step through the whole range and back to 0, a few
   seconds at each. Expect clean. `rep=0,0,0`, `i` ≤ a few, `over=0`.
3. **Loop at 0**: several lengths, 20+ laps each; resize up and down;
   release. Expect clean laps and a clean release.
4. **Loop at +1.5, +2 and +2.5**: same. This is the st65/st66 failure.
   Expect no click per lap, no slowdown, all four stems present, and stems
   together after release. `bs=0`, `seek = 4 × wrap` (plus reverse seeks),
   `silmx` small, `rep=0,0,0`.
5. **Loop at −5 and −12**: same.
6. **Reverse** a stem at 0 and at pitch; release; switch stems; reverse
   inside a pitched loop; release inside the loop; run a stem off the front
   of the song and release. Expect st64 behaviour, with the released stem in
   step.
7. **Change pitch while looping**, including the slow glide and a stop/start
   inside the loop.

How to read a failure:

| Seen | Read it as |
|---|---|
| `rep` non-zero | a path separated the stems that the review did not find; `spread` says by how much. They were pulled back each time, so listen for whether it was audible. |
| stems out of step with `rep=0,0,0` | not a position fault. Suspect audio content or the render path, not the transport. |
| `stall` rising once per lap | the pin-to-ring handoff is late on the device (§7). |
| `degr` > 0, one `sil` column large | that stem's storage is not being served; compare `STEMPS miss=`. |
| `bs` > 0 in a steady loop | a seam failed to arm. |
| `over` > 0 | the audio thread overran its block; `ausmx` says by how much. |
| crackle with every counter clean | not a transport fault. |

## 10. Not changed, and open

* On-disk and uploader formats, sample rate, bit depth, interpolation, pitch
  range, FX, scratch, MIDI, power, the deferred natural-EOF behaviour.
* A reverse release still waits (coherently) for the rejoining stem's sector,
  as st64 did.
* The seam still ticks through a stall, as before.
* Open: whether the pin-to-ring handoff has margin on real storage at +2.5 st
  for every loop position; whether the two-sided claim handshake is ever
  contended on the device; everything about how it sounds.

Recoverable builds: st64 `c0bac96`, st65 `dafc7d2`, st66 `e3e7998`.

---

# st68 — volume routing, pitched reverse, the release fade

st67 hardware: playback, sync, pitch, unity and pitched loops, loop release
and reverse all **passed**. Three defects remained: volume dropped while
raising the pitch, volume dropped while resizing a loop, and pitched reverse
sounded warbled and static. st67 is kept as a recoverable, partially
hardware-validated checkpoint (`b221d61`).

## 11. Both volume drops: one root cause, confirmed in source

The pitch rocker and the Volume buttons are one resistor ladder (AIN1):

    idle ~5 · rocker-down ~404 · Vol- ~737 · rocker-up ~1220 · Vol+ ~1825 · both ~2024

A press or release of rocker-up or Vol+ sweeps the rail **through the Vol-
band**. The master-volume path, the loop dispatcher and the pitch rocker each
wait for three agreeing passes (~24 ms), so a sweep passes them by. The FX
overlay did not: `main.c` fed it the single-sample decode, and its chord
machine reads one Vol- sample followed by anything else as a quick tap that
was not a chord — and fires `vol_minus_fire`, which `main.c` applied as one
master-volume step down (~3 dB).

* **Raising the pitch** (rocker-up) could therefore lower the volume, on the
  press or the release. Lowering it (rocker-down, ~404) never crosses the
  Vol- band, which matches the report: the drops came on the way back up.
* **Resizing a loop** did it twice over. Vol+ (lengthen) sweeps the Vol- band
  the same way. And every Volume press under the loop's modifier was
  withheld by the overlay for its 120 ms chord window and claimed meanwhile,
  so the loop dispatcher did not see it; the overlay then fired master
  volume itself — on release for a quick tap (master volume moved, the loop
  did *not* resize) or when the window expired for a held press (master
  volume moved, *then* the loop resized).

The logical volume really changed (`g_master_vol_q8`); nothing attenuated
the signal elsewhere. Seam attenuation, gain ramps, the resampler and
underrun silence were reviewed and are not involved, with one exception
(§13).

**Fix — `src/st_vol_route.h`** (production; `main.c` calls it, the gate links
it):

1. Every consumer of the rail, the overlay included, sees the same reading
   debounced over three passes.
2. While the loop owns Volume (a loop is running and its modifier is held),
   a Volume press is claimed by the loop for as long as it is down; master
   volume never steps for it, even if the modifier is let go first (st67
   stepped it by hold-to-repeat in that case).
3. The overlay still sees every press, so the FX chord works exactly as
   before. A tap it withheld while the loop owned Volume is handed to the
   dispatcher as the resize it was meant to be (`st_ctl` `vol_tap_dir`); a
   press held past the window reaches the dispatcher on the rail as before.
4. Master volume is written in exactly one place, from the route's verdict.

No gain compensation, normalisation or output-gain change anywhere.

## 12. Pitched reverse

**Rendered samples are correct.** The transport gate now checks a reversed
stem's rendered samples against the tape at its cursor (it previously checked
only the stem marker): 0 wrong samples across the pitch range, every stem,
sector crossings, loops, switching and starvation. Interpolation direction,
history, run construction and sector boundaries in reverse are not the fault.

Two real costs were, both confirmed in source:

* **One reversed stem took all four stems off the shared resampler lane.**
  `st_rs_cursor_locked()` correctly refuses when one lane runs backward, and
  st67 then walked all four lanes independently — the same per-lane path
  that crackled at ≥ +2 st before st65 — although the three forward stems
  are, by the transport invariant, still one cursor. st68 adds grouped
  helpers to `st_rs_cursor.h`: the forward stems walk once on their lowest
  lane, the reversed lane walks on its own, every lane still decodes and
  blends its own samples, and the fetch no longer calls the out-of-line
  `st_pl_decode_frame()` per output frame. A 60,000-spec differential test
  shows the grouped walk is bit-identical to the per-lane walk. Host timing
  (x86, not the device): 13–25 % less cursor time than st67's per-lane
  path, against about 2.3× the cost of the all-forward locked path. A
  reversed stem parked at the start of the song is lane-0-safe (the lead is
  the first lane with a partner).
* **A reversed stem cost one storage read per sector.** It asked for
  `needed − 3`, and the producer — which reads forward from the request, in
  batches aligned to the ring — then had exactly one missing sector to fetch
  each time the head stepped back. It now asks for the start of the batch
  below the one it is playing, so each read is a whole batch: 158 → 56 reads
  for 172 sectors at +2.5 st in the model (−65 % read commands for that stem,
  about −30 % of its read time; −4 % of all storage time).

**What this does and does not establish.** The model shows no starvation for
pitched reverse in st67 or st68 — its storage and CPU are not the device's.
The case that pitched reverse was starving on hardware rests on st65's
measurement (the per-lane path crackles at ≥ +2 st) plus the extra reads.
If the static persists in st68, the `XPORT` counters say which: `over=` /
`ausmx=` (audio thread), `stall=` and `sil=` (storage), `g=` (grouped runs).
Testing reverse at a *negative* pitch separates the two: it costs little CPU.

## 13. The release dip

A loop released while the wrap's fade was already running (the last 128
output frames of a lap) left the fade going down: it reached zero gain and
only then came back — a dip to silence with no wrap under it. Not a lasting
volume change, but an attenuation nobody asked for. `st_xport_wrap_abandon()`
now turns the fade around. The gate counts every output frame faded down
with no wrap pending; it must be 0.

## 14. Verification added

| Gate | What is real | Result |
|---|---|---|
| `tests/test_vol_route_gate.c` | `st_vol_route.h`, `st_fx_ctl.c`, `st_ctl.c`, `st_loop.c`, `st_ladder.c`; ADC edges modelled | 7 cases, 56 checks |
| `tests/test_transport_gate.c` (extended) | + grouped cursor helpers, reverse sample check, release-fade check | 20 cases, 13,425 checks |

Mutations: volume 7/7 red (`stemtape_player_vol_route_mutations.py`);
transport 25/25 red (7 new: st67 reverse requests, no forward group, a
group that never forms, a group ignoring the fraction, a group decoding the
lead's bytes, a grouped fetch at lane 0's index, the release fade left to
run). With the overlay fed the raw rail (st67), the pitch sweep alone steps
master volume 80 times.

Wiring (J-6, J-7): `main.c` must call the volume route in order, feed the
overlay the debounced reading, hand loop taps to the dispatcher, write
master volume once, and use the grouped cursor; each was checked by hand to
fail when broken.

## 15. st68 hardware procedure

Listen with nothing on the serial side; attach afterwards and read the
`XPORT` lines once; power-cycle between tests.

1. **Volume vs pitch.** Set a comfortable volume. Rocker down to the floor,
   then all the way up and back, single clicks and holds, repeatedly. The
   volume must not move.
2. **Volume vs loop.** Start a loop at unity. Under PLAY (momentary) and
   under FUNCTION (latched): quick taps and held presses of Vol- and Vol+,
   many times. Every press resizes; the volume never moves. Then release
   FUNCTION *before* a held Vol-: still no volume change.
3. **Deliberate volume** still works: bare Vol-/Vol+ taps and holds, with and
   without a loop running. The FX chord still opens the overlay.
4. **Pitched reverse**, no loop: at −12, −5, +1, +2, +2.5 reverse each stem
   in turn for ~10 s; release; switch stems. Listen for static. Read
   `XPORT`: `g=` large, `i=` ≈ 0, `over=0`, `stall`/`sil` small.
5. **Pitched reverse in a loop**, short and long, at +2 and −5; release
   inside the loop; release the loop with a stem reversed.
6. **Regression**: st67's whole list — plain playback, sync, pitch range,
   unity and pitched loops, resize, release, reverse at song start.

If the static remains at positive pitch but not at negative pitch, it is
CPU; if `stall`/`sil` climb with it, storage.

## 16. st68 hardware result — the confirmed transport baseline

**st68 passed all 24 hardware acceptance tests.** It is the
hardware-confirmed transport baseline that every later build is measured
against, and it stays recoverable.

| | |
|---|---|
| Commit | `a4901aa` |
| Tag in the image | `st68` |
| Binary | 121,016 bytes |
| SHA-256 | `0a235769b0b58e2e9e5b4cfbd71c4b891c4fea403466e0a695e7d39f5c768739` |
| CI artifact | `stemtape-player-audit` → `stemtape_player.bin` (run 47245424323) |

Confirmed on the device:

* clean, synchronized ordinary playback;
* the full pitch range;
* no unintended volume change (pitch adjustment, loop resizing);
* clean looping at unity and at pitch;
* loop resizing and release;
* individual stem reverse at unity and at non-unity pitch;
* reverse switching between stems, and release;
* reverse at the absolute start of the song;
* pitch, loop and reverse together, clean;
* **releasing a reversed stem while a loop stays active**;
* normal power controls.

**The reverse-release report was a false alarm.** An earlier note said a
reversed stem could not be released while a loop was held. Retested: it
releases, and the loop keeps running. No reverse-release change was made and
none is needed; nothing in st69 or later should be read as a fix for it.

What this does and does not upgrade. The §5 and §14 gates remain models of
storage and CPU timing; st68's hardware pass is what establishes that the
transport holds on the device, for the gestures and the song tested. It says
nothing about FX, which st68 did not touch and the 24 tests did not exercise
— that work starts in `docs/stem-tape-fx.md`.

Recoverable checkpoints, newest first:

| Build | Commit | Binary | SHA-256 | Hardware status |
|---|---|---:|---|---|
| st68 | `a4901aa` | 121,016 | `0a235769…c768739` | **confirmed, 24/24** |
| st67 | `b221d61` | 119,532 | `344f8f9d…79b51ffb` | partial: sync and loops passed; volume drops and pitched-reverse static found |
| st66 | `e3e7998` | 117,360 | `4ce7a153…` | superseded |
| st65 | `dafc7d2` | 117,344 | `58931dfb…` | superseded |
| st64 | `c0bac96` | 116,864 | `abac6ef8…` | superseded |
