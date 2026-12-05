# Stem Tape st74 — the record under the hand, the FX target, the lights

st73 came back from the device at 36/54 with the scratch itself at 2/10
(`stem-tape-scratch-st73.md` §15). Both directions were audible and nothing
was unsafe, but what was audible was "a horn or a turbo engine". st74 is the
answer to that, to the forward scrub that slowed the song down first, to the
loop that seemed to move one LED at a time, to an FX target that answered
only after the buttons were let go, and to lights that went dark when FX mode
opened.

**Nothing in this document has been run on the device, and nobody has
listened to anything in it.** I cannot hear audio. Where a rendered WAV is
cited, what is cited is the file and the numbers taken from its trace — never
how it sounds. Every claim is marked:

| Mark | Meaning |
|---|---|
| **[source]** | Read directly off the production source; a CI wiring check pins the text. |
| **[host]** | Demonstrated by a host gate that links the production code unchanged. |
| **[render]** | A number from the offline renderer's per-block trace: production gesture, control pass, transport, stream, ring and resampler cursor, with a *modelled* streamer. Not a measurement of the device and not a judgement of the sound. |
| **[model]** | A figure from the gates' modelled storage, or arithmetic on constants measured in earlier rounds. |
| **[hardware]** | Not known until the device says so. |
| **[ear]** | Yours to judge. I have no evidence of any kind. |

Master scratch is **not** declared complete. It is complete when it sounds
and feels like a record on the device, and that is an **[ear]** claim.

---

## 1. What changed, in one table

| | st73 | st74 |
|---|---|---|
| A direction held | a stroke: thrown to 2.0×, running down to 0.75× — a pitch contour on every press | **one steady speed** for as long as it is held: the song's own rate × 19/16 (1.1875× at pitch 0) |
| Start, stop | 2–4 blocks | **1 block** (5.3 ms) |
| Turn | 3–4 blocks | **2 blocks**, through exactly zero |
| Forward hold before the scrub | dips to 0.55× — slower than the song | never under the stroke's speed; never under the song's |
| The rocker's debounce | the rail's shared 3 passes | the gesture's own **2 passes** (the shared one is unchanged for everything else) |
| Kept in memory under the hand | the batch being played and one neighbour (triples), on the side last travelled | **pairs, centred on the head**: the pair under it, the pair below, the pair above |
| Scrub | 750 ms, 1.5× | unchanged: 750 ms, 1.5× — the ring leans the scrub's way |
| FX mode opens on | the stem it was left on (or the master with FUNCTION) | **the master** (unless an effect is latched on a stem — §11) |
| FUNCTION + Track hold | committed on **release** | committed **at 600 ms, button still down**, once per hold |
| The stem that is already the target, held again | re-acknowledged | **back to the master** |
| Acknowledgement | one Track LED | one Track LED for a stem; **all eight LEDs** for the master and for entering FX mode |
| LEDs with FX mode open, nothing engaged | Track row dark, side row = the target | **exactly the frame with FX mode shut**: meters, chase, beat, loop marker |
| Effect lights | drawn from the telemetry word current when the lights looked | from the **highest** level since they last looked; filter = level + transients + cutoff position; distortion read from its **input** |
| Diagnostics | STSCR, STSCR2, XPORT | + **STSCR3** (gesture timing, command→render, loop laps), **STFX2** (target commits, acknowledgement timing) |

---

## 2. What a scratch is, and what the rocker can say

### The reference I could not read

You asked for real turntable scratching to be investigated from credible
references before any redesign. The reference I identified is K. F. Hansen,
"The Basics of Scratching", *Journal of New Music Research* 31(4), 2002. **I
could not retrieve it**: its host is outside this session's allowed network
domains, and I did not guess at its contents. The second reference, the
Mixxx project's own write-up of its scratching resampler
(mixxx.org, GSoC 2025 report), I read in the previous round: Mixxx moves one
position by a rate that ramps toward the control's velocity and interpolates
linearly while scratching. That is this firmware's architecture — one
authoritative position, a signed velocity, fractional tracking — and it says
nothing about what a *rocker* should command.

So what follows in this section is ordinary, uncontroversial description of
the technique, from general knowledge and **not** from a measurement or a
citation I can stand behind line by line:

* A **baby scratch** is the record moved forward and then back over the same
  piece of audio with the fader open throughout. There are two sounds per
  cycle — the sample, then the sample reversed — and a moment of silence at
  each turning point, where the record is not moving.
* **The pitch is the speed of the hand.** Nothing else changes it. A stroke at
  a steady speed is the sample at a steady pitch; a stroke that accelerates
  glides up. The glide is something the DJ *does*.
* The articulation — "wicka-wicka", "whik-errr" — is **timing and length**:
  how long each stroke is, how sharply it starts and stops, how unequal the
  forward and the back are.

### What that means for a rocker

A hand on a record has a continuous speed. The rocker has three states:
forward, rest, backward. It cannot say *how fast*. Everything follows from
taking that seriously instead of hiding it:

> **A direction held is the record moving that way at one steady speed. The
> only changes of speed are the ones the hand makes — the start, the stop,
> the turn.**

Anything else the firmware does to the speed while a direction is simply held
is a sound the performer did not make. st73 did exactly that (§3).

### The limitation, stated plainly

**A rocker cannot express a variable hand speed, so st74 cannot produce the
pitch gestures a DJ makes by varying it** — a tear, a slow drag that glides
down, a stroke that whips. It can produce equal and unequal strokes over the
same audio, sharp starts and stops, the silence at the turn, rhythm, and a
sustained scrub. Whether that reads as "a record" or as "forward and reverse
playback at a fixed speed" is the question the device has to answer, and it
is the reason I cannot promise you the result: the second description is
*also* accurate of what a steady-speed baby scratch physically is.

If it does not read as a record, the options are not more firmware envelope
— that is st73 — but a control that can express speed (the faders, §16), or
a second speed on a second gesture. I have not added either.

---

## 3. The horn — diagnosis

### Confirmed **[source] [render]**

**The st73 stroke was a pitch contour the firmware played on every press.**
`st_scr_xport_block()` set a per-stroke speed to 2.0× on every new press and
then, with the rocker simply held, gave up an eighth of the excess over
0.75× every block (half-life 28 ms). The record's speed therefore fell from
2.0× toward 0.75× inside every stroke — a downward pitch slide of about an
octave and a half, the same slide, every time, whatever the hand did.

The render of st73's own source through st73's own debounce and ring, over
the baby-scratch gestures (16 strokes of 90 ms):

| | st73 | st74 |
|---|---|---|
| Pitch slide inside a 90 ms stroke, rocker held | **19.2 semitones** | 1.1 |
| Inside a stroke of 200 ms or more | **21.1 semitones** | 0.0 |
| Blocks in which storage also changed the speed | 344 of 1,122 | 12 of 1,056 |

A pitch that sweeps down an octave and a half in 90 ms, sixteen times in a
row, identically, is a siren. That is the "horn", the "turbo engine", the
"predetermined sound envelope", and the reason alternation "did not sound
like vinyl" and stroke lengths "gave no expressive variation": the envelope
was the loudest thing in every stroke and it did not depend on the stroke.

It also explains two other reports, from the same trace:

* **"Forward scrubbing initially slows the song down."** A held forward press
  ran down toward 0.75× before the scrub took over at 750 ms. Measured: it
  reached **0.55×** (the governor took a further bite at the pair it was
  waiting for) — just over half the song's speed, for most of a second.
* **"Not responsive enough."** The rail's shared three-pass debounce, then a
  slew of 1× per block from a standing start: rocker to the first block
  moving the right way was 4 blocks (21 ms) in the gate, 27 ms in the render.

### What I ruled out

You asked for the whole path to be examined, and not to assume that more or
less peak speed, or a smoother curve, was the answer. Stage by stage:

| Stage | Finding |
|---|---|
| Rail decode, debounce | Correct, both directions (st73's STSCR2 chain; the gate's rail-sweep case). Late by one pass more than it needs to be — fixed, §6. |
| Command word, audio thread pickup | Correct; at most one block. |
| **Velocity** | **The contour.** This is the defect. |
| Direction change, cursor turn | Position continuous through every turn **[host]**: `st_xport_turn()` re-spells the cursor; a turn is a corner in the waveform, never a step. |
| Interpolation | Linear, shared by all four stems under the hand **[host]**. Not the horn: the same interpolator plays the pitch rocker's range without complaint. |
| Sector joins above 1× | One whole source frame of *travel* can be dropped at a join (§8.4). 0.2 % of distance at worst; no step in the waveform. Not the horn. |
| Governor | Took part in 31 % of st73's stroke blocks, because a stroke at 2× outruns a ring of six sectors at once. It made equal presses unequal. A contributor, not the cause. |
| Loop, reverse, FX | Not involved: the report is from ordinary playback with no effect on. |

A smoother curve would have been a smoother siren. A higher peak, a higher
one. The curve was the problem.

---

## 4. The models, rendered

### The procedure **[render]**

`tests/scratch_render.c` is an offline tool — not a gate, not firmware, no
runtime buffer, no feature. It includes the same rig the scratch gate runs
(`test_reverse_compose_gate.c` → `test_transport_gate.c`), with two hooks:
the tape is real PCM instead of the gates' ramp, and every rendered output
frame is written to a WAV. So the audio comes out of the production
`st_scratch.h` (rail → settle → command, and the audio thread's velocity),
`st_ctl_pass.h` at the firmware's control cadence, `st_transport.h`,
`st_stem_stream.c`, `st_stem_bufmbox.c`, `st_planar.c` and `st_rs_cursor.h`
— the interpolation that is heard. **The actual control debounce and the
actual command timing are in the path**: gestures are applied to the rail
readings, not to the command.

Not in it: the streamer is the gates' model (the real producer calls, a read
cost per fill); the mixer, the FX rack, the DAC and the analogue path are
absent — what is written is the four stems summed; and `stem_audio_block()`
is the gates' transcription of it, pinned by the wiring check.

**Source audio.** The repository holds no audio and none may be borrowed, so
the tool synthesises its own: a formant-synthesised vocal-like phrase, a drum
break, a bass line and FM chord stabs at 96 BPM. It is original and
transient-rich, and it is **not** a recording of a voice or of a record —
which matters, because "does it sound like a scratched vocal" is best judged
on a vocal. Real stems can be given instead:
`--stems vox.wav drums.wav bass.wav inst.wav` (48 kHz, 16-bit).

**Gestures** (one fixed 16.5 s script, the same for every model): FUNCTION
alone; a single short stroke each way (60 ms); an equal pair (100/100);
eight baby scratches (90/90); twelve rapid alternations (50/50); unequal
strokes (60/140 and 140/60); short-short-long; a 600 ms stationary hold; each
direction held 1.6 s into the scrub; release into playback.

**Rendered for** the four-stem mix, the vocal-like stem alone and the drums
alone — 24 WAVs, each with a per-block trace (rocker, command, scrub,
commanded and effective velocity, position, runway, governed, stalled, reads)
and the gesture timestamps.

### The seven responses

| | |
|---|---|
| `playback` | no hand at all |
| `st73` | last round's stroke, re-created from the st73 source (`7db38e3`) and built with st73's debounce and st73's ring. Not the st73 binary. |
| `st74` | the firmware's own `st_scr_xport_block()`, unmodified |
| `a100`, `a125`, `a150` | **Model A, direct signed velocity**, at a fixed 1.00×, 1.25×, 1.50× |
| `b` | **Model B, directional force**: the speed builds at 0.2× a block toward 1.5× while a direction is held and falls at the same rate when it is not |
| `c` | **Model C, gesture-duration**: each stroke's speed is set, when it begins, so that at the length of the *previous* stroke it would cover the same 5,760 frames; held steady for the stroke; 0.75×–1.5× |

### What the traces say **[render]**

| Model | Rocker → first rendered block at speed (ms) | Still moving after release (ms) | Baby-scratch speed | Pitch slide inside a 90 ms stroke (semitones) | Inside a 200+ ms stroke | Equal strokes differ by | 16 strokes leave the record (frames) |
|---|---|---|---|---|---|---|---|
| `playback` | — | — | — | — | — | — | — |
| `st73` | 27 | 17 | 1.82× | 19.2 | 21.1 | 5.8% | +894 |
| `st74` | 20 | 5 | 1.19× | 1.1 | 0.0 | 4.4% | -454 |
| `a100` | 20 | 5 | 1.00× | 0.0 | 0.0 | 4.7% | -256 |
| `a125` | 20 | 5 | 1.25× | 3.6 | 0.4 | 4.4% | -1400 |
| `a150` | 19 | 5 | 1.50× | 8.5 | 6.3 | 4.6% | -1020 |
| `b` | 40 | 34 | 1.50× | 27.6 | 27.2 | 17.4% | +2809 |
| `c` | 18 | 5 | 1.32× | 4.0 | 1.0 | 7.9% | -1142 |

| Model | Forward / backward travel of a 90 ms stroke (frames) | Forward hold: slowest block | Reaches 1.5× (ms) | Storage lowered the speed: stroke blocks | …in the 710 ms forward hold | Stalled blocks |
|---|---|---|---|---|---|---|
| `playback` | — | 1.00× | — | — | — | 0 |
| `st73` | 5032 / 4920 | 0.55× | 23 | 344 of 1122 | 2 of 133 | 0 |
| `st74` | 4801 / 4857 | 1.19× | 807 | 12 of 1056 | 0 of 133 | 0 |
| `a100` | 4064 / 4096 | 1.00× | 839 | 0 of 1056 | 0 of 133 | 0 |
| `a125` | 4970 / 5145 | 0.79× | 781 | 40 of 1058 | 9 of 133 | 0 |
| `a150` | 5634 / 5761 | 1.38× | 7 | 251 of 1075 | 17 of 133 | 0 |
| `b` | 3964 / 3613 | 1.20× | 50 | 167 of 1168 | 19 of 133 | 56 |
| `c` | 5262 / 5405 | 0.75× | 882 | 153 of 1083 | 0 of 133 | 0 |

The first column stops at the renderer's output: on the device the I2S queue
is after it (§6). "Storage lowered the speed" counts blocks in which the
governor made the block slower than the hand asked. The comparison models
share the firmware's engage, release, rest and scrub climb, so `a100`,
`a125` and `a150` differ from `st74` in the stroke's speed and in nothing
else.

Reading it:

* **Model B** is the closest thing here to "a hand with inertia", and it is
  the worst on every number: the speed is still building when a short stroke
  ends, so strokes are slow to speak (40 ms), carry on for 34 ms after the
  rocker is let go, slide 27 semitones, differ from one another by 17 %, and
  it is the only model that stalls. It is st73's contour arrived at from the
  other side. Rejected.
* **Model C** makes equal-*looking* gestures cover equal tape, which is the
  retrace property you described — but a speed chosen from the last stroke's
  length is the firmware remembering something about an earlier press, and it
  makes a short stroke after a long one slow and a long one after a short one
  fast. 7.9 % variation against 4.4 %, and storage intervenes in 14 % of its
  blocks. Rejected; its retrace property is delivered by Model A for free
  (equal presses at one speed *are* equal distances).
* **Model A** is the statement in §2. The remaining question is only the
  speed, and that is where storage decides (§8): at 1.00× nothing ever
  intervenes but a forward stroke is ordinary playback; at 1.50× storage
  changes the speed in a quarter of all blocks; at 1.25× in 4 %, including
  one block in every thirteen of a held stroke.
* **st74** is Model A at the song's own rate × 19/16.

I did not choose on the shape of a graph, and zero stalls was not the
criterion (five of the seven have none). The criterion was: *with the rocker
held, does anything about the speed change that the hand did not change?*
For st74 the answer in the trace is 12 blocks of 1,056, none of them in a
held stroke.

**What I have not done is listen.** `a125` and `a150` are in the package
precisely so that you can: if a faster stroke with the governor audibly
taking part sounds more like a record than a clean slower one, that is a
one-line change (§5) and the trace cannot tell either of us.

---

## 5. The response **[source] [host]**

Everything is in `st_scratch.h`.

| | | |
|---|---|---|
| `ST_SCR_SPEED_NUM / DEN` | 19 / 16 | a held direction: the song's rate × 1.1875 |
| `ST_SCR_SUSTAIN_Q16` | 1.5× | the scrub, absolute |
| `ST_SCR_SCRUB_HOLD_MS` | 750 | one direction held this long is a scrub |
| `ST_SCR_SCRUB_SLEW_Q16` | 1/32× a block | the climb from stroke to scrub: about 55 ms |
| `ST_SCR_SETTLE` | 2 passes | agreeing raw rail readings before a direction is taken |
| slew | the stroke's speed a block | rest ↔ moving in 1 block; a turn in 2 |

* **FUNCTION alone alters nothing** — the tape, the fraction and the storage
  are bit for bit what they are without it.
* **Engage** starts the velocity from whatever the transport was doing. No
  seek, no restart, at the exact audible position.
* **A direction** is ± the stroke's speed, steadily.
* **Rest** is exactly zero: the record does not creep and where it stands is
  where it resumes from.
* **Release** heads back to the song's own rate and lets go the block it gets
  there: at most 3 blocks, from the manipulated position, pitch as it was.
* **The target is a function of this block's command and nothing else.**
  There is no per-stroke state left to bend it. The gate holds this over
  20,000 random blocks: the same command always heads for the same speed.

### Why a ratio and not a number

The stroke has to be clear of the song's speed at *every* pitch, or pressing
forward does nothing audible (st72's defect) — and a fixed number can only be
clear of the top of the pitch range (1.155×) by being far from the bottom of
it. As a ratio it is the same interval above the song, just under a minor
third, wherever the pitch is; and at pitch 0 it is the speed the storage
under the hand can feed without touching it (§8).

### Nothing is synthesised

No oscillator, no noise, no sample, no grain, no second stream, no parallel
voice, no delay line, no hidden timeline, no repositioning. The only thing
that happens is that the one position all four stems share moves at a signed
rate. If that does not sound like a record, nothing has been added to
disguise it.

---

## 6. Latency — every term

From the rocker's contact to sound:

| Term | st73 | st74 | |
|---|---|---|---|
| Wait for the next control pass | 0–8 ms | 0–8 ms | the main loop's cadence; not touched |
| Settle | 3 passes: 16–24 ms | **2 passes: 8–16 ms** | the gesture's own, on the readings the pass already has. **No ADC conversion added** (still 10 `ladder_read()` sites; the wiring check counts them) |
| Command → the audio thread | 0–5.3 ms | 0–5.3 ms | one atomic word, read once per block |
| Standing start → full speed | 2–4 blocks | **1 block** | |
| **Rendered block → the DAC** | **≈ 27–32 ms** | **≈ 27–32 ms** | the I2S transmit queue — see below |

**[host]** rocker down → the first block under the hand: **2 blocks (10 ms)**
at every pitch (st73: 4 blocks). **[render]** rocker → first rendered block
at the stroke's speed, averaged over all strokes: **20 ms** (st73: 27 ms).

### The term I did not touch, and why

The largest term is not the debounce. The audio thread renders into an I2S
queue that is several blocks deep: the slab is ten blocks **[source]**, and
the driver's own queue depth is not set in `prj.conf`, so it is Zephyr's
default — which I believe is four, and **could not verify** against the
Zephyr tree from here. On that figure a rendered block reaches the DAC five
to six blocks later: 27–32 ms, bounded above by the slab at 53 ms.
**[model]**

That is the same queue ordinary playback, the pitch rocker and every effect
have always had, and its comment in `main.c` records that trimming it "was
never validated on hardware and rode along in every failed build". Shortening
it is an underrun risk on the one path that must never underrun, so I did not
do it for a feel improvement in a build that already changes the scratch, the
target and the lights. **It is the first thing to try if st74's feel is right
and its response is still late** — as its own build, changing nothing else,
with XPORT's counters read afterwards.

So: the latency under the firmware's control is now 8–16 ms + ≤ 5.3 ms + 1
block. The rest is the queue, it is about as large again, and it is
quantified rather than fixed. `STSCR3` reports the first two after a session
(`in2cmd=`, `c2a=`).

---

## 7. Forward scrub — the slowdown

**Cause [source] [render]:** the st73 stroke itself (§3). A held forward
press ran down from 2.0× toward 0.75× — under the song's own speed — and only
at 750 ms did the scrub's target replace it. The slowdown was the run-down.

**st74:** there is no run-down. A held forward press is the stroke's speed —
above the song's at every pitch — until 750 ms, and then climbs to 1.5×.

* **[host]** at five pitches, from ordinary playback, all 400 blocks of a
  held forward press are exactly the stroke's speed, none is at or under the
  song's, and none of the 100 blocks into the scrub is under the stroke's
  speed.
* **[render]** the slowest block of the whole 1.6 s forward hold is 1.19×
  (st73: 0.55×); the governor touched none of the 133 blocks before the
  scrub.

The 750 ms threshold and the 1.5× limit are unchanged, as you asked.

---

## 8. Storage under the hand

### 8.1 The ring, as it is

Six sectors per stem, direct-mapped, 510 frames each: 3,060 frames, 64 ms of
tape, per stem. Four stems. One read per stem per batch, about 1.9 ms for two
sectors on the bench and 2.7 ms while playing **[model, measured at 1× in
earlier rounds]**. RAM does not allow a larger ring (§14).

### 8.2 What changed: pairs, centred **[source] [host]**

st72 and st73 kept the batch being played and one neighbour, on the side the
hand was last going. Every turn was a read per stem, and at 2× the stroke
outran the ring.

Under a hand st74 reads **pairs** of sectors and keeps the window **dead
centre**: the pair under the head, the pair below it, the pair above
(`st_xport_want_scratch()`). Whichever way the hand goes next there is a
whole pair, 1,020 frames, already in memory behind the head and one ahead,
and the pair beyond is asked for the moment the head enters the last one.
Three pairs are the whole ring — no more memory.

* A stroke and its return inside the pair under the head cost **nothing**:
  100 one-block strokes — 0 reads, 0 governed blocks, 0 stalls **[host]**.
* The scrub leans the window fully its way (the pair under the head and the
  two beyond), still in pairs so that going from stroke to scrub moves the
  window by one pair and not by a change of read length.
* Reads are 13 % more expensive per frame as pairs than as triples: 43 % of
  the CPU at a stroke's 1.19× instead of 38 % **[model]**. Paid only while a
  hand is on the record.
* Outside a session nothing changes: ordinary playback, the pitch rocker,
  loops and reverse use the same triples and the same request as st73.

### 8.3 What the ring can feed, and why 19/16 **[model] [render]**

A centred window asks for the next pair as the head enters the last one it
has, so that pair has exactly one pair's travel to arrive in. Four two-sector
reads take about 3.25 blocks in the gates' storage model. A pair lasts that
long at **1.22×**. That is the fastest a *held* stroke can run without
storage having to shave it.

My first draft of st74 was a fixed 1.25×, and its own render showed the
consequence: in a held forward stroke, once the pattern set in, **one block
in every thirteen** was held to 0.94× by the governor — a 14 Hz flutter
nobody had asked for, in a build whose whole subject was a speed the firmware
does not bend. I measured
the alternatives rather than argue about it:

| Stroke speed | Blocks under speed, of 1,249 steady stroke blocks in the gesture script | Of the 138 in the forward hold before the scrub |
|---|---|---|
| 1.00× | 0 | 0 |
| 1.156× | 2 | 0 |
| **1.1875×** | **7** | **0** |
| 1.25× | 31 | 9 |
| 1.3125× | 80 | 20 |
| 1.50× | 291 | 17 |

("Steady" leaves out the two blocks after each change of direction, which are
the slew. A block is "under speed" at less than 97 % of the stroke's.)

At 1.1875× the least tape in hand during a held stroke is 1.36 blocks' worth.
**That margin is a third of a block, in a model.** If the device's reads are
slower than the model's, st74 will show some of what the 1.25× row shows; if
faster, there is room to go up. `STSCR2 gov=` after a session is the number
that says which.

Two consequences of the ratio, both stated rather than hidden:

* **At the top of the pitch range a stroke is 1.37×**, and there the governor
  does take part (the gate's `half +5` cases run it and allow for it).
* **Leaning the window toward travel was tried for strokes, twice, and
  measured worse**: it buys the forward margin with the pair behind, and the
  turn is where a scratch is made.

### 8.4 The governor, and what it is not allowed to do **[host]**

Unchanged rule: the record may not reach the end of what is in memory before
the batch beyond it can have arrived; it slows into the edge instead of
running off it. It is told the session's read length (pairs) so that it does
not wait for a triple that is not coming. It only ever lowers the speed the
hand asked for and never to a dead stop.

It runs every block, hand or no hand — you asked whether the
ordinary-playback work could be dropped. **Investigated; kept.** With no hand
it looks at the ring (four stems, up to six slot peeks each, one divide: a
few hundred cycles of the 341,000 in a block — under 0.2 % by inspection of
the source, not measured on the device) and lowers nothing. What it buys is
knowing how long the present edge has been in front of the heads when a hand
*arrives*: without it the first forward stroke out of ordinary playback is
capped as if the edge were new. That is mutation SM-57, and it turns the gate
red. Dropping it would trade a real first-stroke defect for a saving nobody
can hear.

### 8.5 The sector-join frame **[source] [host]**

You asked for this to be investigated. What it is: `st_rs_out_frames()` never
returns a zero-length run (a zero-length run would spin a real-time loop), so
at a sector join it forces one output frame even when the run holds less
source than that frame's advance needs. Above 1× the cursor then wants to
land past the run; the whole frames beyond it are not there and are dropped,
and the sub-frame phase is kept (`st_rs_cursor.h`).

* **Size:** at most one source frame of *travel* per sector join — 0.2 % of
  distance at the very worst, about 3 cents. Both directions fall short;
  neither ever runs long.
* **Sound:** there is no step in the waveform. The output frame at the join
  is rendered where the cursor is; what is short is the advance after it. It
  is a one-sample hesitation, not a click.
* **Is it a demonstrated defect?** No. **Not corrected**, and not turned into
  a resampler rewrite.
* **But it had a cost I did have to fix.** Until st74 a one-block stroke was
  at nominal speed, no frame was ever forced, and the retrace check was
  exact. With strokes above 1× I first relaxed that check to "within two
  frames" — and the mutation run showed that a wrong *turn* (one frame out
  per stroke) now passed. That was a gate weakened to fit the implementation.
  The exact check is back: the same back-and-forth is also run from a place
  a stroke clear of the start of its sector, where there is no join to cross,
  and there it must land on the same frame **and the same fraction**, after
  one stroke and after seven.

---

## 9. Scratch inside a loop — "one subdivision"

I did not assume the cause. Four candidates, each checked:

| Candidate | Finding |
|---|---|
| **The transport confines it** | No **[host]**. Under the hand the record wraps at both ends of the window, both ways, lap after lap; it is never outside the window and the window never moves. |
| **Storage starves it at the wrap** | No **[host]**. The far side of a backward wrap is fetched while the head is still in the entry pin; laps do not stall. |
| **The lights quantise it** | No **[source]**. A chase LED *is* quantised — it is `beat_index` of the audible position, one LED per **beat** of the bar — but it is a display of the position, read from the same atomic the audio publishes. Nothing reads it back. |
| **Displacement** | **Yes [render].** |

With a one-bar loop each chase LED is a quarter of the window: 24,000 frames
at 120 BPM, half a second of tape. From st73's own trace:

| A forward press of | st73 moved | st74 moves |
|---|---|---|
| 150 ms | 7,314 frames (0.30 beat) | 8,510 (0.35) |
| 300 ms | 12,806 (0.53) | 17,021 (0.71) |
| 740 ms — held right up to the scrub | **28,555 (1.19 beats)** | **41,945 (1.75 beats)** |

In st73 the longest stroke there is carried the record just over one LED, and
anything shorter carried it less; equal strokes back and forth returned to
where they began. The loop was not limiting the scratch. The stroke was — the
same run-down to 0.75× (0.55× going forward) that made the horn.

**st74 [host]** — a new gate case, through the real control pass, at all four
loop lengths, both directions: a held direction crosses **every beat the
window contains, in order**, the chase moving one LED at a time the way the
record is going; at least five laps in eight seconds; never outside the
window; the position carried a block at a time, never placed; and release
resumes ordinary looping, every lap exactly one loop long. And strokes of 40,
100, 240, 480 and 700 ms in a one-bar loop each move by the press times the
stroke's speed — none is rounded to a beat — with the longest covering more
than a beat and a half.

Short strokes still do not traverse the whole loop, and are not meant to. To
cross a one-bar loop in strokes you hold for longer; to cross it quickly,
hold into the scrub.

---

## 10. FX mode entry **[source] [host]**

Opening the overlay (the two-Volume chord, with or without FUNCTION):

1. **The target becomes the master** (GLOBAL scope) — *unless an effect is
   latched*.
2. **All eight LEDs flash twice** (40 ms dark, 70 on, 60 dark, 70 on, 40
   dark: 280 ms, st73's timing with its dark guards).
3. The lights return to the ordinary display, which they never left
   underneath.
4. **Nothing is engaged.** No latch or momentary bit is written by opening.

### The one exception, and why

A latched effect keeps sounding while the overlay is shut, on the target it
was latched on. If opening the overlay always moved the rack to the master,
that effect would jump from one stem onto the whole mix, audibly, as a side
effect of opening a menu — which is the "do not interrupt, duplicate or
corrupt when the overlay is opened" you asked for, read literally. So:

* **Nothing latched** (the ordinary case): the master; all eight LEDs.
* **An effect latched on a stem**: the rack is left on that stem, the latch
  is untouched, and the acknowledgement is **that stem's Track LED** twice —
  it says where the rack actually is. To move it to the master from there,
  hold FUNCTION + that Track.
* **An echo tail still ringing with nothing latched**: the master. The tail
  goes on ringing out — the rack's state is not cleared by a move — but it is
  now mixed after the stems instead of before one stem's fader, so its level
  can change by that stem's fader setting. I chose not to add a rule for
  this.

If you would rather entry were *always* the master, latch or no latch, that
is one condition in `st_fx_ctl.c` and I will change it; I have documented the
choice instead of making it silently.

### What a change of target does to the sound

There is one rack. Changing the target moves its insert point and nothing
else: no latch or momentary bit is written, no state is cleared, nothing is
copied. So no effect can be duplicated, a latch survives the move, and an
echo already in the delay line rings out from the new insert point. A
latched effect *does* move with the rack — it is now on the new target —
because that is what choosing a target means.

---

## 11. FX target selection **[source] [host]**

### State machine

```
                 FUNCTION + Track k held 600 ms          FUNCTION + Track k held
      MASTER  ───────────────────────────────►  STEM k  ───────────────────────►  MASTER
        ▲                                         │   FUNCTION + Track j held
        │            (entering FX mode,           └──────────────────────────►  STEM j
        └───────────  nothing latched)
```

| From | FUNCTION + Track k held 600 ms | Acknowledgement |
|---|---|---|
| master | stem k | Track k, twice |
| stem k | **master** | all eight, twice |
| stem j ≠ k | stem k, directly | Track k, twice |

* **Committed at the threshold, with the button still down.** The dispatcher
  reports the hold on the pass the press is 600 ms old; the overlay acts on
  it the next pass; the flash starts with it. In the gate the commit lands
  600–680 ms after the button goes down, and the button is down when it does.
* **Exactly once per hold.** Three more seconds of holding commit nothing;
  the flag that says "this hold has been reported" clears only when every
  Track button is up.
* **The release is nothing.** Not a target, not a latch, not half of a
  reverse, not a solo, not the Track's own effect — including when FUNCTION
  is let go first with the Track still down.
* A hold with the overlay **shut** is what it always was: nothing.

### The Volume walk now includes the master

FUNCTION + one Volume (no loop running) walked the target between stems.
With FX mode opening on the master that gesture would have had nowhere to
start from, so the master is on the ring: **MASTER, 1, 2, 3, 4**, one place a
press, either way, and each step is acknowledged like any other change of
target. I did not otherwise touch the walk; while a loop is running FUNCTION +
Volume is still the loop's resize.

### Gesture map — FX mode open

| Gesture | Does | Changed in st74? |
|---|---|---|
| Track | that effect, while held | no |
| FUNCTION + Track **tap** | latch / unlatch that effect | no |
| FUNCTION + Track **double tap** | reverse that stem | no |
| FUNCTION + Track **hold 600 ms** | target: that stem; or the master if it already is | **commits while held; works from the master; same stem → master** |
| FUNCTION + Volume (no loop) | walk the target round MASTER, 1–4 | **master added; acknowledged** |
| FUNCTION + Volume (loop running) | resize the loop | no |
| Track held + Volume | that effect's parameter | no |
| FUNCTION + rocker | the hand on the record | the response (§5) |
| rocker | pitch | no |
| Volume | master volume | no |
| both Volumes | open / shut FX mode | **opens on the master; acknowledged** |
| FUNCTION held 5 s, nothing else | power off | no |

---

## 12. The lights

### 12.1 Layers **[source] [host]**

Until st70 the overlay drew the whole frame. st70 made it a layer — but one
that still blanked what it sat on: the stem meters came off the Track row and
the beat and loop marker off the side row whether or not any effect was doing
anything. That is "dark until an effect is triggered".

**Opening FX mode now changes no light.** The base frame is drawn exactly as
with the overlay shut, and each layer takes only the LEDs it has something to
say on:

| Layer | Draws | Where |
|---|---|---|
| **Base** | the four stem meters, or the loop chase; the beat; the loop marker | Track row; S4; S1 |
| **Reverse** | a steady glow that blinks off on the beat | that stem's Track LED — with the overlay open too, unless an engaged effect owns that LED |
| **FX** | what each effect is doing to the sound | overlay open: that effect's Track LED, **only while it is engaged or still ringing**. Overlay shut: S2 (tone) and S3 (time) |
| **Parameter** | a four-LED bar while a parameter is moved | side row, briefly |
| **Scratch** | which way the record is going | side row |
| **Solo** | the held stems | Track row, overlay shut only |
| **Acknowledgement** | two flashes, 280 ms, over everything | all eight (master / entry) or one Track LED (a stem) |

* The gate holds the first row of that literally: overlay open with nothing
  engaged is **byte for byte** the overlay-shut frame, all eight LEDs, at six
  points of the beat, with and without a loop.
* **An engaged effect owns its LED** — it replaces the stem's meter there
  rather than being laid over it. A meter showing through the dark half of a
  stutter's flash, or between two echo repeats, would fill exactly the gaps
  that make those lights what they are. The other three LEDs are still the
  other three stems.
* The loop chase still runs under everything, from the same `beat_index`, so
  it follows the record under the hand — backward when it goes backward,
  still when it is still.

**What this costs, said plainly:** with the side row given back to the song,
**the target is no longer displayed, only announced** when it changes; and
with nothing engaged **there is no persistent light that says FX mode is
open**. That is what you asked for and I have not added an indicator you did
not ask for — but if it turns out you cannot tell whether the overlay is
open, that is why, and it is a small thing to add.

### 12.2 Where the effect lights were losing their movement

You asked for the path to be traced rather than a gain raised. Three losses,
each measured on the production rack and LED code in
`tests/test_led_compose_gate.c`:

**(a) Between two looks — every level. [source] [host]** The rack publishes
its telemetry word every audio block (5.3 ms). The lights draw about every
25 ms and took *whichever word was current*. The peak holds fall between
blocks by design — the echo's by 3 dB a block, so that the gap between
repeats is dark. So a flash that began a few blocks before the lights looked
was drawn at whatever was left of it. The same echo tail, drawn at a 25 ms
cadence from every phase the two clocks can stand in:

| Repeat | Its flash | Drawn as (st73) | Drawn as (st74) |
|---|---|---|---|
| 1 | 255 | 167 … 255 | 255 |
| 2 | 187 | 75 … 187 | 187 |
| 3 | 118 | 56 (nothing) … 118 | 118 |
| 4 | 63 | 0 … 63 | 63 |

Every repeat a different height for no musical reason, and the third missing
altogether from some phases. The stem meters never had this problem: they are
a peak the audio thread accumulates and the lights read-and-clear. The
telemetry word now works the same way (`st_fx_vis_merge()`): each repeat is
drawn at its own height from every phase, each is dimmer than the last *as
drawn*, and the gap between them is still dark.

**(b) The filter.** Its level was ranged against its own recent peak. Under
any sustained note — which is most of what a lowpassed signal is — that sat
near the top: a note 6 dB down was still 56 % of the way up. It is now the
mean of two readings of the same hold, against its recent peak *and* against
its running average, and its ceiling is set by where the cutoff is:

* plucked notes through the open filter **[host]**: 230 as a note arrives,
  133 when it is 6 dB down (39 % of the way up, was 56 %), 83 at 12 dB down;
* fully closed, the light tops out 40 % of the way up; each of the twenty
  positions takes a twentieth of the difference off the top, so turning the
  filter is seen at once and not seconds later.

**(c) The distortion.** st73 already ranged it against a running average —
and the device still called it unreactive. **The average was not what
suppressed it; the measurement point was.** The light was read from the
stage's *output*, and a saturator has already flattened that. Measured on the
kernel at the default position, an accent 10.4 dB above its bed:

| Bed level | Accent going in | Coming out | st73's light, accent / rest | st74's |
|---|---|---|---|---|
| 0.06 of full scale | +10.4 dB | +9.4 dB | 187 / 107 | 187 / 106 |
| **0.25 — a stem's ordinary level** | +10.4 dB | **+4.3 dB** | **118 / 107** | **187 / 107** |

On exactly the loud material a distortion is used on, the light had almost
nothing left to show. It is now read from what the stage is *fed* — `d_prev`,
state the kernel has kept since st69 — so an accent is a flash at any level.
(One sample of the input a block is within a step or two of its envelope,
which is why the claim is 185 or more and not "the cap".)

**Stutter:** untouched. It passed.

**No DSP was changed for the lights.** `st_fx_visual()` takes the rack
`const`; the gate still proves every sample and the whole rack state are
bit-identical with and without it.

### 12.3 What I checked at the end of the chain

The gates assert on the **final composed levels** `st_led_mvp_decide()`
returns — the eight numbers handed to the PWM — not on the telemetry. The PWM
itself is unchanged: a linear sigma-delta, 0–255. The square law in the map
is what turns dB steps into brightness ratios an eye can read.

---

## 13. Diagnostics

All counted from boot with nothing attached; nothing is logged while playing;
read after the session. `STSCR`, `STSCR2` and `XPORT` are unchanged.

**`STSCR3 in2cmd=a,b prs=c,d turn=e c2a=f,g laps=h,i`**

| | |
|---|---|
| `in2cmd` | ms from the rail first reading a direction to its stroke being commanded: last, worst. 8–16 by design. |
| `prs` | shortest / longest commanded stroke, ms |
| `turn` | least time between the starts of two opposite strokes, ms |
| `c2a` | µs from "commanded" to the render of the first block under that command beginning: last, worst. At most one block (5,333) plus whatever delayed the audio thread. *Not* "heard": the output queue is after it (§6). |
| `laps` | loop wraps under the hand: forward, backward |

**`STFX2 ent=a ackm=b acks=c hold=d,e,f draw=g,h`**

| | |
|---|---|
| `ent` | overlay openings acknowledged |
| `ackm`, `acks` | target statements that named the master / a stem |
| `hold` | holds committed; the press's age in ms when the last one did; the oldest any was. 600 plus at most two passes. |
| `draw` | ms from a statement to the first LED frame drawn with it: last, worst |

Already there and now worth reading: `STSCR2 raw= deb= cmd=` per direction —
a press seen on the rail that never became a stroke shows as `raw` above
`cmd`; `gov=` — blocks storage lowered the speed (§8.3); `STSCR stall=`.

The cycle counter is read once per changed command and once per stroke taken
up; there is still no print in the audio block (the wiring check holds both).

---

## 14. Performance and memory

### Memory **[source]**; the image's own figures are in §20

No buffer was added. The new state is scalars:

| | Bytes |
|---|---|
| the session's read length, the held telemetry word, the command's time stamp (three atomics) | 12 |
| STSCR3 / STFX2 counters and their working state | about 70 |
| the gesture's settle, the dispatcher's hold flags, the filter's average, the master-acknowledgement flag | 7 |
| the per-stroke speed st73 kept | −4 |

About 85 bytes, against 4,642 B of headroom above the 32,768 B floor at st73.
The ring is the same six slots per stem: three pairs occupy exactly the slots
two triples did (`_Static_assert` in `main.c`). The offline renderer adds
nothing to the firmware — it is not linked into it.

### Real time **[source] [model]**

* Per block, with no hand: one extra atomic load (the read length) and one
  merge of the telemetry word (three compares). The governor as before
  (§8.4).
* Per block under a hand: `st_xport_want_scratch()` instead of
  `st_xport_want()` for each ordinary stem — up to four slot peeks more.
* Reads under a hand are pairs: 13 % more read time per frame of tape than
  triples, paid only during a session (§8.2).
* The cycle counter is read once when the command changes and once when a
  stroke is taken up. Never per frame.
* The FX rack's kernels are untouched; `st_fx_visual()` gained one
  running-average update for the filter.

The measured figures — RAM, the render frame sizes, the M4 cost of the rack
— come from CI's build of the image and are in §20.

---

## 15. Verification

### Gates — production code, linked unchanged **[host]**

| Gate | Cases / checks |
|---|---|
| Master scratch | 20 / 5,201 |
| LED acceptance matrix | 14 / 406 |
| LED composition (real rack → real LED decision) | 9 / 648 |
| FX composition (real control pass) | 19 / 540 |
| FX control | 24 / 120 |

All 49 host commands in the workflow pass locally. The wiring check, the
declaration-order check, link closure, RAM ownership and the power-liveness
gate pass on `main.c`, which only the Zephyr toolchain can compile.

### Against your section 23

| | Where |
|---|---|
| A. Gesture and articulation: short strokes not lost, equal presses equal, unequal presses unequal, rest is rest | gesture case; "the hand's speed"; response case; `SM-46`, `SM-58` |
| B. Not st73's peak-and-drag under another name | "a held forward press is exactly the stroke's speed on all 400 blocks"; "the target is what this block's command alone says" over 20,000 blocks; `SM-36` re-creates the contour and is caught; the render table |
| C. Scrub: 750 ms, 1.5×, no forward slowdown | scrub case; §7 |
| D. Storage and consistency | storage case; in-sector exact retrace; reversed-stem strokes |
| E. Loop: every subdivision, both wraps, many laps, four lengths, LED phase | "the whole loop under the hand" |
| F. FX targeting: entry, once, commit before release, same stem → master, other stem direct, no retrigger, release nothing, tap and double tap intact | FX composition and FX control cases |
| G. LEDs: base visible in FX mode, entry / master = all eight, stem = one, resumes, contrast, echo, stutter, scratch not masking, chase | LED matrix and composition |

### Mutations — each proves the gate can see that defect

Every mutation edits production source (or flips a documented switch), must
compile, and must turn its gate red.

| Suite | Count | |
|---|---|---|
| Master scratch | **60** | was 55 |
| LED | **38** | was 30 |
| FX composition | **34** | was 29 |
| the other eleven suites | unchanged | re-run on this tree; all red |

The ones you listed:

| You asked for | Mutation |
|---|---|
| incorrect direction | SM-2 |
| lost short gestures | SM-58 (the rail's 3-pass debounce); SM-46 (one raw reading is a direction) |
| unintended automatic slowdown | SM-36 (the firmware runs a held stroke down) |
| incorrect displacement | SM-60 (backward slower than forward); SM-5 (a turn one frame out) |
| hidden playback | SM-8; SM-61 (the record creeps at rest) |
| incorrect release | SM-9 (release seeks); SM-62 (release winds back up to speed) |
| subdivision-limited loop movement | SM-59 (the record is held at every beat line) |
| incorrect FX entry target | FC-28 |
| release-only target commitment | FC-30 |
| repeated target toggling | FC-31 |
| missing master-target acknowledgement | LM-34; FC-29 |
| base LED extinction in FX mode | LM-1, LM-37, FC-12 |
| effect modulation masking | LM-36 |

### What the mutation run found in my own work

Running the suite against the first st74 tree turned up fifteen holes. Ten
were mutations of code that no longer exists. **Five were mutations the gate
had stopped catching**, and those were mine:

* **SM-5** — I had relaxed the exact retrace check to fit strokes above 1×
  (§8.5). Restored.
* **SM-51** (the governor does not know a loop is a ring) — nothing bounded
  how often the governor may intervene in a loop. Now: two blocks a lap.
* **SM-21, SM-23, SM-24** — mutations of the directional ring request, which
  an ordinary stem under a hand no longer goes through. They were replaced by
  the st74 form of the same three failures (the window leans off the pair
  ahead; a scrub's ring leans the wrong way; the fill order), and a new check
  holds the one stem that still uses the directional request under a hand —
  a reversed one — to one stalled block in a hundred across 256 strokes.

No gate was weakened to pass. The one that had been was put back.

### What none of this proves

How it sounds. How the rocker feels. Whether the device's eMMC keeps up with
pairs at 1.19×. Whether the lights read as musical on the panel.

---

## 16. Independent stem scratch — not built, kept possible

Nothing in st74 implements per-stem scratch. What it leaves for it:

* The response is **one function of a command and a base rate**. A fader's
  position differentiated into a velocity is a different source for the same
  quantity — and a fader *can* say how fast, which the rocker cannot (§2).
* The storage policy is **per stem** already: `st_xport_want_scratch()` takes
  one mailbox and one head. A stem under its own hand would ask for its own
  centred pairs while the others stream.
* What it would need that does not exist: a stem that leaves the shared
  position and returns to it. That is the reverse path's `adopt`, and it is
  the hard part.

---

## 17. Hardware acceptance

Flash st74. **st71 (`d034401`) is the validated fallback.** In priority
order. Nothing here asks for more than two hands can do: no test holds four
effects at once.

Please attach the console **after** the session and send `STSCR`, `STSCR2`,
`STSCR3`, `STFX2` and `XPORT`. The last two rounds came back without them.

### A. Safety — first
1. Power on, play, stop, power off (FUNCTION 5 s). Normal.
2. Volume, pitch rocker, Track solos, PLAY loop, loop resize. As st71.
3. FUNCTION held alone 3 s during playback, released: nothing changed.

### B. The scratch, with no effect on — the primary test
4. FUNCTION + rocker forward, short taps. *Does each tap speak at once?*
5. Backward, short taps.
6. Forward–back–forward–back, equal, at a comfortable speed. *Is it the same
   piece of audio there and back? Does it sound like a record being moved, or
   like forward and reverse playback?* — this is the question.
7. The same, as fast as you can.
8. Unequal: short forward, long back; long forward, short back. *Do the
   lengths change what it says?*
9. Short, short, long.
10. FUNCTION held, rocker at rest: silence, and it stays where it is.
11. Release FUNCTION: the song carries on from there, at its own pitch, at
    once.
12. The same on a vocal passage and on a drum passage.

### C. Scrub
13. Forward held past ¾ s: *does it start faster than the song and only get
    faster?* No slowdown first.
14. Backward held.

### D. Loop
15. One-bar loop latched. Hold forward: the chase goes round, LED by LED.
    Hold backward: it goes round the other way.
16. Short strokes inside the loop: they stay near where they are — that is
    expected.
17. Release: the loop carries on.

### E. FX mode
18. Open FX mode: **all eight LEDs flash twice**, then the lights are what
    they were. Nothing sounds different.
19. Hold FUNCTION + Track 2: at about ⅔ s, **with your fingers still down**,
    Track 2 flashes twice. Let go: nothing more happens.
20. Engage an effect: it is on stem 2.
21. Hold FUNCTION + Track 3: Track 3 flashes. Hold FUNCTION + Track 3 again:
    **all eight flash** — the master.
22. FUNCTION + tap still latches; FUNCTION + double tap still reverses.

### F. Lights
23. In FX mode with nothing engaged the meters, the beat and the loop chase
    are all still there.
24. One effect at a time: filter (turn its parameter — the light's ceiling
    moves with it), echo (repeats step down and go dark between), distortion
    (flashes on accents), stutter (as before).
25. With one effect latched, scratch: its light keeps moving.

### G. Scratch with effects — sequentially
26. Latch one effect, then scratch. Then a second. No simultaneous holds.

### The score I am asking for

| | |
|---|---|
| Subjective scratch quality | / 10 |
| Does a short equal pair sound like a baby scratch? | yes / nearly / no |
| Faster or slower would be better? | faster / right / slower |
| Is the response late? | yes / no |

"Faster / slower" and "late" each have one known lever (§8.3, §6) and I would
rather pull them on your word than on my arithmetic.

---

## 18. What I do not know

* **Whether it sounds like a record. [ear]** Everything in §2–§5 is an
  argument and a trace. The argument was also sound for st73.
* **Whether a fixed-speed stroke is enough**, or whether a rocker
  fundamentally cannot make this instrument (§2). If st74's strokes are clean
  and still "playback", that is the finding, and the answer is a control that
  expresses speed.
* **Whether the device's storage has the margin the model has** (§8.3). A
  third of a block.
* **The output queue's real depth** (§6).
* **Whether the lights read as musical.** The numbers in §12 are contrast,
  not taste.
* **Whether losing the persistent target display and the "FX mode is open"
  display is acceptable** (§12.1).
* **What Hansen's paper actually measured** (§2).

### Limitations

* A stroke's pitch is fixed at about a minor third above the song. It cannot
  glide unless the firmware plays a contour, and that is st73.
* At the top of the pitch range the governor takes part in strokes.
* Stroke lengths are quantised by the 8 ms control pass and the 5.3 ms block:
  equal presses differ by about 4 % in distance, and sixteen of them leave
  the record a few hundred frames from where it began. That is the control
  cadence, not the transport.
* The renders use synthesised audio.

---

## 19. Recoverable checkpoints

| Build | Commit | |
|---|---|---|
| st68 | `a4901aa` | shared transport |
| st69 | `3f00538` | FX rack |
| st70 | `0731bad` | control composition |
| st71 | `d034401` | **hardware-validated baseline, 50/50** |
| st72 | `ec50d57` | master scratch — partial, 61/64 |
| st73 | `7db38e3` | master scratch corrected — partial, 36/54, scratch 2/10 |
| st74 | `f950cd4` | **hardware-validated non-scratch checkpoint**, 37/47 — scratch 0/10 (§21) |

None of the earlier binaries or tags was touched.

---

## 20. Build identity

| | |
|---|---|
| Build tag | `st74` (boot banner `STEMTAPE BUILD st74`) |
| Commit | `f950cd40f32d579848f576ea1dad6205bfb98888` |
| Binary | 137,676 B |
| SHA-256 | `d8a4bbeb104c1a722190190afffdcc08ab4fc8512f1345b2455c0c59212c1059` |
| RAM | 224,734 B used, 37,410 B free — 4,642 B above the 32,768 B floor |
| CI | run 47556611643 — four jobs green; 86 steps in the firmware job |

**It took three runs, and both failures were mine.**

| Run | Tip | |
|---|---|---|
| 47554431826 | `57fd6d1` | failed: I had retitled an FX-composition case and left the step that checks it still runs looking for the old words. The gate had passed. |
| 47555292959 | `4873bcf` | failed: the new render tool used `exp()`, `sin()` and three more without `<math.h>`. It built here under `-w`; CI's compiler makes that an error. Everything before that step passed, including the image and the scratch gate with its 60 mutations. |
| 47556611643 | `f950cd4` | green |

Neither fix touched firmware source: the image's SHA-256 is the same in all
three runs. After the first failure I checked every case list in the
workflow — eight lists, 96 phrases — against the output of the gate it
names; after the second the render tool is built with `-Wall -Wextra
-Werror`, and its 24 WAVs and table are byte-identical to the ones in the
package I had already sent you.

The commits, in order:

| Commit | |
|---|---|
| `ef20691` | the hand's speed, the centred ring, the scratch gate, the renderer, the scratch mutations |
| `65761d6` | the lights |
| `d0a00bd` | the FX target |
| `19d1679` | `main.c`'s side, the diagnostics, the wiring check, the CI steps — **the firmware sources do not change after this** |
| `57fd6d1` | this document |
| `4873bcf` | ci: the FX-composition case list |
| `f950cd4` | ci: the renderer's includes — **the st74 image as built and reported** |

CI runs on the branch tip; the first three are not green on their own
(`main.c` and the wiring check that describe them arrive in `19d1679`).

### Measured on the image **[CI]**

| | st73 | st74 |
|---|---|---|
| Binary | 135,836 B | 137,676 B (+1,840) |
| RAM used / free | 224,734 / 37,410 | 224,734 / 37,410 |
| `g_stem_*` state (the `stemtape` category, cap 4,096) | 1,219 B | 1,298 B (+79) |
| `stem_audio_block` frame | 380 B | 396 B |
| `stem_render_run` frame | 228 B | 228 B |
| `st_fx_process_block` frame | 100 B | 100 B |
| FX rack, all four, cycles per frame (of 1,333) | 242.2 | 242.2 |
| FX rack, worst block | 541.8 | 541.8 |
| `st_fx_visual()`, worst, per frame | 1.72 | 2.02 |

The linker's total did not move although 79 bytes of state were added: it is
absorbed by alignment. The rack's kernels cost what they did; the telemetry
read costs 0.3 cycles a frame more for the filter's running average.

CI's own gate output: scratch 20 cases / 5,201 checks; LED matrix 14 / 406;
LED composition 9 / 648; FX composition 19 / 540; FX control 24 / 120;
transport 20 / 13,425. All 60 scratch, 38 LED, 34 FX-composition, 29 FX-rack
and 25 transport mutations compile and turn their gate red, as do the other
nine suites. The render step's table for the build's own model is the one
in §4.

### The renders

CI artifact `stemtape-player-audit`, `audit/scratch-render/`: 24 WAVs, 24
traces, 24 gesture files, `report.md`, `baby.svg`, `README.txt`. The same
files were sent as `stemtape-st74-scratch-renders.zip`.

---

## 21. Hardware result

**st74 is the hardware-validated non-scratch checkpoint. Master scratch is
not musically accepted.** Recorded as reported by the owner after physical
testing; nothing in this section was measured by me.

| | |
|---|---|
| Build | st74, commit `f950cd40f32d579848f576ea1dad6205bfb98888` |
| Binary | 137,676 B, SHA-256 `d8a4bbeb104c1a722190190afffdcc08ab4fc8512f1345b2455c0c59212c1059` |
| Checklist | **37 of 47** |
| Subjective scratch quality | **0 / 10** |
| Serial diagnostics | **not collected** |

| Category | Result |
|---|---|
| Classic vinyl scratch | **0 / 10** |
| Scrub and loop | 9 / 9 |
| FX interaction | 9 / 9 |
| Musical LEDs | 8 / 8 |
| Regression and safety | 11 / 11 |

### What held

Everything that is not the scratch: the 750 ms hold into a ~1.5× scrub, the
clean backward scrub, traversal of the whole loop at every loop length, the
scratch-to-scrub transition, FX targeting and its acknowledgements, the
musical effect lights, transport, pitch, loop, independent reverse, power
handling and control responsiveness. These are the behaviours later builds
must not disturb.

### What did not

> It does not sound like scratching a vinyl record. It simply sounds like
> the track moving backward and forward faster.

That is an accurate description of what st74 was built to do — a held
direction at one steady speed, 19/16 of the song's — and it is the third
velocity model in a row (st72 the song's own speed, st73 a thrown and
decaying speed, st74 a steady one) to pass every gate and fail by ear. §18's
list of what I did not know began with whether a steady speed would read as
a scratch at all. It does not.

Two further observations from the same test:

- **Forward scrub sounded better in st73.** st74 entered the scrub from a
  1.19× stroke by a 43 ms climb; st73 entered it from a 0.75× drag in one
  block.
- **Leaving FX mode is not acknowledged.** Entry flashes all eight LEDs
  twice; exit said nothing.

### What follows

st75 stops treating the rocker as a speed control: a press plays a
programmed stroke with a crossfader cut. See
`docs/stem-tape-scratch-st75.md`.
