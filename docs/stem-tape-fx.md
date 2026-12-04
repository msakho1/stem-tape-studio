# Stem Tape — FX performance, composition and sound (st69)

Hardware, before this work: engaging distortion and echo crackled, playback
audibly slowed, effects did not sound like effects, and an effect engaged
inside a latched loop was reported not to engage.

This document records what the review found in the source, what st69 changes,
what is verified and by what, and how to test it on the device.

**Status: built and host-verified. Not heard on hardware.** Candidate: tag
`st69`, commit `3f00538`, 126,128 bytes, SHA-256
`f8b51ff42864883196eca1bed91df8334447daf5da3fdf956fd62a6c4cb7b7cd`, in the
`stemtape-player-audit` artifact as `stemtape_player.bin`. The transport
baseline it is built on is st68 (`a4901aa`), hardware-confirmed 24/24 —
`docs/stem-tape-shared-transport.md` §16.

Out of scope and untouched: scratch, MIDI, storage formats, power
management, deferred EOF.

## 1. What was wrong

Four separate things. The first is a model, the other three are measured on
the st68 rack itself (`tests/fx_st68_ref.h`, frozen from `a4901aa`).

### A. The rack cost a quarter of the core, per effect

`st_fx_process()` was called once per output frame from inside the render
loop: a cross-file call through a nine-register prologue, a dispatch loop
over all four effects, a ramp update each, and 64-bit arithmetic in the
shaper and the biquads.

Cortex-M4 cycle model, cycles per output frame of the 1333 available. The
st69 column is the **linked st69 image** (the Zephyr SDK's compiler, run in
CI); st68 never had a block entry point to measure that way, so its column is
its source built locally with arm-none-eabi-gcc 13.2 and the firmware's
flags. The same local build of the st69 source lands within about 15 % of
its image figures either way (filter 54 against 46, distortion 109 against
119), so read the st68 column as that accurate and no better.

| | st68 | st69 |
|---|---:|---:|
| filter | 252 (19 %) | 46 (3.5 %) |
| echo | 218 (16 %) | 65 (4.9 %) |
| distortion | 348 (26 %) | 119 (8.9 %); 199 at the hardest drive |
| T4: gate → stutter | 222 (17 %) | 13 (0.9 %) |
| **distortion + echo** | **415 (31 %)** | **184 (13.8 %)** |
| all four | 587 (44 %) | 242 (18.2 %); 322 with the hardest drive |

`docs/stem-tape-resampler-cursor.md` puts the streamer's read duty at 64 % of
wall time at unity pitch, on a read path the source calls CPU-bound. An extra
31 % on the audio thread does not fit beside that. When the audio thread
takes the streamer's cycles the ring runs dry, and st67's policy then stalls
the transport coherently rather than dropping a stem — which is heard as
gaps (crackle) and as the song taking longer (slow-down).

**This is the likeliest cause of both symptoms and it is not proven.** No
device measurement exists with an effect engaged. The `XPORT` counters
(§8) are what settle it.

### B. The echo had no dry path

It followed the web reference's graph literally, and that graph mutes the
source: engaging the echo *replaced* the stem (or the mix) with its repeats.
Measured: for the first 3/8 beat after the press the output's energy is
0.0000 of the input's; after that the audio is heard a dotted sixteenth late
with nothing playing on time. On one stem against three others, that is a
stem out of time. The transport never moved — but it is something a listener
could fairly call the playback slowing.

### C. The distortion was a level jump and an alias generator

`tanh(15x)` with a fixed 0.84 trim. Measured on a sine: **+17.4 dB** at
−18 dBFS, **+7.1 dB** at −6 dBFS — so a distorted stem met the other three at
the mixer's clamp, and some of what was heard as distortion was the mix
clipping. And for a 5 kHz tone at −6 dBFS its inharmonic (aliased) energy
below 6 kHz sat **23 dB** under the output: tones that are harmonics of
nothing, which is what "static" is.

### D. T4 was a gate

It multiplied the live signal by a 1/16-note square wave: 22,864 of 44,098
frames silenced, nothing captured, nothing repeated.

### The latched-loop report, reverified

Engaging an effect inside a latched loop **already works in st68**, LEDs
included: st68's volume routing serves the overlay before the dispatcher.
The old diagnosis (the loop's resize handling consuming the Volume chord) no
longer describes the source. `tests/test_fx_compose_gate.c` built against
st68 passes that case and fails two others:

* With the overlay open in STEM scope, FUNCTION + Volume is both the FX
  target walk and the only way to resize a latched loop. st68 walked the
  target and **did not resize**.
* PLAY and the four Track buttons share one resistor ladder with PLAY at the
  top, so pressing PLAY reads as every Track button released: a held effect
  **dropped out for as long as PLAY was down** — every time a loop was
  released or started.

## 2. What st69 does

Six commits, each reviewable alone:

| Commit | What |
|---|---|
| `3b5abc9` | docs: st68 recorded as the hardware-confirmed baseline |
| `125343d` | performance: the per-frame path without the dispatch loop, **bit-exact** against st68 over 1,024,000 frames |
| `2f4b2aa` | control: the overlay composes with the loop; one parameter per effect |
| `dbf9bd2` | DSP: swept filter, level-matched saturation, echo under the source, stutter |
| `2ff015c` | performance: the rack runs once per run, not once per frame |
| `bfa9114` | gates, mutations, the cost model in CI, budgets, tag st69 |
| `f13a581`, `9df4a79`, `3f00538` | housekeeping, a CI report line, these figures — no source change, same binary |

### The rack never touches the transport

It is handed samples and hands samples back. It is given a tempo, the pitch,
a mask and four parameters — no head, position, direction, stream or loop
state (the workflow fails if any `st_fx_` call in `main.c` is handed one).
st69 removed the one thing it used to derive from the playhead, the gate's
phase. The stutter repeats audio it captured from its own input; the song
keeps playing underneath, and "returning to the current position" is simply
no longer replacing the input.

### Signal order

`source → Stutter → Filter → Distortion → Echo`. The stutter moved from third
to first: a gate chops whatever reaches it, a stutter has to capture the
source before anything colours it, and the other three then work on the
repeats (closing the filter over a held stutter is measured: −15.6 dB).

### Insertion

Unchanged places: STEM scope before the stem fader and the mix, GLOBAL scope
after the mix and before master volume and the seam. Changed mechanism: the
frame loop parks the samples (`src/st_fx_insert.h`), the rack runs once over
the run, and each frame then goes through the same master-volume and seam
stage, the seam ticked once per frame. In STEM scope the real mixer still
runs on the untouched frame, so when the rack returns a sample unchanged the
output is the mixer's bit for bit, through the clamp. The stem meters now
read the dry stem.

## 3. Controls

Nothing that existed moved.

| Gesture | Meaning |
|---|---|
| Vol− + Vol+ together | open / close the overlay (FUNCTION held at the press: GLOBAL scope) |
| Track 1–4, overlay open | hold = effect on while held: **T1 filter, T2 echo, T3 distortion, T4 stutter** |
| FUNCTION, then Track | latch / unlatch that effect |
| FUNCTION + Vol±, STEM scope | walk the target stem — **unless a loop is running** |
| **Track held + Vol±** | **that effect's parameter** (new) |
| Vol± with no effect held | master volume, overlay open or not |
| Rocker | pitch, always |
| PLAY, PLAY + Vol±, FUNCTION + Vol± in a loop | the loop's, exactly as st68 |

**The one new gesture.** Hold an effect's button and press Volume: a tap is
one step of 21 (0..20), a hold repeats every 120 ms after 450 ms — the
contract's own macro step and timings (`fx-contract-extraction.md` §2, §6).
Every effect whose button is held moves together. It takes over one
combination, an effect held + Volume with FUNCTION up, which used to step
master volume while a finger was on an effect. Parameters survive closing the
overlay and reset to their defaults at power-on. To adjust a latched effect,
hold its button (harmless: releasing clears only the momentary bit).

**Two rules that changed, and what they cost.**

* *While a loop is running, FUNCTION + Volume is the loop's resize, overlay
  open or not.* The FX target cannot be walked while a loop is running;
  choose the stem first, or release the loop.
* *An effect held when PLAY goes down stays held.* The Track rail cannot be
  read under PLAY, so the last known state is kept. Two consequences: an
  effect cannot be **started** while PLAY is held (no decode of that rail
  can do it — latch it, or press it before PLAY), and an effect let go under
  PLAY is released when PLAY lifts.

**LEDs** are unchanged: with the overlay open the Track row flashes the
sounding effects and the side row shows the target (STEM) or all four
(GLOBAL). While the overlay is open the loop chase is not drawn, and with it
closed a latched effect has no light of its own. Both are as in st68 and are
listed in §9.

## 4. The four effects

v = parameter / 20.

### Filter (T1) — default 10

A trapezoidal state-variable lowpass, 12 dB/oct, Q 1.25 (+1.9 dB at the
cutoff). Cutoff `18000 · 100^(−v)` Hz: open at 0, 1.8 kHz at 10, 180 Hz
at 20 — the reference's own sweep law. st68 was one Q14 biquad at 1.8 kHz;
a direct-form biquad cannot be swept to 180 Hz at that precision (its b0
would be 2.2 counts).

The cutoff glides at 12/256 of a position per block, so a held Volume
button is one continuous sweep and a tap arrives in about 0.11 s; inside a
block the coefficients move on every frame.

Measured: within **0.001 dB** of the ideal response at 5 frequencies × 21
positions; a 0→20→0 sweep at the gesture's rate leaves a 110 Hz tone's second
difference at 1.27× a clean sine's; 20 s of full-scale square and Nyquist at
random positions stays inside full scale; no position makes broadband noise
louder (+0.05 dB worst); state is cleared at full release, and a re-pressed
filter matches one never used, bit for bit.

### Echo (T2) — default 10

`out = source + repeats`. The button is the **send**: held, the source feeds
the line; released, it stops feeding and the line **rings out audibly**.

| Parameter | Delay | Feedback |
|---|---|---|
| 0–4 | 3/4 beat | 0.18–0.28 |
| 5–9 | 1/2 beat | 0.31–0.41 |
| 10–14 | 3/8 beat | 0.43–0.53 |
| 15–20 | 1/4 beat | 0.56–0.68 |

First repeat 4.4 dB under the source, each later one times the feedback
(ceiling 0.72, asserted at compile time). The loop is a 6.5 kHz lowpass and a
150 Hz low-cut, so repeats darken and thin. The delay follows the tempo that
is **heard** (song tempo ÷ pitch), is a whole number of frames, and moves by
a 576-frame crossfade. Mono line, 16,384 frames (341 ms): a division that
does not fit is halved — 3/4 beat needs ≥ 132 BPM, 1/2 beat ≥ 88, 3/8 ≥ 66.
**At the reference song's 93.7 BPM positions 0–4 therefore give 3/8 beat**,
the same as 10–14 but with less feedback.

Measured: output equals input exactly for the first delay after a press;
repeats land within 4 frames of the delay and each is 0.38–0.40 of the last
at feedback 0.43; +0.63 dB on steady noise; 30 s of −6 dBFS noise at maximum
feedback never leaves range; after release the tail is heard, then the
output is exactly zero and the rack idle; a click played after release is
not echoed; a later press on silence gives silence.

### Distortion (T3) — default 7

`trim · tanh(drive · x)`, drive `1.5 · 16^v` (×1.5 … ×24, ×3.96 at the
default), then two 8 kHz one-poles. The trim is a table: the static gain that
returns programme noise at −16 dBFS RMS to its own level at that drive.
Nothing follows the signal and nothing pumps. From position 9 the curve is
evaluated at the sample and at the midpoint to the previous one.

Measured: nominal noise leaves within **0.85 dB** of its level at all 21
positions; 12 dB quieter is lifted at most 8.2 dB, 7 dB hotter held at most
7.2 dB; the two sines that gained 17.4 and 7.1 dB in st68 move +1.7 and
−2.7 dB. `f(−x) = −f(x)` exactly (2nd harmonic −145 dB, 3rd −17 dB).
Inharmonic energy below 6 kHz for the 5 kHz tone: **−54 dB** at the default,
−30 dB at the hardest position (st68: −23 dB at its only setting).

Two things to expect: the largest value that can leave the stage is the trim
(0.33 at the default), so it cannot push a stem into the mix clamp; and a hot
full mix in GLOBAL scope comes out quieter — −4.5 dB on the test fixture at
the default.

### Stutter (T4) — default 7

On the press the rack records its own input. For one fragment the listener
hears the live signal, untouched and in stereo; from then on that fragment is
retriggered from its start until release, which crossfades back to the live
signal over 576 frames.

| Parameter | 0–2 | 3–5 | 6–8 | 9–11 | 12–14 | 15–17 | 18–20 |
|---|---|---|---|---|---|---|---|
| Fragment | 1/8 | 1/8T | **1/16** | 1/16T | 1/32 | 1/32T | 1/64 |

Lengths follow the heard tempo. The capture is 8,192 mono frames; a division
that does not fit is halved (1/8 needs ≥ 179 BPM, 1/8T ≥ 119, 1/16 ≥ 89). **At
93.7 BPM positions 0–2 give 1/16 and 3–5 give 1/16T.** A shorter division
chosen mid-hold repeats the start of the same capture from the next
retrigger (the roll that speeds up); it can return to the captured length,
not past it. Each retrigger is a 128-frame crossfade from the audio that
followed the fragment into its start. With no tempo in the song record,
stutter and echo pass their input.

Measured on a source that never repeats itself: the first 7,683 frames are
the input bit for bit; every frame of the next five repeats is the captured
sample at that position (0 of 37,775 wrong) and is not the live input; the
output's period is exactly one fragment; it is never silent; a 100 Hz tone's
largest step across retriggers is 0.0066 against the tone's own 0.0065; a
press released inside the first fragment alters no sample.

**It is mono.** Repeats are (L+R)/2 on both channels, so a stuttered stem or
mix is centred while it repeats, and wide uncorrelated material repeats up to
3 dB quieter. §6 has why.

## 5. Realtime cost

`.github/scripts/stemtape_fx_m4_cost.py` loads the **linked firmware image**
into a Cortex-M4 emulator in CI, calls `st_fx_prepare()` and
`st_fx_process_block()` at their linked addresses and prices what executes
(TRM table 3-1), against a ratchet in `stemtape_fx_m4_budget.json`. The
figures in §1 are the same script on a local build.

Not in those figures: the worst single block (everything pressed at once,
every parameter stepping, a pitch change) models at 542 cycles a frame on the
image, 41 % of the core for that block; a steady parameter sweep adds roughly
50–100; PUT/GET in the render loop is not measured; nor is the rest of the
audio block. `st_fx_prepare()` is 3 cycles a frame at its worst.

**It is a model of the rack's own code, not a measurement on the device, and
it cannot say whether the total fits beside the streamer.**

Storage: the rack reads nothing. No storage call was added to the audio path
and none exists in `st_fx.c` or `st_fx_insert.h`. Its only effect on storage
is the audio-thread time it leaves the streamer.

## 6. RAM, flash, stack

| | st68 | st69 |
|---|---:|---:|
| binary | 121,016 B | 126,128 B (+5,112) |
| RAM used / free | 203,742 / 58,402 | 224,350 / 37,794 (floor 32,768) |
| — rack (`g_stem_fx`) | 32,952 | 49,364 |
| — insertion scratch (`g_stem_fx_ins`) | — | 4,096 |
| `stem_render_run()` frame | 228 | 236 |
| `stem_audio_block()` frame | 332 | 332 |
| `st_fx_process_block()` frame | — | 100 |

From the linked image (CI runs 47434096160 on `bfa9114` and 47435770916 on
`3f00538`, which produce the same bytes). Frames are each function's own
`sub sp` in the image, saved registers not included; all three sit on the
3072-byte audio stack, the rack's only while an effect is running.

The `fx` category cap goes 36,864 → 53,760, with the reason recorded in the
budget file. A stereo stutter capture of the same length is another 16,384 B
and takes free RAM 11,258 B below the floor; a stereo capture that fits
cannot hold a 1/16 note below 181 BPM. `stemtape_fx_budget.py` prints the
arithmetic.

## 7. Verification

| Gate | Real production code | Result |
|---|---|---|
| `tests/test_fx_gate.c` | `st_fx.c` | 20 cases, 88 checks |
| `tests/test_fx_wiring_gate.c` | `st_fx.c`, `st_fx_insert.h`, mixer, decoder, real fixture audio | 58 checks |
| `tests/test_fx_compose_gate.c` | `st_fx_ctl.c`, `st_ctl.c`, `st_loop.c`, `st_ladder.c` ×2, `st_vol_route.h`, `st_led_mvp.c` | 9 cases, 74 checks |
| `tests/test_fx_ctl.c` | `st_fx_ctl.c` | 22 cases, 97 checks |
| wiring check §K | `main.c` text | 3 properties, 9 hand mutations red |

Mutations: rack and insertion **29/29** red
(`stemtape_player_fx_mutations.py`), composition **12/12** red
(`stemtape_player_fx_compose_mutations.py`). Several re-introduce exactly
what st68 did: no dry path, the echo cut on release, a trim that ignores the
drive, the target walk ignoring the loop, PLAY read as a release.

Every transport, playback and safety gate from st68 is retained and
unchanged.

**What is modelled, not real:** the ADC rails in the composition gate; the
call *order* of `main.c` in the composition and wiring gates (held to
`main.c` by the wiring check); the cycle model.

**FX with pitch, loops and reverse.** The rack cannot see any of them, so
those combinations are not separate code paths: a pitched, looped or reversed
stem is just different samples arriving. What is checked is what does
interact — lengths against 7 pitches × 8 tempi, a pitch change moving the
echo tap by crossfade, a block split into runs (which is what a sector
boundary or a loop wrap does to it), and the control composition. **No host
test renders FX through the transport gate's storage model**; residency
misses with an effect running are covered only by the argument that a stalled
block does not call the rack at all (it is called per rendered run).

## 8. Hardware procedure

Listen with nothing on the serial side; attach afterwards and read the
`XPORT` lines once; power-cycle between groups. Reference song, STEM scope
unless stated.

**A. Does it still overload?** (the question §1A cannot answer)
1. Play at unity, overlay open. Hold T3 (distortion) 20 s. Then T2 (echo)
   20 s. Then both. Then latch all four for 30 s.
2. Repeat 1 at +2 semitones, where st65's per-lane resampler crackled: the
   pitch at which the audio thread has least to spare.
3. Read `XPORT`: `over=0`, `stall` and `sil` no higher than a run with no
   effect, `ausmx` under 5333. **If `over` or `stall` climb with an effect on,
   the rack still costs too much and the sound checks below are not yet
   meaningful.**

**B. Each effect, alone.** Tempo and stem sync must not move in any of them.
4. Filter: hold T1; hold Vol+ through the whole range and Vol− back. One
   smooth sweep, no steps, no clicks, no level jump.
5. Echo: tap T2 on a snare. The hit must be heard on time, with repeats after
   it that fade. Hold T2 through a phrase, release: the tail rings out. T2 +
   Vol± changes the feedback (and the time, in four steps).
6. Distortion: hold T3. Same loudness, more grit; T3 + Vol+ to the top is
   fuzz, not static; nothing clips. Repeat on the vocal and on the drums.
7. Stutter: press T4 on a beat and hold. The first 1/16 plays as normal, then
   repeats. T4 + Vol+ while held: 1/32, then 1/64. Release: the song is where
   it would have been. Listen for a click per repeat (there should be none).

**C. Composition.**
8. Latch a loop. Open the overlay; hold each effect in turn: it sounds, its
   light flashes, the loop keeps looping.
9. With an effect held, FUNCTION + Vol− and Vol+ (tap and hold): the loop
   resizes once per press; the volume and the target do not move.
10. With an effect held, press PLAY to release the loop: the effect does not
    drop out. Release the effect.
11. No loop: FUNCTION + Vol± walks the target. Volume alone is master volume.
12. Reverse a stem; put each effect on it. Then pitch ±, loop, reverse and an
    effect together.
13. GLOBAL scope (FUNCTION + the chord): each effect on the whole mix.

**D. Regression.** st68's 24 tests.

## 9. Not changed, and open

*(st70 note: the LED items and the target walk below are addressed in
`docs/stem-tape-composition.md`. The list is kept as st69 shipped it.)*

* **LEDs.** The loop chase is not drawn while the overlay is open, and a
  latched effect has no indication once the overlay is closed. There is no
  display of a parameter's position. All three are st68 behaviour; none was
  changed blind.
* **The target cannot be walked during a loop** (§3). The alternative —
  target walk wins, loop not resizable with the overlay open — is a one-line
  change in `target_service()` if that is the wrong way round.
* **Mono stutter and mono echo repeats** (§4, §6).
* **Echo and stutter divisions fold at slow tempi** (§4): at 93.7 BPM two
  echo zones and two stutter zones coincide.
* **Distortion on a hot mix is quieter** (§4).
* **An effect cannot be started while PLAY is held** (§3): physical.
* **The parameter gesture is new** and has not been felt on the device.
* **Overload is not proven fixed.** The model says the rack costs under half
  what it did; only §8A says whether that is enough.

## 10. st69 hardware result — a validated FX DSP checkpoint

**st69 (`3f00538`, 126,128 bytes, SHA-256
`f8b51ff42864883196eca1bed91df8334447daf5da3fdf956fd62a6c4cb7b7cd`) passed
hardware testing for FX performance and sound. It is a recoverable,
hardware-validated FX DSP checkpoint. It is NOT composition-validated.**

Confirmed on the device:

* Performance — distortion for 20 s, echo for 20 s, both together, all four
  together, and all four at +2 semitones: no crackle, no slow-down, no
  disappearing stem. §1A's overload question is answered: the rack fits.
* Filter — a smooth audible sweep over the full range; clean engage and
  release.
* Echo — the source stays audible; repeats are musical and in time; the
  parameter works; the tail fades naturally after release.
* Distortion — intentional distortion, not static; expressive drive; no
  excessive level change; stable at maximum drive.
* Stutter — repeats real fragments; the subdivisions work; clean; release
  returns to the current position. Mono capture is acceptable.
* Transport regression — ordinary playback in sync, full-range pitch,
  pitched loops, loop release keeping the position, power controls.

Found on the device, and the subject of st70 (`docs/stem-tape-composition.md`):

* FX could not be engaged in ordinary playback without first latching a
  loop.
* A reverse double-press in FX mode made the LED above the button flash and
  did not reverse the stem.
* The loop animation disappears in FX mode; the LEDs show one mode at a
  time.

Recoverable checkpoints: st69 `3f00538` (FX DSP, hardware-validated), st68
`a4901aa` (transport, hardware-confirmed 24/24), st67 `b221d61`.
