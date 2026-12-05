# Stem Tape st73 — master scratch, corrected

st72 came back from the device at 61/64 (`stem-tape-scratch-st72.md` §16).
Everything that makes the scratch *safe* held. What makes it a *scratch* did
not: forward did nothing audible, the response was a playback utility, the
scrub was late and slow. st73 is the correction.

Nothing in this document has been run on the device. Every claim is marked:

| Mark | Meaning |
|---|---|
| **[source]** | Read directly off the production source; a CI wiring check pins the text. |
| **[host]** | Demonstrated by a host gate that links the production code unchanged. |
| **[model]** | A figure from the gates' *modelled* storage, or arithmetic on measured constants. Not a measurement of this build. |
| **[hardware]** | Not known until the device says so. |

Host gates do not establish how a scratch feels. Nothing below claims they do.

---

## 1. What changed, in one table

| | st72 | st73 |
|---|---|---|
| Forward under the hand | the song's own speed — inaudible | a stroke: thrown to 2.0×, running down to 0.75× |
| Backward under the hand | −(the song's speed) | the same stroke, sign changed |
| Speeds | relative to pitch | absolute — a hand does not move a record faster because the pitch is up |
| Slew | 0.5× per block | 1.0× per block |
| Scrub starts after | 4000 ms | **750 ms** |
| Scrub speed | 1.1554× | **1.5×**, governed |
| A turn near tape not in memory | runs into it and stalls (a hard gap) | eases into it (a slowing) |
| FX target hold | no answer | two flashes on that Track LED |
| Effect lights | 56..150, linear in dB | squared; the whole range when no loop chase shares the row |
| Effect lights while scratching (overlay shut) | replaced by the scratch pattern | kept on S2/S3; the hand takes S1/S4 |
| Diagnostics | one line, no direction | every link of the chain, per direction |

---

## 2. Forward scratch — the cause

### Confirmed

**st72 commanded, for forward, the speed the tape already had.** **[source]**
`st_scr_xport_block()` set the target to `+scratch_q16` — the song's pitch
rate — and started the velocity from `normal_q16`, which during steady
playback is that same number. The velocity never changed. The output was
ordinary playback, sample for sample.

This was not an accident of implementation. `stem-tape-scratch-st72.md` §5
specified it ("± the song's own rate") and its hardware procedure, step 9,
said forward "sounds like the song". The gate passed because it asserted
exactly that: `forward scratch is %d, want %u` with `want` = the song's rate.
A requirement that cannot fail on the thing the user is asking for is not a
requirement. That check is gone; its replacement is in §9.

### The trace, stage by stage

You asked for the path to be compared forward against backward at every
stage, and for the control decoder to be re-examined with electrically
realistic inputs. This is what each stage does with each direction.

| Stage | Forward (rocker up) | Backward (rocker down) | Same? |
|---|---|---|---|
| ADC rail (AIN1) | plateau ≈1220, band 950..1500 | plateau ≈404, band 200..560 | **No — see below** |
| `st_vol_decode()` | `VOL_TEMPO_UP` | `VOL_TEMPO_DOWN` | symmetric **[source]** |
| Debounce, 3 agreeing passes | → `VOL_TEMPO_UP` | → `VOL_TEMPO_DOWN` | symmetric **[source]** |
| FUNCTION ownership | separate GPIO; does not touch the rail | same | symmetric **[source]** |
| `st_scr_ctl_service()` | `dir = +1`, session opens | `dir = −1`, session opens | symmetric **[source]** |
| Consumption (`rocker_consumed`) | withheld from pitch, chop | same | symmetric **[source]** |
| `main()` FUNCTION branch | `session` → `continue` | same | symmetric **[source]** |
| Command word | `ON\|FWD` | `ON\|BACK` | symmetric **[source]** |
| Audio thread reads it | once per block | same | symmetric **[source]** |
| **Velocity target** | **`+rate` = what it already was** | `−rate` | **this is the defect** |
| Turn, position, residency, interpolation, PCM | never exercised: nothing changed | exercised, and passed on hardware | — |

Every hypothesis you listed, against the source:

| Hypothesis | Verdict |
|---|---|
| The normal forward playback rate masks the gesture | **Yes. This is it.** |
| Positive velocity is interpreted as ordinary playback | The same fact, seen from the transport: at `+rate` it *is* ordinary playback. |
| Forward rocker consumed by another gesture | No. One consumer under FUNCTION; the gate holds that no pitch, FX, loop, reverse or tap event results. **[host]** |
| A different ladder reading than the gate assumes | Not for the plateau — but the *sweep* is different, see below. |
| Signed/unsigned suppression | No. `v` is `int32_t` end to end; direction and magnitude are split in one place. **[source]** |
| The command is overwritten | No. One writer, stored only when it changes. **[source]** |
| A state transition favours backward | No. The gesture machine has no direction-dependent branch. **[source]** |
| The renderer path differs from the host model | Not shown, not excluded — see "not excluded". |

### The one electrical asymmetry, which the st72 gate never exercised

The rail is a resistor ladder into a pulled-down node. A press does not
appear at its plateau; it sweeps there from rest. **Rocker-up sits above both
the rocker-down band and Volume−**, so a sample caught mid-sweep on a forward
press can decode as *backward* (200..560) or as *Volume−* (560..950), on the
way up and again on the way down. Rocker-down is the bottom band and sweeps
through nothing.

The st72 gate set the rail straight to 1220. The st73 gate drives every
forward press and release through one sample in each band below it, at the
band centre (1220) and at both edges (951, 1499). **[host]** Result: the
sweep sample is *seen* (the raw counter increments) and is *not* a stroke,
not a pitch click, not a Volume step, not a loop resize. The debounce does
its job. The cost is latency: a forward press that catches a sweep sample is
recognised up to 16 ms later than a backward one, each way.

Mutation SM-46 makes the gesture read the rail before the debounce; the gate
goes red on "a forward press begins with a backward stroke".

### Not excluded

**st72 collected no counter that separates "the rocker was never recognised"
from "it was recognised and nothing audible happened."** The source says the
second. The evidence that the input path works is circumstantial but strong:
the same rail position is the pitch-up control, which works; and FUNCTION +
rocker was st71's FX target walk, which passed on hardware in both
directions. But it is evidence, not a measurement.

So st73 counts every link (§8). If forward still does nothing on the device,
the `STSCR2` line says at which link it stopped.

---

## 3. The stroke

The rocker is a switch: a direction, a duration, a rhythm. There is no
pressure and no travel to read, and none is invented. What st73 does with
those three things:

**Every press of a direction is a stroke.** The tape is thrown to a peak and,
from the block it gets there, loses one eighth of its excess over the drag
speed every audio block. **[host]**

| ms after the press | 5 | 11 | 37 | 64 | 117 | >250 |
|---|---|---|---|---|---|---|
| speed, from rest | 1.00× | **2.00×** | 1.39× | 1.08× | 0.84× | 0.75× |

| Gesture | What it does | |
|---|---|---|
| Direction | The sign. Forward and backward are the same code. | **[host]** mirrored commands give exactly negated velocities over 20,000 random blocks |
| A short tap (40 ms) | The top of the curve and nothing else: ≈2800 frames at a peak of 2.0×. | **[host]** |
| A longer press | Runs down the curve: 150 ms ≈ 7800 frames, 400 ms ≈ 17,000. | **[host]** |
| Release | Brake at 1.0× per block to **exactly** 0. Two blocks from the peak. | **[host]** |
| Alternating | Each press is a fresh throw the other way — brake, through zero, throw. | **[host]** |
| The same direction again | A new stroke, with a new number in the command word, so two stabs are two stabs even if the audio thread never sampled the rest between them. | **[host]** |
| Held 750 ms | The scrub (§5). | **[host]** |
| At rest | Velocity exactly 0. No creep, no reads, no hidden timeline; release resumes from that frame and fraction. | **[host]** |

It is not uniform: a 40 ms tap averages 70 frames/ms, a 400 ms press 43.
**[host]**

### Tuning constants (`st_scratch.h`)

| Constant | Value | |
|---|---|---|
| `ST_SCR_PEAK_Q16` | 2.0× | top of a stroke; also the resampler's structural bound |
| `ST_SCR_DRAG_Q16` | 0.75× | where a held stroke settles |
| `ST_SCR_DECAY_SHIFT` | 3 | ⅛ of the excess per block; half every 28 ms |
| `ST_SCR_SLEW_Q16` | 1.0× / block | throw, brake, turn, release |
| `ST_SCR_SCRUB_HOLD_MS` | 750 ms | |
| `ST_SCR_SUSTAIN_Q16` | 1.5× | the scrub |
| `ST_SCR_SCRUB_SLEW_Q16` | 1/32 × / block | drag → scrub in 128 ms |
| `ST_SCR_CRAWL_Q16` | 1/16 × | the slowest the governor holds a pushed tape |

A static assertion forbids any of the three speeds from equalling 1.0×: no
speed under the hand is the song's own.

### Nothing is synthesised

The sound is the song's PCM read at a signed speed from the one shared
transport position. No sample, no noise, no second stream, no granular
layer. **[source]** The wiring check still holds that no stem is marked
reverse to make the tape go backward and that the block seeks in exactly one
place.

### Turns and the three-block ramp

st72: 0.5× per block, three blocks to reverse from ±1×. st73: 1.0× per block.

| | Blocks | ms |
|---|---|---|
| Rest → full throw | 2 | 10.7 |
| Full throw → rest | 2 | 10.7 |
| Drag one way → throw the other | 3 | 16 |
| Peak → peak, opposite | 4 | 21 |

The velocity passes *through* zero. `st_xport_turn()` re-spells the cursor on
the block the sign changes, so the position is continuous: a turn is a change
of slope in the waveform, never a step in it. **[host]** — per block, the
audible position moves the way the velocity points and no further than it
allows (case 6).

**First-touch latency is unchanged: 21 ms in the gate, of which 16–24 ms is
the rocker debounce.** I did not lower it. AIN1's own notes record spurious
single-sample readings, and — as §2 shows — a forward press *needs* the
debounce to not begin with a backward stroke. Lowering it would trade a
defect you reported for one you would report next. **[hardware]** whether
21–30 ms feels connected.

---

## 4. Transient speed — what is safe, and the constraint

### The storage, as it is

| | |
|---|---|
| One batch | 3 sectors, 1530 frames, 31.9 ms of tape at 1× |
| In memory per stem | the batch under the head + **one** neighbour: ≤ 3060 frames |
| Why not both neighbours | 6 ring slots, direct-mapped; batches k−1 and k+1 land on the same slots |
| One batch, four stems | 4 × 3.66 ms = **14.6 ms** (2.74 blocks) at the measured read cost |
| More ring | not available: 49,152 B today, RAM floor 32,768 B free, 37,410 B free |

### What that means for a stroke

A stroke that stays inside the ring reads nothing, at any speed. A stroke
that leaves it needs a batch that takes 14.6 ms to arrive. And a *turn*
needs the batch behind the head — which is exactly the one that was given up
to fetch the batch in front.

st72 ran into that edge and stalled: a hard gap. It was rare at 1×. At 2× it
would not be.

### The governor (`st_xport_gov_cap()`, `st_transport.h`)

**One rule: the tape may not reach the end of what is in memory before the
batch beyond it can have arrived.**

```
speed ≤ runway / (256 × time still needed)
```

* **runway** — contiguous frames in memory in front of the heads, in the
  commanded direction. The **least of the four stems'**, each in its own
  direction of travel. One number for the whole tape: no stem's residency
  can move the tape differently from another's. Loop-aware (a loop is a
  ring) and pin-aware.
* **time still needed** — starts at 3.5 blocks (one four-stem batch), falls
  by one for every block that same edge has been in front of the heads with
  a batch or less left — which is when the batch beyond it is on request —
  and never below 1.5 blocks. So the tape may use at most two thirds of what
  is left in any block: it slows *into* the edge and does not run off it.

| Situation | What the rule gives | |
|---|---|---|
| Tape in hand (≥1792 frames ahead) | 2.0×: the full peak, zero reads | **[host]** |
| Keeping up, steadily | 1.71× on entering a batch, rising as the fetch ages — the 1.5× scrub runs under it untouched | **[host]** |
| A turn 200 frames from a batch that was given up | 0.22×: the tape eases back and is thrown as the batch lands | **[host]** |
| Storage frozen entirely | slows monotonically, never renders past memory, no stall until it is at the crawl | **[host]** |
| One stem's reads 3× slow | all four slow together (mean 0.99×), 0 stalls, 0 separation | **[model]** |

It only ever *lowers* a speed the hand asked for. It is not the transport's
safety — a run that is not resident is still not rendered, governor or no
governor (`st_xport_bounds`, `st_xport_policy`). It makes that rare, and
audible as a slowing rather than as a hole. A record's turning point is slow
anyway.

It looks and does not touch: one atomic load per sector
(`st_stem_mbox_peek()`), nothing acquired, released or requested.
**[source]**

### The safe transient envelope

| | |
|---|---|
| Peak | **2.0×**, both directions |
| Available when | ≥1792 frames in memory ahead |
| Otherwise | whatever the rule allows, down to 1/16× at the very edge |
| Above 2.0× | **not attempted.** `ST_RS_RATE_MAX` is structural: one block may not consume more than two source frames per output frame. 2–3× was an investigation target; 3× is a resampler change, not a constant. |

In the storage model, strokes in rapid alternation peak at 1.7–1.9× on
average and **stall on 0 of 2800 blocks at every cadence from 31 to 511 ms**.
Human-shaped scratching — pushes of 27..400 ms, a rest after one in three —
stalls 0.04 blocks per command. **[model]** st72, at half the speed, was
0.03–0.07.

**What the governor costs you:** a stroke into tape that is not in memory
does not reach 2×, and one that outruns storage mid-way dips before it is
thrown on. That is audible as the tape dragging. It is the honest sound of
this read path at these speeds; the alternative is a gap.

---

## 5. Sustained scrub — the limit, derived

### The threshold

**750 ms** (`ST_SCR_SCRUB_HOLD_MS`), one direction, unbroken. A direction
change or a rest restarts the count; alternating never scrubs however long
it goes on; FUNCTION up leaves both. **[host]** The climb from drag to 1.5×
takes 24 blocks (128 ms) at 1/32× per block — an acceleration, not a step —
and the position is continuous through it. **[host]**

### Why st72's "limit I did not take" was wrong

st72 took its ceiling from `st_pitch.h`, whose derivation uses a 7083 µs
sector and a 5073 µs read. Those are the v1.1 container's figures. The
shipping format is planar v1.3, with a measured read cost of
`650 + 159·blocks` µs. I quoted a stale number as a hard limit. Re-derived:

### What continuous four-stem movement costs

Reads are CPU-bound on this path (bench 1949 µs vs 2781 µs live: the
difference is the 30% the rest of the system takes).

| Speed | A batch lasts | Streamer busy | Reads' CPU | + ≈30% audio | + all four FX (18%) |
|---|---|---|---|---|---|
| 1.00× | 31.9 ms | 46% | 32% | 62% | 80% |
| 1.155× (top of pitch) | 27.6 ms | 53% | 37% | 67% | 85% |
| **1.50×** | 21.2 ms | 69% | 48% | **78%** | **96%** |
| 1.75× | 18.2 ms | 80% | 56% | 86% | 104% |
| 2.00× | 15.9 ms | 92% | 64% | 94% | 112% |

**Every figure in that table is a model.** The read cost was measured, at
1×. The FX cost is CI's M4 cycle model on the image (242 of 1333 cycles a
frame). Nothing has been measured at these speeds, and the table does not
include whatever the audio thread itself costs more for decoding 1.5–2× the
tape per block.

### The three limits you asked me to distinguish

1. **Maximum continuous four-stem PCM movement.** By the model, about 1.5×
   with headroom and no effects; 1.5× with all four effects is 96% —
   possible on paper with nothing to spare. **2× is 94% with nothing else
   running and over 100% with any effect. It is not sustainable and I am not
   claiming it.**
2. **Maximum short-duration movement within resident data.** 2.0×, for as
   long as the runway lasts: at most 3060 frames, 32 ms at 2×.
3. **Faster navigation.** Needs a different architecture — below.

### What st73 does

**1.5×, governed.** The scrub asks for 1.5× and the governor gives it what
storage delivers. In the gates' storage model: **[model]**

| Streamer time per block | Scrub, mean | Stalled |
|---|---|---|
| 4300 µs (the gates' usual) | 1.494× | 0 of 1500 |
| 3500 µs (four fifths) | 1.19× | 0 of 1500 |

So if the device delivers less than the table says — with every effect on,
it may — the scrub runs slower. It does not break. The cost is that a
governed scrub is not perfectly steady: it breathes at the batch rate.

The governor is conservative: at 3500 µs the true limit is 1.43× and it
settles at 1.19×. That is the price of never arriving at an edge early.

### Faster than that — the trade-offs, not taken

Nothing here replaces continuous PCM with periodic seeks or skipped audio.
If you want substantially faster travel, these are the options and what each
costs:

| Option | Gives | Costs |
|---|---|---|
| A bigger ring (G=12, R=6) | ≈2× continuous (reads' CPU 24%·v) | +49 KB RAM. The floor forbids it. |
| Fewer stems while shuttling | 2× with two stems costs what 1× costs with four | You hear half the song. |
| Skipping (play a slice, jump, play a slice) | any speed | It is not the tape moving. You ruled it out; I agree. |
| A decimated proxy stream in the container | fast, continuous, cheap | A format change and a second copy of the audio. |

A separately defined shuttle mode is a product decision. I have not made it.

---

## 6. FX target acknowledgement

A FUNCTION + Track hold that commits an FX target is answered on **that
Track LED** with two flashes at full brightness.

```
ms   0    40        110      170        240    280
     |dark| FLASH    | dark   | FLASH    | dark |  then the layers
```

70 ms on, 60 ms off, 70 ms on — your suggested timing — plus a 40 ms dark
guard either side. **The guard is my addition.** On the loop chase's own
LED, which is already at full, 70/60/70 alone is the chase with one notch in
it: one event, not two. With the guard it is two flashes on any background.
Total 280 ms, then it is simply no longer drawn. **[host]**

| Requirement | |
|---|---|
| Once per committed selection | The verdict arrives on the Track's *release*; nothing repeats while it is held. **[host]** |
| Also when the stem was already the target | Yes — it is a committed selection, and the player needs to know the hold registered. **[host]** |
| Not for a latch | **[host]** |
| Not for a reverse | **[host]** |
| Not for the FUNCTION + Volume walk | **[host]** |
| Visible over the loop chase and over that LED's own effect | **[host]** — four contexts × four stems, every millisecond |
| Changes no other LED | **[host]** |
| No blocking delay, no ADC read, nothing on the audio thread | **[source]** — raised by the control pass's one-pass flag, timed from elapsed milliseconds in `led_service()` |

---

## 7. Effect lights

### What was weakening them

1. **The scratch layer masked them. Confirmed.** **[source]** st72's
   `layer_scratch()` replaced the whole side row. With the overlay shut, S2
   and S3 *are* the effect lights — and the "held still" pattern used exactly
   those two LEDs. A latched effect's light vanished for as long as the tape
   was being scratched.
2. **The range was under 3:1.** 56..150, and the eye reads brightness by
   ratio.
3. **The map was linear in decibels.** A repeat 12 dB down was still half as
   bright.
4. **The distortion's level was measured against its own recent peak.**
   Distortion flattens dynamics — that is what it is — so the driven signal
   sat at the top of the window all the time.
5. **On S3 the echo filled the stutter's dark half.** S3 was the brighter of
   the two.

### What changed

| | |
|---|---|
| Light map | The **square** of the level. Top of the window is still the cap, bottom still the floor; half way down is a quarter of the way up. |
| Range | The whole range (to 255) on the Track row **when no loop chase shares it**. Under a chase it stays capped at 150 so the chase LED is still the brightest. |
| Distortion | Measured against its own **running average**. Steady reads in the middle; an arriving note reads above it; a dying one below. |
| Stutter on S3 | While it is repeating, its flash **is** the light. |
| Scratch + effects (overlay shut) | The effects keep S2/S3. The hand takes S1 (back) and S4 (forward); both low at rest; the far one low for a scrub. Five states, five pictures. |

Nothing is brighter at the top than it was. No DSP kernel was touched — the
distortion change is in `st_fx_visual()`, which reads the kernels' state and
feeds nothing back; the gate still holds that every sample and the whole rack
state are bit-identical with and without it. **[host]**

### Against rendered audio (the real rack, the real LED decision)

| Effect | Requested | Measured in the gate | |
|---|---|---|---|
| Echo | flash on actual repeats, decay with the tail | flashes at **255 → 187 → 118 → 63**, then dark | **[host]** |
| Filter | the filtered signal; opening and closing | tremolo 56..255, correlation with the rendered level 0.97; swept shut, the light falls at once | **[host]** |
| Distortion | transients; not near-static | steady tone **107**; a +10 dB accent every 400 ms flashes it to **208–230**, every accent | **[host]** |
| Stutter | on actual retriggers; perceptible when fast | one flash per retrigger; at the shortest fragment one per 4 retriggers (125 ms); not hidden by the echo | **[host]** |

**The distortion does not reach 255 on an accent** — the drive flattens
+10 dB to 6 or 7 at its output. Twice the resting brightness is what the
gate holds.

**Not done:** the filter's light does not read the cutoff position directly.
It shows the filtered signal, which falls as the filter closes on bright
material and does not on dark material. If that is not enough on the device,
tying the light's ceiling to the parameter is a small change.

**[hardware]** whether any of this reads as "musical". The gate proves the
levels; it cannot see an LED.

Preserved, and gated: stem activity, loop chase, reverse, scratch direction,
stationary indication, FX targeting, the latch indication.

---

## 8. Diagnostics

Counters only; printed once, after the session, with the other snapshots.
Nothing is logged during playback. **[source]**

`STSCR` is unchanged. The new line:

```
STSCR2 raw=F,B deb=F,B cmd=F,B stk=F,B vblk=F,B vpk=F,B trv=F,B rest= gov= scrub= rwmin=
```

Forward first, then backward. **Read left to right and stop at the first
zero.**

| Field | Counts | Thread | A zero here means |
|---|---|---|---|
| `raw` | rail decodes of that direction with FUNCTION down | control | the ADC never read that band — **input** |
| `deb` | debounced readings of it inside a session | control | it never settled — **input** |
| `cmd` | strokes commanded | control | no session — **gesture** |
| `stk` | strokes the audio thread took up | audio | the command did not arrive |
| `vblk` | blocks at a velocity of that sign | audio | **velocity** generation |
| `vpk` | largest velocity of that sign, Q16 | audio | (131072 = 2.0×) |
| `trv` | source frames the master lane actually consumed that way | audio | **render / storage** |

| Field | |
|---|---|
| `rest` | blocks at exactly zero |
| `gov` | blocks storage lowered |
| `scrub` | blocks under a scrub command |
| `rwmin` | least runway (frames) at a stroke's first block |

With `STSCR`'s `stall=`, `miss=`, `runmx=`, `sep=` (must be 0), `eof=`
(must be 0) and `g=…,S,…` (scrub transitions), that is every counter §12
asked for.

On a forward press that catches a sweep sample, `raw` backward increments
and `deb` backward does not. That is correct, and it is what §2 predicts.

---

## 9. Verification

### Gates — production code, linked unchanged

| Gate | Cases | Checks | |
|---|---|---|---|
| Master scratch | **19** | **4,157** | was 14 / 2,424 |
| Shared transport | 20 | 13,425 | |
| FX composition | 19 | 519 | |
| LED acceptance matrix | 14 | 393 | |
| LED composition (real rack) | 8 | 628 | |
| Reverse composition | 4 | 508 | |

All 49 host commands in the workflow pass locally.

### The new scratch cases, against §11

| You asked for | Case |
|---|---|
| Forward: physically realistic raw input; positive command; positive effective velocity; forward displacement; correct PCM; after stationary; straight after backward; alternating; no pitch or FX command | 6 — nine runs: three pitches × three rail readings, every press and release swept through the bands below |
| Musical response: brief presses; durations; neutral; accel/decel; bounded peak; no discontinuity; no hidden playback | 2 (the envelope, alone), 7 (through the control pass) |
| Waveform retracing | 10, 11 |
| Transient vs sustained: within resident data; approaching the edge; asymmetric stem residency; delayed storage; sustained both ways; bounded render work; no separation; no invalid reads | 3 (the governor, alone), 9 |
| Scrub: ≈750 ms; no premature activation; reset on turn and on rest; continuous position; release | 1, 8 |
| LEDs | LED matrix `case_st73`, LED composition case 6, FX composition (acknowledgement) |

Render work: at most **3 runs in a block** in a sustained scrub, 8 allowed;
12 in the randomised case with loops and seams. **[host]**

### One known imprecision, pre-existing, now exercised constantly

Above 1×, a run that ends on a sector join can leave the cursor one source
frame (21 µs) short of what its rate asked for (`st_rs_cursor.h`, the forced
frame; since st57). The position stays continuous — one sample's worth of
time-warp, identical on all four stems. st72 met it only at pitch > 0; st73
is above 1× on every stroke. The gate bounds it: the tape is never *ahead*
of the commanded position, never more than one frame short per fast run,
and a thousand turns drift less than 64 frames. **[host]** I did not change
the resampler to remove it — it is shared with pitched playback, which is
hardware-validated.

### Mutations — each proves the gate detects that defect

| Suite | Mutations | |
|---|---|---|
| Master scratch | **55** | was 35; 5 rewritten for st73, 20 new |
| LED composition | **30** | was 20 |
| FX composition | **29** | was 26 |
| Transport | 25 | |
| FX rack | 29 | |
| nine others | unchanged | |

The ones that matter most here:

| | Mutation | The gate says |
|---|---|---|
| SM-7 | forward is the song's own speed (**st72's defect**) | "the first block of a forward press is … the song was already at … — no faster" |
| SM-36 | every stroke is the drag | no peak |
| SM-37 | a stroke never runs down | "settles at the drag (131072, want 49152)" |
| SM-39 | backward at half forward's speed | "the mirrored command gave a different speed" |
| SM-45 | the scrub hold is 4 s again | "the device said four seconds was much too long" |
| SM-46 | the gesture reads the rail before the debounce | a forward press begins with a backward stroke |
| SM-12 | the scrub runs at 2× | "a scrub settles at −131072, want −98304" |
| SM-40 | the storage cap is ignored | "the target … is over the cap" |
| SM-50 | the runway is one stem's | one slow stem no longer slows the tape |
| SM-55 | no governor | stalls at the edge of memory |
| SM-57 | the governor does not watch during playback | "44 of 120 forward presses … opened under the sustained limit" |
| LM-24 | the hand takes the whole side row | effects vanish under the hand |
| LM-26 | the acknowledgement has no dark guard | one flash on the chase LED, not two |
| LM-30 | distortion is peak-relative again | steady tone at the top, accents add nothing |
| FC-28 | only a *change* of target is acknowledged | "the gesture is still answered" |

SM-57 found a real hole while I was writing it: the first version of the
check passed with the mutation in. A governor that only started counting when
the rocker went down held a third of forward presses at *exactly* the song's
speed for their first block — st72's defect again, briefly. The check now
requires every forward press from playback to open above 1.5×; the slowest of
120 is 1.85×.

---

## 10. Performance and safety

Measured on the linked image by CI:

| | st72 | st73 | |
|---|---|---|---|
| Binary | 133,444 B | **135,836 B** | +2,392 |
| RAM used | 224,606 B | **224,734 B** | +128 |
| RAM free | 37,538 B | **37,410 B** | floor 32,768 — **4,642 B clear** |
| `stem_audio_block` frame | 380 B | **380 B** | unchanged; stack 3072 B |
| `stem_render_run` frame | 228 B | **228 B** | unchanged |
| `st_fx_process_block` frame | 100 B | **100 B** | unchanged |
| FX, all four (cycles/frame of 1333) | 242.2 | **242.2** | unchanged |
| FX, worst single block | 541.8 | **541.8** | unchanged |
| `st_fx_visual`, worst, per frame | — | **1.72** | budget 3 |

The 128 bytes of new static RAM are the governor's three words, the
per-direction counters and the acknowledgement's three words. No buffer.
The audio thread's stack frames did not grow.

Per block, on the audio thread, **including ordinary playback with no hand
on the tape**: the runway — at most 24 atomic loads and pin lookups — and
one 32-bit divide. With no hand its answer is used by nothing. It runs then
so that it knows, when a stroke begins, how long the batch ahead has already
been on request (§9, SM-57). **[source]** Not measured on the M4.
**[hardware]**

At 2×: 512 source frames a block instead of 256 — two sector joins a block
instead of one every other block; 3 runs a block at most in the gate.

| st55 failure mechanism | st73 |
|---|---|
| Power-off inside a consumed branch | `power_hold_service()` above the pass, takes nothing from it — unchanged, pinned |
| Fader polling under FUNCTION | No fader read. **Still exactly 10 `ladder_read()` sites.** |
| Arming fell through to pitch/volume | Rocker withheld from its first raw sample — unchanged, and now tested with sweep samples |
| Four reversed heads | One signed velocity; no stem marked reverse — unchanged, pinned |
| Starved head left behind | One advance for the group; the governor now also slows all four for the slowest |
| Parking boundary | Clamping — unchanged |
| Read-ahead aliasing | Whole-batch requests — unchanged |

**The streamer at saturation cannot take the control loop with it.** It runs
at the same priority as `main()` and yields once per read, so the control
pass — and with it the power hold and the FUNCTION release — runs at least
every read. **[source]** A scrub that asks for more than the CPU has costs
the streamer, and through the governor, the scrub's speed. Nothing else.

---

## 11. Build identity

| | |
|---|---|
| Build tag | `st73` (boot banner `STEMTAPE BUILD st73`) |
| Commit | `7db38e39c3d2042787c49c1443ff8d94759320c7` |
| Binary | 135,836 B |
| SHA-256 | `06b281447cb930010ea3afc66c32aece2f7f1f3accb47c871f73d0749d78b2d3` |
| RAM | 224,734 B used, 37,410 B free |
| CI | run 47536851609 — four jobs green, 85 steps in the firmware job, first run |

The commits, in order, each reviewable on its own:

| Commit | |
|---|---|
| `24609fe` | docs: the st72 hardware result (61/64), recorded |
| `a85746c` | the stroke, the governor, the per-direction diagnostic, and the scratch gate |
| `96f1c66` | the lights: the acknowledgement and the effect lights |
| `37b3e9f` | the mutations, the wiring check, the CI steps |
| `7db38e3` | this document — **the st73 image is built from here** |

CI runs on the branch tip. `a85746c` and `96f1c66` are not CI-green on their
own: the wiring check and the workflow's case list that describe them arrive
in `37b3e9f`. The firmware sources do not change after `37b3e9f`.

CI's own gate output, for the record: scratch gate 19 cases / 4,157 checks;
all 55 scratch, 30 LED and 29 FX-composition mutations compile and turn
their gate red; the other eleven suites unchanged and red.

---

## 12. Hardware acceptance — focused

Flash st73. **st71 (`d034401`) is the validated fallback; st72 (`ec50d57`)
is the partial checkpoint.** In priority order. Please attach the console
*after* the session and send `STSCR`, `STSCR2` and `XPORT` — st72 came back
without them and that cost a cycle.

### A. Safety — first

1. Song playing. FUNCTION alone, 5 s → off. Power on.
2. FUNCTION + rocker briefly, release the rocker, keep FUNCTION → the tape
   stands; at 5 s, off. *Intended.*
3. FUNCTION held, alternate the rocker 20 s → stays on.
4. Release FUNCTION from forward, backward, rest and scrub → normal playback
   every time.
5. No phantom solo or mute. FUNCTION alone changes nothing audible.

### B. Forward — the defect

6. **FUNCTION + rocker forward.** You should hear the tape *thrown* forward
   — a fast chirp — then settling to slower than the song. If you hear
   nothing: send `STSCR2`. That is the test.
7. Forward from rest (after a backward push, rocker released, then forward).
8. Backward, then forward with no pause.
9. Does forward answer like backward? Same push, same size of movement?

### C. Feel

10. **Short taps.** A brief chirp each, then silence.
11. **Fast alternation.** Back-and-forth articulation. *Note any dragging at
    the turns — that is the governor (§4) — and any gaps, which should not
    happen.*
12. **Long press, under 750 ms.** Throw, then it runs down.
13. **Stationary.** Rocker at rest: dead still, nothing playing underneath.
    Release FUNCTION: carries on from there.
14. Latency: does the first touch feel connected?
15. Clicks at the turns? At 1.0× per block the slope changes twice as fast
    as st72's.

### D. Scrub

16. Hold one direction. At ¾ s it should accelerate — not jump — to clearly
    faster than the song. Both ways.
17. **Is 1.5× enough?** If not, §5 is the conversation to have.
18. Is it steady? With all four effects latched it may breathe, or run
    slower. `gov=` says how often.
19. Alternate for 15 s: it must never scrub.

### E. Lights

20. Overlay open. FUNCTION + a Track, hold ~1 s, release → **two flashes on
    that Track LED.** With a loop running, on the chase's LED too.
21. FUNCTION + Track *tap* (latch), and a double tap (reverse): **no**
    flashes.
22. Each effect: does its light now move with the sound? Echo: each repeat
    dimmer. Distortion: flashes on notes. Stutter: visible when fast.
23. Latch an effect, shut the overlay, scratch: S2/S3 still show the effect;
    S1/S4 show the hand.

### F. Regression — what st72 got right

24. Backward moves the whole track, four stems together, no layering.
25. Pitch at −7, 0, +2.5: scratch at each, pitch unchanged afterwards. *The
    scratch is now the same speed at every pitch. That is intended.*
26. Latched loop: scratch back through loop start → wraps to the end.
27. One stem reversed, then scratch; release reverse under the hand.
28. All four FX latched, then scratch.
29. Song start and song end under the hand.
30. Momentary and latched loops, ordinary playback, volume, solo.

---

## 13. What I do not know

| | |
|---|---|
| Whether the forward *input* path works on the device | **[hardware]**. Source and circumstantial evidence say yes. `STSCR2` will say. |
| Whether a stroke feels like vinyl | **[hardware]**. The shape is a design; the constants are first guesses and are all in one place. |
| Whether 1.5× is reached with effects running | **[hardware]**. The model says 96% of the CPU with all four. The governor makes the failure a slower scrub. |
| What the audio thread costs at 2× | **[hardware]**. Not modelled. |
| Whether the governor's easing at turns is audible as drag, and whether that is acceptable | **[hardware]**. |
| Whether a turn clicks at 1.0× per block | **[hardware]**. Position is continuous; the slope changes faster than st72's. |
| Whether the new light map reads better | **[hardware]**. |
| Whether the 40 ms dark guard on the acknowledgement is too much | **[hardware]**. Remove it and the chase LED shows one notch. |

### Limitations

* **2× continuous four-stem scrub is not available** on this read path (§5).
* **Above 2× is not available at all** without a resampler change (§4).
* A stroke into tape that is not in memory does not reach its peak (§4).
* A governed scrub breathes at the batch rate (§5).
* Forward presses can be recognised up to 16 ms later than backward ones
  when a sample lands on the rail's sweep (§2).
* The filter's light does not read the cutoff directly (§7).
* Above 1× the tape can fall one source frame short per sector join (§9).
* Everything st72 listed still applies: a playing stem song is required; a
  reversed stem keeps its direction under the hand; a stationary hand powers
  off at 5 s; no stem-fader scratch.

---

## 14. Recoverable checkpoints

| Build | Commit | |
|---|---|---|
| st68 | `a4901aa` | shared transport |
| st69 | `3f00538` | FX rack |
| st70 | `0731bad` | control composition |
| st71 | `d034401` | **hardware-validated baseline, 50/50** |
| st72 | `ec50d57` | master scratch — partial hardware checkpoint, 61/64 |
| st73 | `7db38e3` | master scratch corrected — awaiting hardware |

---

## 15. Hardware result

**st73 is a partial hardware checkpoint. Master scratch is not musically
accepted.** Recorded as reported by the owner after physical testing; nothing
in this section was measured by me. Written observations take precedence over
individual boxes.

| | |
|---|---|
| Build | st73, commit `7db38e39c3d2042787c49c1443ff8d94759320c7` |
| Binary | 135,836 B, SHA-256 `06b281447cb930010ea3afc66c32aece2f7f1f3accb47c871f73d0749d78b2d3` |
| Checklist | **36 of 54** |
| Subjective scratch quality | **2 / 10** |
| Serial diagnostics | **none collected** |

| Category | Result |
|---|---|
| Forward scratch correction | 3 / 6 |
| Genuine vinyl scratch feel | 3 / 10 |
| Sustained scrub | 8 / 8 |
| FX target confirmation | 8 / 8 |
| Musical FX LEDs | 3 / 9 |
| Composition and safety | 11 / 13 |

Two all-four-FX scratch and scrub tests were not practically performed: the
procedure I wrote asked for a gesture a pair of hands cannot make. They are
**not** functional failures, and the fault is the procedure's.

### What held

* Forward and backward both produce audible strokes. No layered audio, no
  clicks, no crackle, no dropout.
* Release resumes from the manipulated position.
* The scrub: 750 ms and 1.5x are accepted.
* The two-flash target acknowledgement works.
* The stutter's retrigger light.

### What did not

| | Observation |
|---|---|
| **The sound** | A horn, a turbo engine. Not a vinyl scratch. Short gestures are not recognisable scratches; rapid alternation is not scratching; acceleration and deceleration do not sound natural; not fast enough, not responsive enough; gesture length gives no satisfying variation; repeated strokes are not consistent. |
| **Forward scrub** | Slows the song down before it speeds up. |
| **Loop scratch** | Appears confined to one subdivision -- one chase LED to the next. |
| **Target acknowledgement** | Only visible after the buttons are released. Selecting the same stem again should return to master. Entering FX mode should default to master. |
| **FX mode LEDs** | Dark until an effect is triggered. Filter, echo and distortion still not reactive enough. |

### What this says about section 3

The stroke -- thrown to 2x, running down to 0.75x -- was a pitch contour the
firmware played on every press, whatever the hand did. That is the "predeter-
mined sound envelope" and it is what a horn is. `stem-tape-scratch-st74.md`
has the diagnosis and the replacement.
