# Stem Tape st75 — programmed scratch articulation

Three targeted changes on top of st74 (`f950cd4`, the hardware-validated
non-scratch checkpoint; its hardware result is recorded in
`stem-tape-scratch-st74.md` §21):

1. the scratch is a **programmed stroke with a crossfader cut**, not a speed;
2. the **forward scrub** steps in from a slow drag, as st73's did;
3. **leaving FX mode** flashes all eight LEDs twice, as entering it does.

Everything else is st74's. **I have not heard this build.** What follows is
what the code does and what the host model measured; whether it sounds like
a record being scratched is decided on the device.

---

## 1. Why the model changed

st72, st73 and st74 each made the rocker a speed control — the song's own
speed, a thrown and decaying speed, one steady speed — and each passed its
gates and failed by ear. st74's verdict was exact: *"the track moving
backward and forward faster"*. The rocker has three states; a DJ's hand has
a continuous one, and a fader. A speed chosen by a three-state switch is
playback at another speed whatever the number is.

So the firmware now plays the hand. The rocker says **when** and **which
way**; the movement of the record and the cut are written down.

## 2. What a press does

| | |
|---|---|
| **Press** (any length) | one **flick**: a fixed 2040 frames of the song (42.5 ms of tape) in 8 audio blocks (43 ms), at 1.2×, 2.0×, 1.7×, 1.3×, 0.9×, 0.5×, 0.25×, 0.12× of nominal speed |
| **The cut** | the fader is open from the first block and shut across the sixth, while the record is still doing half speed. One block is a 5.3 ms ramp: no click, no tail |
| **Rocker up** | the flick still runs to its end. Every press is therefore the same piece of tape, the same shape |
| **Press the other way** | the same flick backward — over the same 2040 frames. Forward, back, forward, back is one fragment of the song thrown under the needle each way |
| **At rest** (FUNCTION held, rocker up) | the record is exactly still and the **fader is shut** |
| **Held 181 ms** | the fader opens and the record **drags** at 0.75× — "whik … errr" |
| **Held 750 ms** | **scrub** at 1.5×. Forward it steps in from the drag in one block (st73's response); backward it climbs at st74's rate, which was accepted (128 ms from the drag) |
| **FUNCTION up** | fader open, the song's own rate within three blocks, from wherever the record was left. Nothing seeks |

Nothing is synthesised and nothing is layered: what is heard is the four
stems' own frames passing the one shared position, faster, slower,
backwards — and cut. The speeds are absolute, not multiples of the pitch.

**What is scratched is what is under the hand.** The fragment is the 42.5 ms
of the song at the moment the rocker first goes down, as a DJ scratches the
sound the needle is on. Come down on a vocal onset or a drum hit and that is
the sound; come down on a gap and the scratch is silent. (The renderer's
first vocal take did exactly that, in st74 and st75 alike.)

Every number above is a tuning constant in `st_scratch.h`
(`ST_SCR_FLICK_FRAMES`, `st_scr_flick_frames[]`, `st_scr_flick_gain[]`,
`ST_SCR_DRAG_AFTER_BLOCKS`, `ST_SCR_DRAG_Q16`) and the first thing to
change by ear.

## 3. Where 2× comes from

Four stems cannot be **read** at 2× (st73 tried). A flick never reads. Its
fragment is two pairs of sectors long and the six-sector ring holds three,
so for a flick and the rest after it the ring is **anchored**: it stops
following the head and sits over the fragment — the stroke and its return
(`st_xport_scratch_anchor()`). Alternating strokes then cost **no reads at
all** (st74: four per turn at best).

A flick whose fragment is not yet in memory **waits**, still and silent,
until it is — at most 12 blocks (64 ms), after which it is thrown anyway
and the storage governor shapes it. In the host model:

| | waits | |
|---|---|---|
| alternating strokes | none | 100 of 100 thrown at once, 0 reads |
| first **forward** press of a session | mean 1.6 blocks (9 ms), longest 3 | playback keeps tape ahead |
| first **backward** press of a session | mean 5.0 blocks (27 ms), longest 7 | two pairs behind the head have to be fetched |
| a second stroke the **same** way, or the stroke after a drag | 2–6 blocks | the ring was keeping the return |

These are the gates' storage model, not the device. `STSCR3 flk=a,b
wait=c,d` after a session says what really happened: strokes thrown, how
many without their whole fragment, blocks waited, longest wait.

The fader is not a new gain stage. It is folded into the master gain the
output stage already ramps across each block (`st_scr_fader_fold()`); with
no hand on the record that code is not entered and the block is bit for bit
what it was.

## 4. Forward scrub

st73 and st74 differ, going forward, in two ways: st73 reached the scrub
from a 0.75× drag in one block where st74 climbed gently from 1.19×; and
st73 fed the scrub in three-sector reads where st74 used leaning pairs.
st74's **backward** scrub — the same pairs at the same speed — was reported
clean, so the feeding is not what was heard. The **response** is restored
(0.75× drag, then 1.5× at once); the feeding stays st74's, which is also
what carried every loop length. Kept: the 750 ms threshold, 1.5×, the
backward climb, loop traversal, the scratch-to-scrub transition.

In the model the forward step costs two or three blocks at 1.46–1.47×
while the ring goes from centred to leaning, then holds 1.500×.

## 5. FX exit

Closing FX mode raises a one-pass `exit_ack`; the existing acknowledgement
draws it — all eight LEDs, two flashes, 280 ms — whatever the target was.
The overlay is already shut on that pass, so the frame under the flash and
after it is ordinary playback's. No target, latch or scope changes. Nothing
else about FX or the lights was touched.

## 6. What is not changed

Transport, pitch, loop, independent reverse, FX rack and targeting, effect
lights, power handling, the gesture and its 2-pass settle, the governor,
the turn. No ADC read, thread, buffer or allocation was added. Independent
stem scratch is not implemented.

One storage fix rides along: a hand that came down on the upper sector of a
pair whose lower sector was not in memory left that sector unfetched until
the record moved into it (harmless in st74, where the record always moved;
a stroke that waits stands still). It is now requested by name.

## 7. Known limits

- **The fragment is 42.5 ms.** That is what the ring holds on one side of
  the head. A real baby scratch moves 100 ms of record or more. A longer
  fragment needs audio held in RAM outside the ring — not attempted here.
- **Peak speed is 2×**, the resampler's limit.
- **The fader is after the FX rack**, so a cut also cuts an echo or reverb
  tail. A DJ's crossfader sits before the effects.
- **A reversed stem** keeps its own direction under the hand, as before; it
  does not come back over the fragment, so its tape is fetched per stroke.
- First-stroke latency above, on top of the 8–16 ms gesture settle and the
  device's output queue.

## 8. Verification

CI run 47569776055 on `d1cfebc`: four jobs green, 86 steps in the firmware
job, first run.

| | |
|---|---|
| Scratch gate | 20 cases, 7,867 checks — the engine, the response by press length, retrace, tape in hand, storage and the scrub's entry rewritten for this behaviour |
| FX composition gate | 20 cases, 547 checks — one case added: leaving FX mode with a stem as the target |
| Every other gate | unchanged and passing (49 host build-and-run commands in all) |
| Mutations | 276 across 14 suites, all red: scratch 70 (17 rewritten for the new engine, 10 added), FX composition 36 (2 added), LED 38, FX rack 29, transport 25, loop resize 12, song end 12, reverse resync 11, resampler cursor 11, resample lock 8, volume route 7, loop pitch 6, reverse composition 6, reverse start 5 |
| Static checks | wiring (new: the fader fold, the anchor, the exit acknowledgement), declaration order, link closure, RAM ownership, power liveness |

In the first full mutation run two mutants survived and both were real:
the old "engage from rest" mutant is equivalent in this engine and was
replaced, and a runway that did not know a loop is a ring went unnoticed
until the gate counted laps in the shortest loop (91 against the mutant's
78).

All of it is production code against a **modelled** streamer and tape, and
none of it can hear. The renders (`audit/scratch-render/` in the CI
artifact, and the zip sent with this build) are for that.

## 9. Hardware test (focused)

Play a stem song. Vocal or drums soloed makes the stroke easiest to judge.
**Bring the rocker down ON a sound** — a sung word, a snare — because that
42 ms is what every stroke of the session then plays (§2).

**A. Scratch articulation** — FUNCTION held throughout

1. Tap rocker forward once. *One short sharp event, then silence?*
2. Tap backward once. *The same sound reversed?*
3. Alternate forward/back at a steady pace, ~4 a second. *"Wicka-wicka"?
   The same piece of audio each time? Even from stroke to stroke?*
4. Alternate as fast as you can. *Still distinct strokes?*
5. Tap forward twice with a gap. *Second stroke: a different piece of
   tape, possibly a hair late.*
6. Rest 2 s with FUNCTION held. *Silence, no hum, no creep.*
7. Hold forward ~½ s. *Flick, gap, then a slow drag ("whik … errr")?*
8. Release FUNCTION. *Song resumes at once from where the record was, no
   click?*
9. First stroke of a session, forward and backward. *Is the delay before
   the first backward stroke noticeable?*
10. Score the scratch 0–10 against a vinyl baby scratch. Say what is wrong
    in a word if you can: too short / too clicky / too high / too quiet /
    too gappy / late.

**B. Scrub**

11. Hold forward past 750 ms. *Drag, then a clear step up to the scrub —
    as st73's felt?*
12. Hold backward past 750 ms. *Clean, as st74's.*
13. In a latched loop (try ½-beat and one bar), hold each way for several
    laps. *Every beat, in order, no stuck spot.*
14. Release from a scrub. *Correct position, no jump.*

**C. FX exit**

15. Enter FX mode. *All eight flash twice (unchanged).*
16. Name a stem as target, then leave FX mode. *All eight flash twice,
    then the ordinary playback lights immediately.*
17. Leave with an effect latched. *Same flash; the effect keeps sounding.*

**D. Regression** — one pass each: play/pause, pitch rocker, loop latch and
resize, stem reverse, each effect momentary and latched, volume, FUNCTION
alone for 5 s (power off), the end of a song.

Afterwards, if a serial cable is to hand, the `STSCR`, `STSCR2`, `STSCR3`
and `STFX2` lines.

---

## 10. Build identity

| | |
|---|---|
| Build tag | `st75` (boot banner `STEMTAPE BUILD st75`) |
| Commit | `d1cfebceedcecf217a62fc02366f47b69218f31a` |
| Binary | 139,928 B (st74: 137,676) |
| SHA-256 | `9d7a5a163aa646326e698c5bdf49a8db11a3621c4d7e2639a13ba7636a276fe2` |
| RAM | 224,862 B used, 37,282 B free — 4,514 B above the 32,768 B floor (st74: 224,734 used; +128 B) |
| Stack frames | `stem_audio_block` 396 B, `stem_render_run` 228 B, `st_fx_process_block` 100 B — all unchanged from st74 |
| FX cost (model) | all four 242.2, worst block 541.8 — unchanged |
| CI | run 47569776055 — four jobs green |

| Commit | |
|---|---|
| `8289827` | docs: the st74 hardware result |
| `0bccf22` | the programmed stroke, the anchored ring, the forward scrub's entry, gate, renderer, mutations |
| `d1cfebc` | the FX exit acknowledgement — **the st75 image** |

## 11. Recoverable checkpoints

| Build | Commit | |
|---|---|---|
| st71 | `d034401` | hardware-validated baseline, 50/50 |
| st72 | `ec50d57` | master scratch — partial, 61/64 |
| st73 | `7db38e3` | partial, 36/54, scratch 2/10 |
| st74 | `f950cd4` | **hardware-validated non-scratch checkpoint**, 37/47, scratch 0/10 |
| st75 | `d1cfebc` | awaiting hardware |

None of the earlier binaries or tags was touched.
