# STEM TAPE st81 — The Forward Shuttle That Stopped Being One

st80's forward shuttle failed on hardware. This document is the
investigation, the correction in st81, and — because the investigation could
not close every question from source and model alone — exactly what to read
off the device.

Each statement is labelled by where it comes from:

| Label | Meaning |
|---|---|
| **HARDWARE** | reported from, or measured on, a physical SP-1 |
| **SOURCE** | read from the code that is in the build |
| **MODEL** | the production code run against the gates' modelled streamer and storage — *not* the device |
| **INFERENCE** | a conclusion drawn from the three above that none of them states outright |

**Nothing in st81 has been run on a physical SP-1.**

---

## 1. Identity

| | |
|---|---|
| Build tag | `st81` (boot banner `STEMTAPE BUILD st81`) |
| Commit | `46a04249be6264c88108afecbc08ab381ae2fe51` (CI run 47770526730: all four jobs green) |
| Binary | 162,092 B, SHA-256 `cd2c50e54f85af635e80e8a7054ec27123c9e3ac010f2a223279c7e82318ed4f` |
| RAM | 227,586 B used, 34,558 B free (floor 32,768) |
| Changes | `src/st_scratch.h` (the shuttle's ceiling), `src/main.c` (streamer wake, diagnostics, tag) |
| Not changed | the gesture, the 750 ms hold, strokes, master scratch, stem scratch, the governor (`st_xport_gov_cap()`, byte-identical since st73), FX, loops, reverse, navigation, the library, the st79 upload stream |
| Supersedes | `docs/stem-tape-shuttle-st80.md` §5–§7 (the ceiling's rules and the hardware check) |


---

## 2. What hardware said (HARDWARE)

st80, on the device:

- Backward shuttle works perfectly.
- Forward shuttle works as intended for approximately 15 seconds after power-on.
- It then begins fluctuating in speed and eventually loses its fast-forward
  functionality.
- Subsequent forward shuttle attempts do not restore it.
- Power cycling restores it temporarily; the problem returns.

No console output was captured, so no `STSCR2` figure accompanies the report.

---

## 3. Forward against backward, path by path (SOURCE, MODEL)

The report is of one direction. Every stage a held shuttle passes through was
compared for the two directions.

| Stage | Forward | Backward | Differs? |
|---|---|---|---|
| Rocker decode (`st_vol_decode()`) | band 950–1499 (`VOL_TEMPO_UP`) | band 200–559 (`VOL_TEMPO_DOWN`) | Fixed thresholds, no adaptive state. Both bands are still the inherited, **unmeasured** ones (`st_vol_ladder.h`). |
| Debounce, 750 ms hold, SCRUB bit (`st_scr_ctl_service()`) | same code, sign of `dir` | same | No |
| Looper "chop" surface under FUNCTION + rocker | not reached: the rocker reading is consumed (`rocker_consumed`, `st_ctl_pass.h` step 4) | same | No. Verified in source; unchanged since st72. |
| Velocity model (`st_scr_xport_block()`, `st_scr_step()`) | `+mag` | `−mag` | No |
| st80 ceiling (`st_scr_ceiling()`) | magnitude only | magnitude only | No — **and one `learned_q16` for both** (§4) |
| Storage request (`st_xport_want()`) | `needed + 1`, batched by the mailbox's deferral rule | start of the batch below | Different rule, same result: one 3-sector read per stem per batch, issued as the head enters the batch before it. MODEL: 3.00 sectors per read both ways, 3,657 µs of streamer time per block both ways at 1.5×. |
| Runway and governor (`st_xport_runway()`, `st_xport_gov_cap()`) | `dir` | `dir` | No. MODEL: least runway 567 frames forward, 570 backward. |
| Renderer (`st_rs_cursor_locked()`) | shared cursor | shared cursor (st72) | No |
| Song edge (`st_xport_edge_is_song()`) | last frame | first frame | Symmetric |
| Storage writes during playback | none | none | — |

**Finding.** No stage treats a forward shuttle differently from a backward
one in a way that could fail one and spare the other. In the model the two
are the same to within three frames of runway. *The directional asymmetry is
not in the transport code.*

That leaves the device itself (reads that cost more one way than the other —
nothing in source suggests it and nothing measures it), or one shared state
that the two directions *experience* differently. §4 is the second, and it is
in the source.

---

## 4. Root cause of the permanent loss (SOURCE, MODEL, INFERENCE)

### 4.1 The only state that outlives a hold (SOURCE)

"Subsequent attempts do not restore it; a power cycle does" needs state that
survives a release and does not survive power-off. On the shuttle's path
st80 has exactly one such thing: **`learned_q16`**, the ceiling the last hold
ended at.

- it was written at the end of every hold whose ceiling had been lowered;
- it was read at the start of every hold, **in either direction**;
- stop/play kept it (`st_scr_xport_rest()`); only `st_scr_xport_reset()` —
  power — cleared it;
- it could only go down (st80 removed the upward probe on purpose).

### 4.2 What pushed it down (SOURCE, MODEL)

st80 lowered the ceiling of a hold for two reasons:

1. two short windows in a row → "this is what storage supplies";
2. every *later* short window in the hold → a sixteenth off, or an eighth if
   the tape had been thrown a quarter down, "until nothing reaches the tape".

Both misread a hiccup:

- **MODEL:** one hole of 5 to 21 ms in the streamer's time makes one short
  window **or two in a row** — the throw, and the ring finding its place as
  the tape arrives back — and never three. A real shortage makes them without
  end (748 of 748). Rule 1 fired on single hiccups.
- **SOURCE:** a 1.5× shuttle has about 2.6 ms in hand before the governor
  throws it (`st_xport_gov_cap()`; MODEL: 183 frames). The device's own
  measured worst read is 16.1 ms (`ST_LAT_READ_WORST_US`). Something always
  reaches the tape; rule 2 then takes a step for each, and no slower speed
  the rule can reach makes a 16 ms hole fit in the slack.

### 4.3 Reproduced (MODEL)

Storage that keeps up with 1.5× (4,300 µs of streamer time a block), and
every 2.5 s two blocks in which the streamer gets nothing (10.7 ms). One
forward hold of 24 s, then three more. Mean speed per 2 s:

| | forward, 24 s | forward again | backward | forward again |
|---|---|---|---|---|
| **st80** | 1.46 1.49 1.33 1.21 1.10 **1.00 1.00 1.00 0.97 0.94 0.94 0.94** | 0.94 | 0.94 | 0.94 → 0.89 |
| st73 code, same storage | 1.46 1.49 1.48 1.48 1.48 1.48 1.49 1.48 1.48 1.48 1.48 1.49 | 1.48 | 1.48 | 1.48 |
| **st81** | 1.46 1.49 1.48 1.48 1.48 1.48 1.49 1.48 1.48 1.48 1.48 1.49 | 1.48 | 1.48 | 1.48 |

st80 is at the song's own speed by the twelfth second and under it from the
sixteenth; every later hold, either way, starts and stays at 0.94×.

### 4.4 Why it is heard as one direction (INFERENCE)

At a ceiling of 0.94× **both** directions run at 0.94×, steadily:

- forward, 0.94× is slower than the song. The "fast-forward" loses tape
  against simply playing. It has lost its function.
- backward, 0.94× is still a tape running backward, at a constant speed.
  Against playing it still takes back 1.94 s of tape per second.

One shared number; one direction that stops working and one that does not.
The fluctuation is heard in whichever direction is being held while the
ceiling is stepping down — after that both are steady.

This matches every line of the report, **but it is an inference**: it
predicts that on the st80 unit that failed, `STSCR2 … lrn=` read well under
384 after the failure and that the backward shuttle was running at that same
reduced speed. That was not captured. §7 says how to settle it.

### 4.5 Answer to the question asked

> Determine whether ST80's downward-only learned ceiling is permanently
> penalizing forward shuttle following transient conditions rather than
> resolving the underlying issue.

**Yes** (SOURCE for the mechanism, MODEL for the timeline). It penalised
*both* directions permanently for transients it could do nothing about; the
forward one is where a penalty shows as a loss of function. The underlying
issue — a 1.5× shuttle has almost nothing in hand — it did not touch.

---

## 5. The correction (SOURCE)

### 5.1 Nothing is remembered

`learned_q16` is deleted. Every hold, in either direction, starts from 1.5×
whatever any earlier hold did. `st_scr_xport_rest()` leaves exactly what a
reset leaves. There is no state on the shuttle's path that outlives a hold.

### 5.2 A hiccup costs nothing

The step-per-short-window rule is deleted. One short window, or two running,
changes nothing: the governor's own drop and climb back to the **same**
speed, as in st73, and the ceiling does not move — the first time in a hold
or the fiftieth.

### 5.3 What is kept, and why

Within one hold the ceiling still comes down for **one** reason: a shortage
that does not stop — `ST_SCR_SH_RUN` = 4 short windows running, twice what
any single hiccup makes in the model. It then goes to 7/8 of the measured
supply, in one step, for the rest of *that hold only*.

This is the part of st80 that the hardware report calls working ("backward
shuttle works perfectly"; "forward works as intended" until the ratchet
arrived). If a device genuinely cannot supply 1.5×, removing it would return
both directions to st78's every-batch warble. It is not a new mechanism and
it is narrower than st80's: it cannot act on a transient, cannot outlive the
hold, and has a floor above the song's speed (§5.4).

The margin is an eighth rather than st80's sixteenth because that is what the
governor wants in hand (it keeps the tape a block and a half from the end of
memory, and a batch takes four or five blocks to read). st80 took a sixteenth
and found the rest with the rule now removed.

### 5.4 Never the song's own speed or under it

`ST_SCR_CEIL_FLOOR_Q16` is now 1.0625× (was 0.5×). No rule can take a shuttle
to normal playback speed or below. On storage that cannot supply even that,
the governor alone limits the tape, block by block, as it does everywhere
else.

### 5.5 The streamer is woken by the request

SOURCE: `streamer_thread()` slept 2 ms (`k_msleep(2)`) whenever a pass found
nothing to read, and found out about a new request when the sleep ended — up
to 2 ms late, at random. The storage model had no such sleep.

st81: the audio thread gives a semaphore on the block any stem's request
changes; the streamer's idle wait is a take of it with the same 2 ms as
timeout. Nothing that relied on the 2 ms cadence waits longer; a request no
longer waits at all.

MODEL (the rig given the same sleep, `ST.poll_us`), 16 s at 1.5×, thrown an
eighth down or more:

| streamer time a block | woken by the request | sleeping 2 ms when idle |
|---|---|---|
| 4,300 µs (to spare) | 0 | 0 |
| 3,750 µs | 0 | 119, slowest 0.49× |
| 3,700 µs (just enough) | 0 | 301, slowest 0.50× |

The sleep does not make a shuttle slower; where the streamer has just enough
time it makes it **irregular** — "accelerating and decelerating
unpredictably". Whether the device sits in that band is not known (§6).

### 5.6 What was deliberately not done

- No new speed regulator of any kind.
- The governor, the slews, the stroke and the release are untouched.
- No change to the ring, its batch size or its alignment (see §6).

---

## 6. What st81 does not establish, and what it does not fix

Stated plainly, because this is the third shuttle correction.

1. **The cause of the transients on the device is not measured.** The model
   reproduces the report with a hiccup every 2.5 s. Whether the device's are
   slow reads, control-thread bursts, console output (a host holding the
   serial port open gets a diagnostic dump every 2 s while playing) or
   something else is unknown.
2. **Whether the device can supply 1.5× at all is not measured.** If it
   cannot, st81 settles each hold at 7/8 of what it can, as st80 did on a
   first hold — a stable shuttle, not a 1.5× one.
3. **A hiccup is still audible.** With the ratchet gone a hole the slack
   cannot absorb is what it was in st73: one dip of roughly 0.17 s and back
   to the same speed. MODEL: a 10.7 ms hole every 2.5 s costs 1% of mean
   speed. *"No random deceleration" is not met if the device has such holes*;
   "no progressive degradation" and "no power cycle" are.
4. **The structural limit is untouched.** At 1.5× the batch beyond the
   runway must be read for all four stems (≈14.6 ms of streamer time) in the
   time the tape takes to cross one batch (21.2 ms), and the read cannot start
   earlier because the ring is two batches deep. Removing it needs one of:
   a third batch of ring (24.6 KB; about 1.9 KB is free above the 32 KiB floor),
   staggering the four stems' batch boundaries so their reads do not queue
   behind one trigger (a change to the ring mapping, the request rules and
   the governor's edge ageing — the core of validated playback), or giving
   the streamer priority over the control thread. Each is a real change to
   audio-critical code. None was made on a guess; §7's numbers choose.

---

## 7. What to capture (HARDWARE)

One capture answers §4.4 and §6.1–6.2. A serial console on the device's USB
port, opened **before** step 1 and left open (the dump prints every 2 s
while playing; `STSCR2`, `STEMIO` and `XPORT` are the lines that matter).

**On st80** (optional, confirms §4.4): reproduce the failure, then copy one
`STSCR2` line. `lrn=` under 384 with `ceil=` equal to it confirms the
ratchet; `lrn=0` refutes this analysis and should be reported as such.

**On st81:**

1. Power on. Play a song at least 2 minutes long, from its start. Note
   whether the companion app or anything else has the serial port open.
2. Play 20 s without touching anything. Copy the last `STEMIO` and `XPORT`
   lines (playback baseline: `rdus=` / `rdusmx=` are the last and worst read
   time in µs, `stall=` the stalled blocks).
3. Hold FUNCTION + rocker **forward** for 30 s without releasing. Release.
   Copy the next `STSCR2`, `STEMIO` and `XPORT` lines.
4. Hold FUNCTION + rocker **backward** for 30 s. Release. Copy the same three.
5. Forward again for 30 s. Release. Copy the same three.

What each field decides (1/256 units; 384 = 1.5×):

| Field | Reading | Means |
|---|---|---|
| `cf=`, `cb=` | 384 | that direction was never slowed: storage supplied 1.5×. |
| | 272–383 | a sustained shortage that way; the value ×8/7 is what storage supplies. **Different `cf` and `cb` is a real directional difference in the device** — the thing source and model could not show. |
| | 272 exactly | at the floor: the device cannot supply 1.06× that way. |
| `gf=a/b`, `gb=a/b` | a/b ≈ 1/4 | healthy: the governor's own 1/64 easing once a batch. |
| | a/b well over 1/4 | storage is holding the tape back that way. |
| `vf=`, `vb=` | ≥ 378 | never thrown. |
| | under ~300 | thrown by a hiccup; with `cf/cb = 384` these are transients (§6.3). |
| `sh=` | climbs by 1–2 per audible dip | hiccups, counted. |
| `brk=` | must not climb while the rocker is held | if it does, the rocker is being read as released: an input fault (the FWD/RWD ladder bands are unmeasured), not storage. |
| `STEMIO rdusmx=` | compare with the baseline | the worst single read. A value several ms above the baseline after a shuttle is the hiccup of §6.1, measured. |
| `XPORT stall=` | should not climb | blocks in which the tape ran out of memory altogether. |

With those three `STSCR2` lines and the baseline, the next step is a decision
rather than a guess: `cf=cb=384` and `vf/vb` low → transients, fix §6.4;
`cf≠cb` → a directional supply difference to chase in the read path;
`brk` climbing → the rocker bands.

---

## 8. Hardware acceptance for st81

1. **Nothing regressed**: playback, strokes, master scratch, stem scratch,
   FX, loops, reverse, navigation, upload — as st80.
2. **The reported failure is gone**: after a minute of forward shuttling in
   total, a forward hold is still a fast-forward; a hold after release is as
   fast as the first; no power cycle is involved at any point.
3. **Backward is what it was** on a first hold in st80.
4. **Release** returns to normal playback from where the tape is.
5. Report separately: whether brief dips are heard during a long hold, how
   often, and in which direction — with the `STSCR2` lines of §7.

---

## 9. Tests (MODEL / HOST)

`tests/test_scratch_gate.c`, case *"the shuttle holds one speed"* — 21 cases,
4,899 checks:

- **the st80 failure, reproduced**: hiccups of 1, 2 and 3 blocks every 2.5 s;
  a 24 s forward hold, then forward, backward, forward, backward. Required:
  no hold starts under a ceiling an earlier one left; no hiccup lowers the
  ceiling; no 2 s stretch at or under the song's speed; the last 2 s as fast
  as the first; tape gained (forward) or taken back (backward) against
  playing.
- **storage that differs by direction**: one direction short of 1.5×, the
  other not, three rounds each way, then the shortage removed. The short
  direction settles; the other runs at the limit; when the shortage goes, so
  does the slowing.
- **the streamer's idle sleep**: the table in §5.5.
- rules: thirty hiccups in a hold, bursts of three, a shortage beginning five
  seconds in, the floor, nothing surviving `st_scr_xport_rest()`.
- the st80 sweep, both directions, with seven further holds each.

`.github/scripts/stemtape_player_fast_upload_mutations.py` — mutants SC-4
(two windows running taken for a shortage), SC-6 (a step for every later
short window) and SC-12 (a hold starts where the last ended) each put one
piece of st80 back and each turns the gate red on the checks above.

The wiring check pins: no `learned_q16` in `main.c` or `st_scratch.h`; the
semaphore's one give (after the requests are posted) and one take (the
streamer's idle wait, 2 ms timeout).
