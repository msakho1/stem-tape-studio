# Stem Tape st72 — master scratch: a hand on the tape

st71 is the hardware-validated baseline (50/50, `docs/stem-tape-loop-st71.md`
§11). st72 adds one thing to it: **FUNCTION + rocker moves the tape.**

§1–§15 were written before the build ran on the device, and are left as they
were written. **§16 is the hardware result**, and where it disagrees with
anything above it, §16 is right. Every claim in §1–§15 is marked with what
kind of claim it is:

| Mark | Meaning |
|---|---|
| **[source]** | Read directly off the production source; a CI wiring check pins the text. |
| **[host]** | Demonstrated by a host gate that links the production code unchanged. |
| **[model]** | A figure produced by the gates' *modelled* storage or by arithmetic on measured constants. Not a measurement of this build. |
| **[hardware]** | Not known until the device says so. |

---

## 1. What it is

FUNCTION is a hand resting on the tape. While it is down, the rocker moves the
tape: one way, the other way, or — rocker at rest — not at all.

The four stems are one tape. What moves is the **one position the shared
transport already owns** (st67), at one signed velocity. Nothing is
synthesised, nothing is layered over playback, there is no second stream and
no second rack: the sound is the song's own PCM read at a signed speed, and
whatever the FX rack is doing, it does to that. **[source]**

| | |
|---|---|
| Rocker up, FUNCTION held | tape forward at the song's own rate |
| Rocker down, FUNCTION held | tape backward at the song's own rate |
| Rocker at rest, FUNCTION held | tape **stationary** — no playback underneath |
| Up/down alternated | scratching |
| One direction held 4 s | scrub: glides up to the storage ceiling (§5) |
| FUNCTION released | normal playback **from wherever the tape now is** |

FUNCTION alone does nothing: with the rocker at rest and no session open, the
position, the fraction and the storage reads over three seconds are bit for
bit what they are without it. **[host]**

---

## 2. The st55 failure, and what stands in its place

`docs/postmortems/2026-09-scratch-series.md` is the record. I re-read it
against the current code before writing any of this.

| st55 (postmortem §) | Architectural cause | st72 |
|---|---|---|
| Power-off lost; device stuck on until the battery drained (2.1) | The gesture asserted `function_consumed` continuously, and the shutdown timer lived in the branch that flag gates | **Eliminated by st56–st61, and kept.** `power_hold_service()` runs first in every pass, above every dispatcher, and takes no output of the scratch module — pinned by wiring check L. A resting hand powers the device off at 5.000 s (§9). **[source][host]** |
| Phantom Vocal solo; volume and pitch firing under the gesture (2.2) | Arming fell through to the Looper's decode | Under FUNCTION on a stem song a rocker reading is withheld from every other consumer from its first raw sample. No Track or fader is involved in the gesture at all. **[host]** |
| Excessive control polling; streamer starved (2.3, 2.4) | All four faders converted every pass while FUNCTION was held (14–16 conversions/pass) | **The feature samples nothing.** Its inputs are the FUNCTION pin and the pass's one existing decode of the Volume/rocker rail. `main.c` still has exactly 10 `ladder_read()` call sites, the st71 count; a session's pass performs the same three conversions as a pass with FUNCTION up. **[source]** |
| Crackling, storage starvation, "slowed to zero and stayed there" (2.5, 2.8) | Forward read-ahead `n+1..n+3` and reverse `n−3..n−1` aliased slot for slot on the 6-slot ring; every sign change redirected the producer before either read was used — a livelock | Whole-batch requests in the direction of travel. The batch being played is in the window of both requests, so a turn can cost at most the *other* neighbour: one read per stem, for sectors the head is then walking into (§7). **[host]** |
| Isolated/layered scratch; stems left behind; transport instability (2.6, 2.7) | Master scratch reversed four heads and gave each the same rate; each advanced by its own consumption, and a starved head stood still while three moved on | **One signed velocity, one position.** No stem is marked `reverse` to make the tape go backward; backward is one retreat taken from the master lane and applied to every forward-role stem whether it is resident or not. **[source][host]** |
| Song restarted from the top (2.9) | A parking boundary (`START_OF_SONG`), right for a stem left in reverse, reused by a momentary gesture | A clamping boundary: the tape stops under the hand on frame 0 and on the last frame, stays PLAYING, and plays on when the hand turns away. **[host]** |
| ~100 ms to a full reversal (2.10) | An 80 ms ramp chosen by analogy | Nominal speed to standstill in two audio blocks (10.7 ms), full reversal in four (21 ms) — §5. The **control** latency is not solved; see §5 and §13. |
| Fader jitter armed a stem scratch (2.7a) | A speed-only gate on four continuously polled rails | Not applicable: there is no fader scratch in st72. |

**Not carried forward:** the st55 scratch source was reverted (`51a97ee`) and
none of it is used. `st_scrub.c` remains present and unlinked, as before.

---

## 3. Architecture

Two small state machines in `src/st_scratch.h`, and the transport.

```
 control thread, every pass                     audio thread, every block
 ───────────────────────────                    ─────────────────────────
 FUNCTION pin ─┐                                 g_stem_scr_cmd (one word)
 rocker (AIN1) ┴─ st_scr_ctl_service() ──────►   st_scr_xport_block()
                  session / dir / scrub             │  one signed velocity v
                                                    ▼
                                         rate = |v|,  xdir = sign(v)
                                                    │
                          ┌─────────────────────────┴───────────────────────┐
                          │ st_transport.h — the same calls, in the same     │
                          │ order, that ordinary playback makes              │
                          │   st_xport_turn()      re-spell the cursor       │
                          │   st_xport_want()      which batch to fetch      │
                          │   st_xport_bounds()    run length, either way    │
                          │   st_xport_commit()    ONE advance or retreat    │
                          └──────────────────────────────────────────────────┘
```

With no session `st_scr_xport_block()` returns false, the rate is the
transport's own, the direction is +1, and nothing in the block differs from
st71. **[source]** All 48 pre-existing host builds in the workflow still pass
on the st72 sources, including the full-playback hash gate. **[host]**

### Position and velocity

* **Position** — the master's integer song frame and its Q16 resampler
  fraction: the same two numbers the shared transport has kept since st67.
  Scratch adds no position of its own.
* **Velocity** — one signed Q16 number per audio block (65536 = nominal),
  audio-thread-only. It is exactly 0 at rest: `st_rs_rate_clamp()`, which
  turns 0 into "slowest possible forward", is deliberately not applied, so
  the tape does not creep. Ten seconds at rest leaves frame and fraction
  unchanged and consumes no tape. **[host]**
* **Direction of travel** is a property of the *transport*, not of any
  stream. `st_stream_t.reverse` keeps its single meaning — "this stem is
  independent" — so the invariant, the underrun policy and the master search
  are untouched while the tape goes backward under them. **[source]**

### Interpolation, and turning round without losing place

The cursor is (frame at the cursor, fraction travelled towards it from the
frame behind), and "behind" is in the direction of travel. The same audible
point therefore has a different spelling each way:

```
forward    x = P  − 1 + f
backward   x = P′ + 1 − f′
```

`st_xport_turn()` converts one into the other: `P′ = P ∓ 1, f′ = 1 − f`, or
`P′ = P ∓ 2, f′ = 0` when the cursor stands exactly on a frame. Both are their
own inverse.

* A thousand random direction changes, with rests, at 0 and −5 half-steps: the
  final position equals the sum of what was rendered **to the Q16 unit**.
  **[host]**
* Back N blocks then forward N blocks returns to the starting frame *and
  fraction* exactly at 0, −3 and −12 half-steps. **[host]**
* Above 1× the pre-existing resampler can drop one whole frame at a sector
  join (its forced-frame corner, in the code since st57, both directions).
  That bounds a round trip at +5 to one frame per join walked rather than
  zero. It is not introduced by scratch and I did not change it. **[host]**

One approximation, stated: on a turn with a non-zero fraction the carried
"frame behind" is the wrong frame and is re-primed from the tape, so for the
few output frames the cursor takes to reach its next source frame the output
holds that frame instead of gliding to it. The error is under one source
frame, at the instant the velocity passes through zero, and the *position*
stays exact. **[source]** Whether it is audible is **[hardware]**; I expect
not.

---

## 4. Engagement, rest, release

| Event | What happens | |
|---|---|---|
| FUNCTION down | Nothing. | **[host]** |
| Rocker pressed with FUNCTION already down | Session opens. The velocity starts **from what the tape was doing** and slews to the target: no seek, no beat snap, no restart, no gain change. | **[host]** |
| Rocker was already down when FUNCTION arrived | Not a scratch — that press was a pitch click. Release and press again under the same FUNCTION hold and it is. | **[host]** |
| Rocker at rest | Velocity slews to exactly 0 and stays there. Output holds the last interpolated value (a stopped tape), so there is no click stopping or restarting. | **[host]** (the click claim: **[hardware]**) |
| Direction change | Velocity slews *through* zero; the position never jumps. | **[host]** |
| FUNCTION up | Session ends on that control pass, unconditionally. Velocity slews back to the transport's own rate and the hand lets go on the block it arrives. Position is wherever the hand left it: no catch-up, no seek back, no snap. | **[host]** |
| Rocker still down when FUNCTION comes up | The rest of that press is withheld — it does not become a pitch step. | **[host]** |
| Song stops, ends, or is replaced | Session ends; the audio thread's state is cleared and the cursors returned to the forward spelling. | **[source]** |

Per-block position change was checked against the largest velocity allowed on
every block of an engage → backward → rest → forward → backward → release
sequence at 0, −7 and +5 half-steps: no block moved the tape further than any
velocity permits, i.e. nothing seeks. After release 200 blocks travel exactly
`rate × 256 × 200` Q16 at 0 and −7. **[host]**

**Pitch** is not touched by a session and cannot be changed during one (the
rocker is the tape's). The scratch speed is the pitch rate, applied once — at
−7 the backward velocity is exactly `−rate(−7)`, not its square. After release
the rate is bit-identical to the pitch rate. At exactly unity the cursor then
snaps to the frame boundary (under one sample), as it does after every
spin-up, to restore the bit-exact 1:1 path. **[host]**

---

## 5. Speed, scrub, and the limit I did not take

| | Velocity | |
|---|---|---|
| Scratch | ± the song's own rate (pitch and slow mode) | **[host]** |
| Scrub — one direction held 4.000 s | ± **1.1554×** | **[host]** |
| Slew | 0.5× nominal per audio block (5.333 ms) | **[host]** |
| Scrub climb | 1/64 nominal per block (≈53 ms from 1× to the ceiling) | **[host]** |

**You suggested up to ±2× for the scrub, subject to demonstrated feasibility.
It is not feasible and I did not implement it.** Four stems at 2× need four
3-sector reads every 15.9 ms; at the measured read cost
(`us = 650 + 159·blocks`, ×1.43 during playback = 3.66 ms each) that is 92% of
wall time before the audio thread renders anything. **[model]**

The ceiling used is the one `st_pitch.h` already derives from the eMMC read
path and that the pitch control has always had: +2.5 semitones, 1.1554×. It
is the **same constant** (`st_pitch_ceiling_q16()`), so the hand can never ask
for a rate the rocker's pitch could not. Consequences:

* at pitch 0 the scrub is 15.5% faster than the scratch — audible, modest;
* at pitch +2.5 scratch and scrub are the same speed;
* the scrub count restarts on any direction change and on rest, so
  alternating never becomes a scrub however long it goes on. **[host]**

Backward at 1.1554× on four stems has never run on the device. **[hardware]**

### Response

Measured in the gate through the real control pass: rocker down → first audio
block under the hand, **4 blocks (21 ms)**; standstill two blocks later; full
reversal three blocks after the first. **[host]** The composition is 16–24 ms
of rocker debounce (three agreeing 8 ms passes — the constant every consumer
of that rail uses, validated on hardware), up to one block to be picked up,
then the slew.

The postmortem's target was under 10 ms finger-to-audible. **st72 does not
meet it**, and the reason is the debounce, not the audio path. I did not lower
it: AIN1's own notes record spurious readings from single samples, and the
postmortem's rule is that filtering is tuned from measured noise, not guessed.
That measurement does not exist.

To get the debounce down to 24 ms at all I changed one cadence: FUNCTION held
alone over a *playing stem song* now sleeps 8 ms instead of 25. Every timer in
that branch reads the clock, and the pass performs the same three ADC
conversions at the same rate as a pass with FUNCTION up. **[source]** This is
FUNCTION dispatch, which the postmortem classes as high-risk; it is on the
hardware list (§11).

---

## 6. Loops, reverse, FX, lights

### Loops

* The window is not moved by engaging, turning or releasing. **[host]**
* Going forward under the hand the tape wraps at loop end as always. Going
  backward it lands on loop start and wraps to the window's **last frame**,
  through the same seam fade. Across 7.5 s of backward laps, momentary and
  latched, at 0, −5 and +5: every backward wrap landed at the top, the tape
  covered the whole window, and was never outside it. **[host]**
* The boundary, not the fade's countdown, ends a backward lap — checked with
  the rate changing in and out of scrub across 42 laps. **[host]**
* A turn standing exactly on loop start, or on the last frame, stays inside
  the loop. **[host]**
* Release inside a loop carries on from the manipulated position; the laps
  that follow are exactly one loop long. Releasing the *loop* with the tape
  at rest does not move the tape. **[host]**
* FUNCTION + Volume with the tape at rest still resizes the loop. **[host]**
* A loop engaged while the tape is going backward does not capture a tape
  that is already below it; the tape enters when it comes forward. **[host]**

**Unavailable combinations:**

* *A hand inside a momentary loop.* PLAY held + FUNCTION is the latch gesture,
  and it is the latch gesture whatever FUNCTION goes on to do — so the loop is
  latched from the moment the hand arrives. That is existing behaviour, kept.
* *Resizing while the rocker is pressed.* Volume and the rocker share one
  ladder, which reports one state. Resize with the tape at rest.
* *FUNCTION + PLAY tap (slow mode / snap home) during a session* is not
  serviced; the press belongs to the tape.

### Reverse

A stem the player has reversed **stays independent and stays reversed**. It
shares the hand's *speed* — it slows, stops and restarts with the others — and
keeps its own direction and its own position. It is never the master; the
hand does not turn it; reverse can be engaged and released under the hand, and
a release rejoins the master's position and fraction exactly. Nothing discards
the reverse state. **[host]**

What this is not: a physically "tape-true" reversed stem, which would run
*forward* while the hand moves the tape backward. That needs a head that is
both independent and forward — a head architecture that does not exist and
that I did not invent for this build.

### FX

The rack is untouched and is told nothing about the scratch: it is still
prepared from the pitch, not from the hand's velocity, and no `st_fx_*` call
site names any scratch state. **[source]** It processes whatever the transport
renders, so it processes the manipulated audio; its echo and stutter clocks
run on output time and are not reset by a turn. **[source]** What that sounds
like is **[hardware]**.

Latches and the target are unchanged by a session and still work under one.
**[host]**

### Lights

A layer in the st71 architecture, on the **side row**, for as long as the hand
is on. It shows what the *audio engine* says the tape is doing — published per
block from its own velocity — not what the rocker is asking for.

```
held still          . # # .        (dimmer)
forward             . . # .
forward, scrub      . . # #
backward            . # . .
backward, scrub     # # . .
```

The Track row is untouched. The loop chase is the beat index of the one
authoritative song frame, so it runs backward when the tape does and stands
still when the tape does, with no clock of its own. **[host]** The side row's
physical left/right direction has never been hardware-confirmed (carried
caveat), so "backward" may appear on the other side. **[hardware]**

After 400 ms of a resting hand the side row is replaced by the familiar
power-off countdown (§9).

---

## 7. Storage

### Geometry — unchanged

One stem's sector is 2,048 bytes, 510 frames, 10.625 ms. Each stem has a
6-slot direct-mapped ring (49,152 bytes for the four) refilled 3 sectors at a
time. **No buffer was added.** The postmortem's own remedy for aliasing was a
7-slot ring, which rounds to 9 with batches of 3: +24,576 bytes against a
margin of 4,898. Not available, and not needed.

### Why a turn is cheap

The ring holds two batches: the one being played and one neighbour. Forward
the neighbour is the batch above; backward, the batch below. The batch being
played is inside the window of both requests, so turning round never puts it
at risk. **[source]** Wiggling inside one batch for 100 turns: no stalled
block. **[host]**

Three refinements, each of which the gate goes red without:

1. **Ask where the hand is taking the tape.** The velocity passes through zero
   over two blocks; storage is told the new direction as soon as the *command*
   changes, not when the velocity's sign does. A guard (256 frames) keeps this
   from giving up a batch the tape could still coast into.
2. **At rest, keep the nearer neighbour.** Which way the next push goes is
   unknown; the far side then has at least half a batch of tape to arrive in.
3. **Backward through a loop's entry pin, fetch the top of the loop.** Without
   it every backward lap stalls 3–6 blocks. **[model]**

### Read demand

All **[model]** — the gates' streamer calls the real producer and completes
each read after the measured cost; it is not the eMMC.

| Pattern | Reads/s | Stalled blocks |
|---|---|---|
| Ordinary playback, 1× | 125 | 0 |
| Backward, 1×, 12 s | 125 | 0 |
| Backward at the ceiling, 12 s | 145 | 0 |
| Alternating every 63 ms (16 turns/s) | 141 | 0 of 2,800 |
| Alternating every 127 ms | 132 | 0 of 2,800 |
| Alternating every 31 ms (faster than the debounce passes) | 156 | 0 of 2,800 |
| Human-shaped: pushes of 27–400 ms, rests | 104 | 70 of about 120,000 (0.05%) |

The worst case a debounced rocker can produce stays at or under the demand
maximum pitch already makes (145 reads/s, about 53% of wall time). Scratching
costs *fewer* reads than playing, because the tape spends time slowing down.

Without refinements 1 and 2 the human-shaped figure is 1.4–2.2% of blocks
stalled, roughly 25× worse. **[model]**

A command flipped every 10.7 ms — which no debounced rocker can produce — does
stall (102 of 1,200 blocks) but plays no wrong audio, separates nothing, and
releases immediately. **[host]**

### Underrun

Unchanged policy, both directions. A stalled block moves nothing, so it cannot
skew. With one stem's storage dead for 600 ms going backward, the other three
play on after the patience window and the dead stem returns in place; with all
storage dead, forward, backward and at rest, the tape does not move — and
FUNCTION up still ends the session within 12 blocks. **[host]** Invalid or
stale data is never rendered: every rendered sample in the gate is checked
against the tape at its cursor. **[host]**

---

## 8. Controls

### Gesture map

Unchanged unless marked.

| Gesture | Action |
|---|---|
| PLAY tap | play / pause |
| PLAY hold 450 ms | momentary loop |
| PLAY held + FUNCTION | latch the loop |
| PLAY tap in a latched loop | release it |
| PLAY or FUNCTION held + Vol± (loop running) | resize, one division per press |
| Rocker | pitch ±½ semitone (double-click: 1) |
| FUNCTION + PLAY ×1 / ×2 | slow / snap home |
| Vol± | master volume |
| Vol chord | FX overlay (FUNCTION at chord start: GLOBAL scope) |
| Track hold | solo (overlay shut) / effect (overlay open), also under PLAY |
| Effect held + Vol± | that effect's parameter |
| FUNCTION + Track ×2 within 450 ms | reverse toggle |
| FUNCTION + Track ×1 | latch (overlay open) |
| FUNCTION + Vol± (overlay open, no loop) | FX target walk |
| **FUNCTION + rocker** | **master scratch — CHANGED** |
| **FUNCTION + Track held ≥ 600 ms (overlay open)** | **that stem becomes the FX target — NEW** |
| FUNCTION 5 s alone | power off |

### The two changed mappings

**1. FUNCTION + rocker.** st70 made this the FX target walk (overlay open); it
was inert otherwise. It is now master scratch everywhere a stem song is
playing — in FX mode exactly as outside it, as you asked. On a *stopped* stem
song it does nothing (previously it reached the Looper's chop surface, which
had no audible effect on a stem song but wrote slot metadata).

**2. FX target while a loop runs.** The rocker walk existed because FUNCTION +
Volume belongs to a running loop. It needed a new home that a loop does not
own.

My first choice was "effect held + rocker", beside "effect held + Volume".
**I withdrew it**: the st70/st71 composition gate pins *rocker with an effect
held = pitch*, and you required rocker pitch unchanged. The gate caught my
change; it was right.

What shipped: **FUNCTION + a Track held ≥ 600 ms selects that stem directly**
(Track 3 → stem 3), on release, overlay open, STEM scope. It takes nothing
away: a press shorter than 600 ms is still the latch tap or half of a reverse
(two taps of a reverse are each over within 450 ms of the other), and with the
overlay shut a long press is exactly what it was. It works whether or not a
loop is running, and under a scratch session. **[host]**

One real cost: with the overlay open, a FUNCTION + Track press held past
600 ms no longer latches. Latching is a tap.

### Not changed

Loop resize, reverse, latch, master volume and rocker pitch behave as in st71
— the st71 gates for each pass unmodified apart from the two cases that named
the old rocker walk. **[host]**

---

## 9. Power and safety

* **Manual power-off stays available.** `power_hold_service()` is the first
  thing in every control pass and reads the FUNCTION pin and the two ladders.
  It is not handed the session, and its body names no scratch state.
  **[source]**
* A rocker held is another control down, so the hold clock does not run while
  the tape is being moved: 20 s of scratching never powers off. **[host]**
* **A hand resting on a stationary tape is FUNCTION alone, and after 5.000 s
  the device powers off — with a session open.** This is deliberate: the
  postmortem's rule is that no feature may consume, mask, delay or reset the
  long hold. The countdown is drawn from the same clock after 400 ms so it is
  visible coming. **[host]** for the timing; the drawing is **[source]**.
* So the practical limit on holding the tape still is under 5 s. Nudge the
  rocker, or let go.
* The FUNCTION press of a session is spent *musically*: its release is not a
  tap-tempo tap and does not reach FUNCTION + PLAY, the bank jump or the chop
  surface. **[host]**
* Storage starvation cannot hold a session open: the velocity state advances
  on every block whether or not the block rendered. **[host]**
* Every session has a deterministic exit: FUNCTION up; the song stopping,
  ending or being replaced. **[host][source]**
* Transfer mode, the bootloader combination (off, hold Track 1 + Track 4,
  insert USB) and idle shutdown are untouched.
* No ADC conversion and no rail manipulation was added. **[source]**

---

## 10. Realtime and memory

**Render work is bounded.** Most render runs in one block across every scratch
case, including the randomized one: **14**; the gates fail above 16. At a song
edge and at rest a block is one run. **[host]**

**The render path is the validated one.** Four stems going backward are one
cursor and take the shared-cursor walk pitched playback has used since st65 —
the gate fails if they fall onto the per-lane path. **[host]** I generalised
that predicate from "all forward" to "all one direction"; its own mutation
gates still pass. Its cost on the M4 going backward is **not measured**.
**[hardware]**

Per block the feature adds one velocity update, one modulo for the storage
hint, and a four-entry publication loop. **[source]**

**Memory.** No buffer; about 150 bytes of state and counters. Flash, RAM, free
RAM, margin above the 32,768-byte floor and the stack frames are in §12, from
the CI build.

---

## 11. Diagnostics

One line, `STSCR`, printed with the others after the listening test. Nothing
is logged during a session. `STLP`, `STLAD`, `STFX` and `XPORT` are unchanged.

```
STSCR g=E,R,T,S,C a=E,R,B v=cmd,eff,max pos=eng,rel sep=N miss=N stall=N
      runmx=N turn=N bwrap=N edge=N eof=N
```

| Field | Meaning |
|---|---|
| `g=` | the **gesture**: sessions opened, closed, direction changes, scrub transitions, FUNCTION + rocker presses that could not be a scratch |
| `a=` | the **audio thread**: sessions taken up, handed back, blocks under the hand |
| `v=` | last commanded / last effective / largest velocity, Q16 (negative = backward) |
| `pos=` | master frame at the last engagement / release |
| `sep=` | **must be 0** — largest separation of the forward stems |
| `miss=` `stall=` | residency misses and stalled blocks under the hand |
| `runmx=` | most render runs in one block under the hand |
| `turn=` `bwrap=` | cursor turns; loop wraps taken going backward |
| `edge=` `eof=` | runs held at a song edge; `eof` **must be 0** |

---

## 12. Verification

| Gate | Result | |
|---|---|---|
| `test_scratch_gate.c` (new) | 14 cases, 2,424 checks | **[host]** |
| scratch mutations (new) | 35 of 35 turn it red | **[host]** |
| `test_transport_gate.c` | 20 cases, 13,425 checks — unchanged count | **[host]** |
| `test_fx_compose_gate.c` | 19 cases, 511 checks; 26 mutations | **[host]** |
| LED acceptance matrix | 13 cases, 297 checks | **[host]** |
| Wiring check, new section L | 14 properties of `main.c` and the control pass | **[source]** |
| All 49 host builds in the workflow | pass | **[host]** |
| All 14 mutation scripts | no holes | **[host]** |

The scratch gate links the production gesture, control pass, transport,
stream, mailbox, cursor and power-hold code unchanged. What it *models* is the
storage, the tape, the rails and time; `main.c`'s call order is transcribed
and pinned by the wiring check.

The mutations are your list, plus the postmortem's: independent integration
(a stem moving only when resident), wrong signed movement, the cursor not
re-spelled, fraction dropped on a turn, double rate scaling, playback hidden
under a resting hand, a release that seeks to the engagement position, a wrong
loop wrap, a loop with no floor, a turn stepping out of a loop, an unheld song
edge (256 runs a block), running off the end, three storage-request faults,
the ring given away on a turn, four cursors instead of one, FUNCTION alone
engaging, rocker-first engaging, a stopped song engaging, a lost release on
each thread, two gesture leaks, two wrong scrub activations, a parking start
of song.

Two things the mutation run taught me, both fixed before this build:

* I had written a second, backward path into the loop backstop. It could not
  be reached, and it masked a wrong target in the seamed wrap — each hid the
  other. I removed it rather than keep code no test can see.
* My first storage test of "a turn inside a batch costs nothing" was wrong
  about its own geometry (the pushes left the batch). Corrected.

### Build identity

From CI run `47480829211` (all four jobs green: `build`, `stemtape-m0`,
`stemtape-player` — 85 steps — and `release-report`). These are the image's
own figures, not estimates.

| | st72 | st71 | Δ |
|---|---|---|---|
| Tag | `st72` | `st71` | |
| Commit | `ec50d5786bcd0492a3515e91c41e9c139ddd9131` | `d034401` | |
| Binary | **133,444 B** | 129,196 B | +4,248 |
| SHA-256 | `35f8618d49567757c5dac852bb327ab4d2487c71aebebcb113085187afef6275` | `f24886bd…8de3` | |
| RAM used | 224,606 B | 224,478 B | +128 |
| RAM free | **37,538 B** | 37,666 B | −128 |
| Margin above the 32,768 B floor | **4,770 B** | 4,898 B | −128 |
| `stem_audio_block` stack frame | 380 B | 332 B | +48 |
| `stem_render_run` stack frame | 228 B | 228 B | 0 |
| `st_fx_process_block` stack frame | 100 B | 100 B | 0 |
| FX cost, all four / worst block (cycles per frame) | 242.2 / 541.8 | 242.2 / 541.8 | 0 |

The RAM floor holds. No buffer was added: the 128 bytes are the gesture
state, the velocity, and the counters behind `STSCR`.

The audio thread's stack is 3,072 bytes and its high-water mark has never
been measured on the device (the RAM inventory says so). The audio block's
frame grew by 48 bytes. The diagnostic print already reports unused audio
stack; please include that line with the others. **[hardware]**

The commits, in order:

| Commit | |
|---|---|
| `3b6871f` | docs: st71 recorded as the hardware-validated baseline |
| `c306ccb` | the shared resampler cursor accepts one direction, either direction |
| `1935049` | stream primitives: `retreat_position` (clamping) and `nudge` |
| `54fc525` | the pitch ceiling as an accessor |
| `5984a2e` | the LED scratch layer |
| `0cd063f` | **master scratch**: the velocity, the transport, `main.c`, the FX target |
| `ec50d57` | the scratch gate, its 35 mutations, the CI step — **the st72 image** |

---

## 13. Hardware acceptance

Flash st72. st71 is the fallback. In priority order.

### A. Safety first — do these before anything else

1. **Power-off, plain.** Song playing. Hold FUNCTION alone 5 s → off. Power
   on.
2. **Power-off from a resting scratch.** Playing. FUNCTION + rocker down
   briefly, release the rocker, keep FUNCTION held. Tape stops; after ~0.4 s
   the countdown fills; at 5 s the device powers off. *This is intended.*
3. **Scratching never powers off.** FUNCTION held, alternate the rocker for
   20 s with short rests. Stays on.
4. **Release always works.** From forward, backward, rest and scrub: let go of
   FUNCTION → normal playback.
5. Bootloader combination and USB transfer still work.

### B. The scratch

6. **FUNCTION alone** for 3 s while playing: nothing audible changes.
7. **Backward.** FUNCTION + rocker down: all four stems reverse together, in
   time with each other. No crackle, no stem dropping out.
8. **Stationary.** Rocker at rest, FUNCTION held: silence/held tape, no
   playback underneath, no click stopping or starting.
9. **Forward.** FUNCTION + rocker up: sounds like the song.
10. **Scratch.** Alternate quickly. It should follow the hand. *Note any
    clicks at the turns and any brief gaps.*
11. **Release position.** Scratch backward a few seconds, release: playback
    resumes from the earlier point, not from where you started.
12. **Scrub.** Hold one direction 4 s: it speeds up slightly. Then alternate
    for 10 s: it must never speed up.
13. **Response.** Does the first touch feel connected? (~20–30 ms is expected;
    say if it feels late.)

### C. Composition

14. **Pitch** at −7, 0, +2.5: scratch at each; after release the pitch is
    what it was. The bare rocker afterwards is one pitch step.
15. **Latched loop:** scratch backward through loop start — it wraps to the
    end and keeps going backward. Release: the loop carries on.
16. **Momentary loop:** PLAY held, then FUNCTION → the loop latches (expected).
17. **Resize** with the tape at rest (FUNCTION + Vol±).
18. **Reverse one stem,** then scratch: that stem keeps running backward at
    the hand's speed; release reverse under the hand; it rejoins.
19. **FX latched,** then scratch: the effect is heard on the scratched audio;
    the echo tail carries on through a turn.
20. **FX target:** overlay open, FUNCTION + Track 3 held ~1 s → target moves
    to stem 3. FUNCTION + Track 3 tapped → latches, as before.
21. **Song start:** scratch backward into the start — it stops there, and
    plays on when you push forward. **Song end** likewise, forward.
22. **Lights:** side row shows direction, rest and scrub; the loop chase runs
    backward with the tape.

### D. Regression — the st71 set

23. Loop resizing, reverse + loop expansion, momentary loop + FX, effect LEDs,
    ordinary playback, pitch, volume, solo.

### E. Diagnostics

Attach the console **after** the session and send the `STSCR` and `XPORT`
lines. `sep=0`, `eof=0`, `XPORT rep=0,0,0` are the structural results;
`stall=` and `miss=` are the storage results I cannot produce here.

---

## 14. What I do not know

| | |
|---|---|
| Whether the eMMC keeps up going backward on four stems, and through turns | **[hardware]**. Modelled as costing no more than ordinary playback. The failure mode is a brief coherent gap, never a separated or wrong stem. |
| Whether a turn clicks | **[hardware]**. The position is continuous; the velocity steps once per block (0.5× per 5.3 ms). |
| Whether 21–30 ms first-touch latency feels connected | **[hardware]**. Under the postmortem's 10 ms target; the debounce is why. |
| Whether the 8 ms FUNCTION-idle cadence has any side effect | **[hardware]**. Same conversions, same rate as a normal pass. |
| M4 cost of the backward render path | **[hardware]**. Same path as pitched playback; not measured. |
| Whether the scrub's +15.5% is worth having | Yours to judge. |
| How FX sound on scratched audio | **[hardware]**. |

### Limitations

* Scratch needs a **playing** stem song. Scrubbing a paused tape is not in
  this build.
* Velocity is ±rate or ±1.1554× — the rocker is a switch, and no analogue
  hand speed is invented.
* A reversed stem keeps its direction under the hand (§6).
* A stationary hand powers off at 5 s (§9).
* No hand inside a *momentary* loop; no resize while the rocker is pressed.
* No stem-fader scratch. The architecture does not preclude it: an
  independent lane with its own position, residency and fraction already
  exists. What it lacks is a per-lane *rate* — the render and cursor take one
  rate for all four — and measured fader noise for the arming threshold,
  which the postmortem requires first.

---

## 15. Recoverable checkpoints

| Build | Commit | |
|---|---|---|
| st68 | `a4901aa` | shared transport |
| st69 | `3f00538` | FX rack |
| st70 | `0731bad` | control composition |
| st71 | `d034401` | **hardware-validated baseline, 50/50** |
| st72 | `ec50d57` | master scratch — **partial hardware checkpoint, 61/64** (§16) |
| st73 | `7db38e3` | master scratch corrected — `stem-tape-scratch-st73.md` |

---

## 16. Hardware result

**st72 is a partial hardware checkpoint. It is not an accepted master
scratch.** Recorded as reported by the owner after physical testing; nothing
in this section was measured by me.

| | |
|---|---|
| Build | st72 |
| Commit | `ec50d5786bcd0492a3515e91c41e9c139ddd9131` |
| Binary | 133,444 B, SHA-256 `35f8618d49567757c5dac852bb327ab4d2487c71aebebcb113085187afef6275` |
| Checklist | **61 of 64** |
| Serial diagnostics | **none collected** — no `STSCR` or `XPORT` line exists for this session |

| Category | Result |
|---|---|
| Safety | 9 / 9 |
| Genuine master scratch | 11 / 12 |
| Storage and sustained movement | 9 / 10 |
| Pitch and loop composition | 11 / 11 |
| Reverse and FX composition | 12 / 12 |
| LEDs and final regression | 9 / 10 |

The written observations below take precedence over individual boxes where
the two conflict.

### What held

* Every power and recovery test. No phantom solo or mute. FUNCTION alone does
  not change playback.
* Scratch exits correctly from forward, backward and stationary.
* **Backward movement manipulates the actual source audio of the entire
  track**; the four stems stay synchronised; nothing is layered.
* Rocker at rest stops the tape; no hidden playback; release resumes from the
  manipulated position.
* No excessive clicks, no crackling, no dropouts.
* Song boundaries, pitch restoration, loop composition, independent reverse.
* All four effects compose with the scratch; the new FX target gesture works.

### What did not

| | Observation | Standing |
|---|---|---|
| **A** | **Forward scratch does not work.** FUNCTION + rocker forward produces no discernible forward scratch movement. | Defect. §5 of this document specified forward under the hand as "± the song's own rate", and procedure step 9 said it "sounds like the song" — the build did what was written, and what was written is not a scratch. The host gate passed because it checked exactly that. Cause analysis: `stem-tape-scratch-st73.md` §2. |
| **B** | **It does not feel like vinyl.** Too slow, uniform: every gesture is forward or reverse playback. | Defect of design, not of implementation. |
| **C** | **The sustained scrub is too slow and arrives too late.** Four seconds is much too long; 1.1554× is not a meaningful fast movement. | Defect of design. The "limit I did not take" in §5 rested on a read-cost figure taken from `st_pitch.h` that describes an older container format; it is re-derived in `stem-tape-scratch-st73.md` §5. |
| **D** | The FX target selection has no acknowledgement. | Enhancement requested: two bright flashes of the selected Track LED. |
| **E** | The effect LEDs are not musically reactive enough. | Enhancement requested. |

### What this result does and does not establish

* It establishes, on hardware, the things §14 listed as unknown for the
  *backward* direction and for turns: four stems backward without crackle or
  dropout, turns without excessive clicks, the 8 ms FUNCTION-idle cadence
  without a side effect on power or control.
* It does **not** establish any storage figure. With no `STSCR` line, "no
  dropouts" is a listening result; `stall=` and `miss=` under the hand on the
  device remain unmeasured.
* It does not establish that the forward *input* path reached the audio
  thread. The st71 gesture FUNCTION + rocker (then the FX target walk) passed
  on hardware in both directions, which is strong evidence that the
  electrical path is sound, but st72 collected no counter that separates "not
  recognised" from "recognised and inaudible". st73 adds those counters.

st71 (`d034401`, 50/50) remains the fully hardware-validated baseline. st72 is
preserved unchanged at `ec50d57`.
