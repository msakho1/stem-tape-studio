# Stem Tape st71 — loop resizing, FX in a momentary loop, and lights you can see

st70 is the partial hardware checkpoint (`docs/stem-tape-composition.md` §11).
st71 answers its four failures. Nothing in this document has been run on the
device; §8 says which claims a host can make and which it cannot.

| st70 hardware failure | st71 |
|---|---|
| Lengthening a loop with a stem reversed: feedback-like sound, then playback stops | **Not reproduced. No confirmed cause.** One real way for a loop to end in silence found and fixed; diagnostics added (§1) |
| Ordinary loop resizing: sounds like the loop moves; the four-step indication cannot be recovered | **A control defect confirmed and fixed** — ordinary-length presses were being dropped, since st68. Loop anchoring itself is unchanged since st68 (§2) |
| FX cannot be used in a momentary loop | **Root cause confirmed: the decoder, not the hardware.** Fixed with predicted — not measured — ladder values (§3) |
| Effect-specific lights | **Three design faults fixed** (too subtle, masked, too fast). Whether they now read well is a hardware question (§5) |

---

## 1. Loop lengthening with a stem reversed — not reproduced

I could not make this happen and I have not found its cause.

**What was run.** The whole production transport (`st_transport.h`,
`st_stem_stream.c`, `st_stem_bufmbox.c`, the resampler cursor, the reverse
code), driven by the production control pass from raw rail readings:

* twelve resize sequences with a stem reversed — every expansion and every
  contraction, 1 bar ↔ 1/8 bar, at 0, +2, −7 and +5 semitones, the reversed
  head at three different places in the lap;
* a 6,000-trial random fuzz of resize / reverse / switch / pitch sequences on
  songs of random length, with typical and worst-case storage timing, one
  stem slowed, and the loop pin on and off.

Checked after every step: every rendered sample (forward and reversed) is
the tape at its head's cursor; the forward stems are on one frame and one
fraction; no head is parked; the reversed stem stays inside the loop and
keeps sounding; under 10 % of blocks stall; no more than 8 render runs per
block on average. **Nothing fails in a way that would sound like feedback.**

**What the gate would see if it did.** A sound "like amplifier feedback" from
this firmware is, as far as I can construct one, a sliver of tape repeated:
either a head pinned to one-frame runs (the audio thread then also starves
the streamer — the st64 failure) or a head bounced between two frames. The
mutation LR-7 builds exactly that (a reversed head sent back to the loop's
start instead of its end) and the gate reports it as **256 render runs in one
block**. No unmutated sequence gets above 12.

**What I did find, and fixed, without claiming it is the cause.**

* *A loop that ends in silence until PLAY.* When a loop is shortened behind
  the head, the head finishes the period it is in rather than seek. If that
  period ends beyond the last frame of the song, the head ran to the end and
  parked at END_OF_SONG **inside the active loop** — where end-of-song
  handling is deliberately off and the wrap was waiting for a boundary that
  could not be reached. Four silent stems, transport still "playing". Found
  by the fuzz (5 of 3,000 trials on short songs); present since st67.
  `st_xport_loop_end()` now ends the period at the song's end. This needs a
  loop within one bar of the end of the song, so it is unlikely to be what
  you heard mid-song.

**What is different on the device that the host does not have.** The eMMC
and its real timing; the audio thread pre-empting a read; the FX rack inside
the render (the harness renders positions and samples, not effects); the DAC.
If the rack was running, I cannot exclude it: st71 does not change it.

**Diagnostics for the next session** (read over serial after stopping):

```
STLP idx=2 lo=1234000 hi=1295466 act=1 lat=1 ent=3 ex=2 lt=2 up=5 dn=7 tap=4 eof=0 run0=0 endlp=0
```

| Field | Meaning |
|---|---|
| `tap` `eof` | the only two ways playback stops: a PLAY tap, a natural song end. After an unexpected stop, whichever went up is why |
| `run0` `endlp` | must be 0: zero-length render runs; blocks begun with the master parked at the song end inside a loop |
| `up` `dn` `idx` | presses that lengthened / shortened; the division now (0 = 1/8 bar … 3 = one bar) |
| XPORT `runmx` | most render runs in one block — the buzz signature is a number near 256 |
| XPORT `over` `ausmx` | audio blocks over budget, worst block µs — the starvation signature |

If it happens again: stop, attach, and send `STLP`, the three `XPORT` lines
and `STFX`. They distinguish a transport stall (`stall`, `sil`), a run blow-up
(`runmx`), an overrun (`over`), an end-of-song (`eof`), a stray PLAY tap
(`tap`) and "the rack was on" (`STFX act=`).

---

## 2. Ordinary loop resizing — a control defect since st68

### Baseline: st68 → st70

The loop engine (`st_loop.c/.h`), the Volume route (`st_vol_route.h`), the
transport, the stream and the mailbox are **byte-identical from st68
(`a4901aa`) through st70 (`0731bad`)**. Identical press sequences run through
st68's and st69's control code give identical loop windows. Whatever st70 did
with a loop, st68 does too; the regression is not in a revision, it is a
defect st68 shipped with.

### The defect

The FX overlay withholds a Volume press for its 120 ms chord window, then
fires once: on release if the press was shorter, otherwise when the window
expires with the button still down. While a loop owns Volume, only the first
kind was handed to the loop. The second was left for the dispatcher to "take
from the rail", which needs the rail to hold for three more control passes
**after** the window has expired.

A press that ended in that gap was neither, and resized nothing:

| Modifier | Control pass | Presses that did nothing |
|---|---|---|
| PLAY held (momentary loop) | 8 ms | about 130–160 ms |
| FUNCTION held (latched loop) | 25 ms | about 130–220 ms, and under 60 ms |

130–220 ms is an ordinary deliberate press. On the production control pass,
three presses down and three up at 150 ms register **none**. So: press Vol−,
sometimes it takes; press Vol+ to come back, sometimes it does not — the
division ends up somewhere other than where the hands think it is, and "the
original four steps cannot be recovered".

**Fix.** The overlay's fire *is* the resize whenever the loop owns Volume, and
the rail level is not shown to the dispatcher for a press the loop has
claimed (so a hold is not counted twice). One press, one step, 80–900 ms, in
all seven loop/FX states the gate tries. (Under FUNCTION a press shorter than
about 60 ms is still not seen: three 25 ms reads. Unchanged.)

### What I did not change: where a loop sits

A loop starts on the frame PLAY went down and never moves; a resize moves
only its end (`st_loop.c`: "start_frame is deliberately NOT recomputed").
That is st68's rule and the gate now pins it (LR-5). Its consequences are
audible and are not new:

* **Lengthening adds what comes next in the song.** Half a bar → one bar
  plays beats 3 and 4 for the first time. That is "a later part of the track"
  — because it is.
* **Shortening behind the head finishes the lap first.** One bar → half a bar
  while the head is in beat 3 or 4 plays out to the bar line, then loops the
  first half.

If the loop you expected is a different one — say, the division the head is
in when you press — that is a different anchoring policy, and I have not
invented one. Tell me which you want.

### The lights

The chase is the playhead's beat, so it visits four LEDs for one bar, two (or
three, for a loop that starts mid-beat) for half a bar, one or two for a
quarter. It was never wrong about the loop; the loop was not where the
presses were meant to put it. *Host-verified*: one bar → Vol− → Vol− → Vol+ →
Vol+ shows 4, 2–3, 1–2, then 4 LEDs again at 90, 150, 190 and 400 ms presses.
st70's sources fail that at 150 and 190 ms with the division still on one bar.

---

## 3. FX in a momentary loop — the decoder, not the hardware

**PLAY is the top rung of the Track ladder**, and the decoder read every
voltage at or above it as "PLAY, Tracks unknown". So with PLAY held:

* an effect already held stayed held (st69) and latched effects kept going;
* **nothing on the Track buttons could be started, changed or released**.

**The ladder does expose it.** A Track pressed with PLAY adds its conductance
and lifts the voltage. From `firmware/stemtape_player/docs/ladder-measured.json`
and its fitted model (which reproduces the 15 measured Track states to within
8.3 counts):

| Buttons | Reading | Nearest other state | Band |
|---|---:|---:|---|
| PLAY | 1813 *(measured)* | 53 | 1790–1834 |
| PLAY + T1 | 1866 *(predicted)* | 53 | 1845–1887 |
| PLAY + T2 | 1919 *(predicted)* | 49 | 1900–1938 |
| PLAY + T3 | 2016 *(predicted)* | 45 | 1999–2033 |
| PLAY + T4 | 2179 *(predicted)* | 35 | 2165–2193 |

Measured jitter is ±6. All four Track buttons are affected equally and all
four are now decoded.

**The four PLAY + Track values are predicted, not measured.** If one is off
by more than its band the failure is closed: the reading names no row, PLAY
is still PLAY (anything ≥ 1790 is, exactly as before), and the Tracks are
held as st70 held them. It cannot invent a press. `STLAD` records what the
rail really read:

```
STLAD p=1808-1819/5210 t1=1861-1870/140 t2=0-0/0 t3=2011-2021/133 t4=0-0/0 x=1941-1960/12
```

per PLAY row, lowest–highest raw reading and how many; `x` is PLAY readings
that named no row. Hold PLAY, press each Track for a second, stop, read it. A
range sitting inside its band confirms the row; a cluster under `x` is a
centre to correct.

**Not claimed: two or more Tracks under PLAY.** Their predicted gaps fall to
26 counts. They read as PLAY with the Tracks held. No extra ADC conversion,
no change to how often the ladder is read.

### What works in a momentary loop now

| | |
|---|---|
| Engage / release an effect | Track under PLAY |
| Change which effect | release one, press another (one at a time under PLAY) |
| Effects held or latched before PLAY | continue (as st70) |
| Lift PLAY with an effect held | loop releases, effect stays held |
| Volume | the loop's resize — not the held effect's parameter |
| Solo (overlay shut) | Track under PLAY |
| **Latch an effect / reverse a stem** | **not in a momentary loop** — both need FUNCTION, and FUNCTION is what latches the loop. Latch or reverse first, or latch the loop |

That last row is grammar, not ladder. Changing it means changing what
FUNCTION does to a momentary loop, which is the loop contract you asked me to
preserve.

---

## 4. Gesture map

Unchanged from `docs/stem-tape-composition.md` §4, with these st71 changes:

| Gesture | st70 | st71 |
|---|---|---|
| PLAY or FUNCTION held + Vol± | resize, if the press was under ~130 ms or over ~160/220 ms | resize, every press |
| PLAY held + Track | nothing | overlay open: that effect; overlay shut: solo |
| PLAY held, Track released | effect stuck until PLAY lifted | released at once |

**FX / loop isolation, as tested** (203 press sequences × 6 presses, plus the
composition gate's 16 combinations): a resize press never moves an FX
parameter, the target or a latch; a parameter or target gesture never moves
the loop; reverse never latches and a latch never reverses; opening and
closing the overlay never touches the loop; entering and leaving a loop never
resets FX state; nothing steps pitch or volume. The one confirmed routing
conflict was §2's.

---

## 5. Lights

The loop chase in FX mode was confirmed; the effect lights were not. Three
things in st70's design would produce that.

**Too subtle.** st70 published absolute levels and mapped a fixed −33…−3 dBFS
window onto the light. A stem at −25 dBFS moved its light through a fifth of
the range; a quiet one, not at all. Each level now has a slow reference — the
loudest it has recently been — and what is shown is where the level stands in
the 24 dB below it. *Measured on the real rack:* a tremolo moves the filter
light 61…150 at −14 dBFS and 61…150 again 26 dB quieter.

**Masked.** Layers were combined by "the brighter wins", so an effect on the
LED the loop chase was on showed nothing for that whole beat — and with a
quarter- or eighth-bar loop the chase never leaves one LED. There the effect
is now drawn as a dip in the chase LED (255 down to 160 at most), and the
other effect lights are capped at 150. The chase LED is the brightest on the
row at every instant, and the effect on it is visible.

**Too fast.** A stutter fragment under 100 ms retriggers faster than a flash
can be seen (a 1/64 note at 120 BPM is 31 ms). The flash now spans 2, 4 or 8
retriggers — the fewest that make it at least 100 ms. It still starts on a
retrigger and still halves and doubles with the parameter.

| Light | Shows | Notes |
|---|---|---|
| Loop | sequential chase on the playhead's beat; 4 / 2 / 1 LEDs by division | unchanged; kept in FX mode |
| Filter (T1) | level of the filtered signal | its reference falls slowly (≈2 dB/s) so a sweep outruns it: 132 → 65 as the filter closes over 2.3 s, back to 129 eight seconds on |
| Echo (T2) | a flash per repeat, dimmer each time, through the tail | first repeat is always full effect brightness |
| Distortion (T3) | level of the driven signal | a steady signal is a steady light (deviation 3 of 255) |
| Stutter (T4) | on/off per visible flash period | ≥ 100 ms |
| Reverse | steady, blinking off on the beat; Track row overlay shut, side row overlay open | unchanged — confirmed on hardware |
| Engaged, silent | 56 of 255 (was 36) | "on" vs "off" |
| Latched, overlay shut | S2 = filter/distortion, S3 = echo/stutter, floor 72, full range | |

All of it is still measured from the rack once per audio block; there is no
LED-side animation.

**I do not know that this is enough.** I could not see why the st70 lights
failed, only what in the design would. If they still fail, the most useful
things to tell me are: which LED you looked at, whether it was dark, steady
or moving, and the `STFX` line (it shows whether the effect was active and
the rack running at that moment).

---

## 6. Production changes

| File | Change |
|---|---|
| `st_vol_route.h`, `st_ctl_pass.h` | the overlay's fire is the loop's resize; a claimed press is not also read off the rail |
| `st_transport.h` (+ its two call sites) | a loop period never ends past the song |
| `st_ladder.c/.h`, `st_ctl_pass.h` | PLAY rows; `st_ladder_mask_known()` |
| `st_fx.c/.h` | `st_fx_visual()` only: relative levels, slow references, visible stutter period. **No kernel touched** |
| `st_led_mvp.c/.h` | relative levels; the chase dip; floors and caps |
| `main.c` | STLP / STLAD diagnostics; tag `st71` |

Not touched: the effect kernels, the loop engine, the stream, the mailbox,
storage, MIDI, power, EOF policy. No scratch.

---

## 7. Realtime and memory

Candidate: **st71, `d034401`**, CI run 47470145940, all four jobs green.
129,196 bytes, SHA-256
`f24886bd10bca8040db24dd7a469fe4d2c139ad546fc40af4aba4b9457538de3`.

| From the linked image | st70 (`0731bad`) | st71 (`d034401`) |
|---|---:|---:|
| Rack, all four (modelled cycles/frame) | 242.2 | 242.2 |
| Rack, all four, distortion hardest | 322.2 | 322.2 |
| Rack, worst single block | 541.8 | 541.8 |
| filter / echo / distortion / stutter | 46.4 / 65.2 / 118.6 / 12.6 | 46.4 / 65.2 / 118.6 / 12.6 |
| `st_fx_visual` (the LEDs' audio-thread cost) | 342 cycles/block, 1.34/frame, 0.10 % | 510 cycles/block, 1.99/frame, 0.15 % |
| FLASH | 128,060 B | 129,196 B (+1,136) |
| RAM used / free (linker) | 224,350 / 37,794 | 224,478 / 37,666 (−128) |
| Above the 32,768 B floor | 5,026 B | 4,898 B |
| Stack frames: render run / audio block / rack | 228 / 332 / 100 | 228 / 332 / 100 |

The cycle figures are a model priced from the linked image, not a measurement
on the device. The kernels are untouched and cost what they did. The 128
bytes of RAM are the two diagnostic blocks (STLP, STLAD: 52 B), five bytes of
LED-reference state, the ladder's and loop route's new fields, and section
alignment.

What changed for the audio thread: `st_fx_visual()` keeps three references
and does one divide (+168 cycles a block); three diagnostic counters; one
compare where the loop boundary is computed. No per-sample work, no buffer,
no storage read, no extra ADC conversion.

---

## 8. Verification

| Gate | Real | Cases / checks | Mutations |
|---|---|---|---|
| `test_loop_resize_gate.c` *(new)* | control pass → transport → rendered positions | 26 / 5,345 | 12, all red |
| `test_fx_compose_gate.c` | control pass, both ladders, LED decision; now with physically real ladder voltages | 19 / 467 | 24, all red |
| `test_reverse_compose_gate.c` | as st70 | 4 / 508 | 6, all red |
| `test_led_compose_gate.c` | real rack → real LED decision | 7 / 625 | 20 (with the matrix), all red |
| `test_st_led_mvp.c`, `test_ladder.c` | the modules | 259 / 450 checks | |
| every earlier gate | retained | 48 host builds | transport 25, rack 29, volume route 7 |

**Before / after on st70's sources:** the loop resize gate loses 251 of
1,218 presses (every one from 130 ms up to the dispatcher's settle); the
momentary-loop case fails on all four buttons; the chase-division case fails
at 150 and 190 ms with the division still on one bar.

**What the composition gate got wrong before.** It pressed PLAY over a held
Track by writing PLAY's own voltage — a reading the device cannot produce
with a Track down. The rig now computes the voltage of the buttons actually
held (`rail0()`), from the measured values and the ladder model.

| Host-verified | Needs the device |
|---|---|
| every press 80–900 ms is one resize; the loop's start never moves | that the dead zone is what you felt |
| the audio window is `[start, start + division)` after every resize, 4 pitches | that resizing *sounds* right |
| resize with a reversed stem: correct samples, no parked head, bounded runs | **the feedback-like sound** |
| PLAY + one Track decodes, from predicted voltages | **the four voltages themselves** (`STLAD`) |
| each light is a function of rendered audio; ranges, dip, flash period | **whether any of it reads well** |

---

## 9. Hardware acceptance, in priority order

Serial detached while playing. After each lettered block: stop, attach, save
`STLP`, `STLAD`, `STFX` and the `XPORT` lines.

**A. Loop resize (the regression).**
1. Play. Hold PLAY to a loop, tap FUNCTION to latch, release both. Chase: four LEDs.
2. Hold FUNCTION. Press Vol− three times at your natural pace. *Expect* a
   change on **every** press: half, quarter, eighth.
3. Vol+ three times. *Expect* every press to take, ending on four LEDs, the
   same bar you started with.
4. Repeat 2–3 with deliberately long presses and with quick ones.
5. Repeat with a momentary loop (PLAY held, Vol±).
6. `STLP`: `dn` and `up` should equal the presses you made.

**B. Lengthening with a stem reversed (the critical one).**
7. Latched loop, one bar. FUNCTION + double-tap a Track: reversed.
8. FUNCTION + Vol− ×3 (worked on st70), then FUNCTION + Vol+ ×3, slowly, a
   lap between each.
9. Repeat at +2 and −7 semitones, and with an effect latched.
10. If the feedback-like sound or the stop happens: note which press, stop,
    and save the diagnostics **before** pressing PLAY again if you can.

**C. FX in a momentary loop.**
11. Open the overlay. Hold PLAY to a loop. With PLAY held, press and release
    each Track in turn. *Expect* each effect to engage and release, the loop
    to keep going.
12. Hold an effect, lift PLAY: loop releases, effect stays.
13. Save `STLAD` after step 11 — this is the measurement the decode needs.

**D. Lights.**
14. Echo latched on a stem with clear hits: T2 flashes with the repeats and
    fades; unlatch, it carries on, then stops.
15. Stutter held: T4 flashes; raise its parameter — still a visible flash.
16. Filter held, sweep with Vol±: T1 dims as the sound darkens.
17. Distortion held: T3 follows the playing, steady on steady sound.
18. A quarter-bar loop with the effect on the chase's button: the chase LED
    blinks darker with the effect.
19. Close the overlay with effects latched: S2 / S3.
20. On a quiet stem and a loud one: the same movement.

**E. Regression.** st70's reverse-in-FX tests, FX with no loop, st69's FX
sound and performance, st68's 24.

---

## 10. Open

* **The feedback-like sound** (§1).
* **The four PLAY + Track voltages** are predictions until `STLAD` says
  otherwise.
* **Latch and reverse are not reachable inside a momentary loop** (§3).
* **FUNCTION-held presses under ~60 ms** are not seen (25 ms passes in the
  inherited FUNCTION branch).
* **Loop anchoring** is st68's. If it is not what you want, that is a
  decision, not a fix (§2).
* **The reversed stem after a shorten** may finish its pass outside the new
  window before wrapping into it, as the forward stems finish their lap.
* Scratch is untouched and should stay so until this is stable on the device.

---

## 11. st71 hardware result — the validated baseline

**st71 (`d034401`, 129,196 bytes, SHA-256
`f24886bd10bca8040db24dd7a469fe4d2c139ad546fc40af4aba4b9457538de3`, CI run
47470145940, all four jobs green) passed all 50 physical hardware acceptance
tests. It is the recoverable, hardware-validated baseline for the transport,
the FX, control composition and the LEDs.**

| Category | Result |
|---|---|
| Ordinary loop resizing | 9 / 9 |
| Reverse and loop expansion | 9 / 9 |
| Momentary loop and FX | 9 / 9 |
| Effect-specific LEDs | 12 / 12 |
| Essential regression | 11 / 11 |
| **Total** | **50 / 50** |

No failures or adverse observations were reported. Confirmed on the device:

* Loop shortening and lengthening work; the original division and anchor are
  recoverable; resizing works with reverse, pitch and active effects.
* The feedback-like audio and the unexpected stop seen on st70 did not recur.
* All four effects work in ordinary playback, in a momentary loop and in a
  latched loop.
* All four PLAY + Track ladder combinations function in the tested scenarios.
* Reverse engages, switches and releases inside FX mode.
* The effect-specific lights are visible, musically correlated and legible.
* All four effects together at +2 semitones; pitch, loop, reverse and FX
  together; stem synchronisation intact; no stray volume change, crackle or
  slow-down; power-off and recovery normal.

**What this result does NOT establish.** No serial diagnostics were collected
in the session, so:

* the four PLAY + Track ladder voltages (§3) are still PREDICTED values that
  work in practice — `STLAD` has not been read and they have not been
  physically measured;
* the root cause of st70's feedback-like failure (§1) has NOT been
  established. It did not recur; that is all that is known. The fixes in §1
  and §2 are the only changes that could bear on it, and neither was shown to
  be its cause.

Free RAM 37,666 B; floor 32,768 B; margin 4,898 B.

Recoverable checkpoints: **st71 `d034401` (validated baseline)**, st70
`0731bad` (partial), st69 `3f00538` (FX DSP), st68 `a4901aa` (transport).
The next stage is master scratch: `docs/stem-tape-scratch-st72.md`.
