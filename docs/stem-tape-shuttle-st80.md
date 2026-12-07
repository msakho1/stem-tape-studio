# STEM TAPE st80 — The Sustained Shuttle Holds One Speed

> **SUPERSEDED IN PART BY st81.** st80's forward shuttle **failed on
> hardware**: it worked for about 15 seconds after power-on, then lost its
> fast-forward function until the next power cycle. The cause is in this
> document's own §5 — the ceiling that "is remembered" and the step taken
> for every recurring hiccup. Both are removed in st81. Sections 1–4 (the
> st73/st79 comparison and the two model findings) stand; §5–§7 describe
> code that no longer exists. Current: `docs/stem-tape-shuttle-st81.md`.

st80 changes one thing: what a held FUNCTION + rocker does once it has become
a shuttle (the "scrub", 750 ms into the hold). Everything else is st79.

Each statement is labelled by where it comes from:

| Label | Meaning |
|---|---|
| **HARDWARE** | reported from, or measured on, a physical SP-1 |
| **SOURCE** | read from the code that is in the build |
| **MODEL** | the production code run against the gates' modelled streamer and storage — *not* the device |

**Nothing in st80 has been run on a physical SP-1.** §7 is what to check and
what to read back.

---

## 1. Identity

| | |
|---|---|
| Build tag | **`st80`** (boot banner `STEMTAPE BUILD st80`) |
| Firmware source commit | `186e699` — *the sustained shuttle holds one speed*; `8d2fbc4` — *the end of the song is not a storage shortage*; `7dd7a40` — *the shuttle does not creep back up between holds* |
| Built at | `7dd7a40c754aeae6993693298c575f3c79c6e8e8` (CI run 47753621570, four jobs green) |
| Binary | 161,728 B, SHA-256 `1e1d8499cef5be0c85007e8b8caf38cd04e7390df1ae3193c7d42ddd34032539` |
| Artifact | `stemtape-player-audit` of that run → `zephyr.bin` |
| RAM | 227,458 B used, 34,686 B free (floor 32,768) — unchanged from st79; largest stack frames 396 / 252 / 100 B, unchanged; 10 ADC read sites, unchanged |
| Previous | `st79`, `db06eac` — 161,664 B, SHA-256 `dfc7eb1a63aea9f79d2f3548f1b683a4849e7a3c3c87dc97aa05f9608cc37140` |

---

## 2. What hardware said

| Build | Sustained shuttle on the device |
|---|---|
| st73 | natural — the accepted reference (HARDWARE) |
| st76 | scratch and scrub 8 / 8 (HARDWARE) |
| st77, st78 | warbled and unnatural compared with st73 (HARDWARE) |
| **st79** | **still defective**: "the audible transport speed repeatedly fluctuates, accelerating and decelerating unpredictably despite constant physical input" (HARDWARE) |

st79's correction did not work. §4 says why, and it is not a subtle reason.

---

## 3. The execution path, st73 against st79

### 3.1 What is identical (SOURCE)

- The gesture (`st_scr_ctl_*`): FUNCTION + rocker, the shared three-pass
  debounce, 750 ms unbroken in one direction to become a shuttle.
- The velocity model: a stroke thrown to 2.0× and running down to the 0.75×
  drag; at 750 ms the target becomes the sustained 1.5×, approached at 1/32
  of the song's speed per block (≈ 128 ms from the drag); release goes back
  to the song's own speed.
- The governor (`st_xport_gov_cap()`, `st_transport.h`): byte-identical from
  st73 through st79.
- The transport's feeding (`st_xport_want()`), residency, commit, the ring
  and the resampler cursor.
- st77's stem-scratch hooks in the audio block are pass-through when no stem
  is under a fader (`st_sscr_residency()` copies `resident[]` unchanged;
  `st_sscr_lane_waiting()` returns false with no stem rejoining).

So between st76 (accepted) and st77 (warbled) **no line of the master
shuttle's own path changed**. What changed is how much else the audio block
does — and therefore how much CPU the streamer is left.

### 3.2 Requested against effective velocity (SOURCE)

Each audio block the shuttle's target is `min(what is asked, the governor's
cap)`. The velocity then moves toward the target — and the two directions
are not alike:

| The tape has to go | Slew per block |
|---|---|
| **down** to a cap | the full song's speed: it gets there **in one block** |
| **up** toward the shuttle speed | 1/32 of the song's speed |

So every governor intervention is a step down followed by a ramp: a drop of
any depth costs `depth ÷ 0.031` blocks to climb back from — a third of a
second from half speed.

### 3.3 The governor (SOURCE)

One rule: the tape may not reach the end of what is in memory before the
next batch can have arrived — `speed ≤ runway ÷ (time still needed)`, with
"time still needed" starting at 3.5 blocks. Its own comment gives the
design point: a batch of 1,530 frames and 3.5 blocks is 1.71×, so "the
sustained scrub (1.5×) runs under it untouched **for as long as storage
really does deliver a batch in 3.5 blocks**".

The read-ahead it works with is one batch. At 1.5× there are about 190
frames — half a block, 2.6 ms — between the trough of the runway and the
point where the cap starts to bite. **There is nothing in hand.**

### 3.4 What that does, in the model (MODEL)

The production code, the streamer given a fixed amount of CPU per audio
block, the rocker held:

| Streamer time per block | Supply | st73's code | st79's code |
|---|---|---|---|
| ≥ 3,700 µs | a batch every 4 blocks = 1.494× | 1.477×–1.500×, steady | the same, block for block |
| 3,050–3,600 µs | every 5 blocks = 1.196× | **0.41×–1.48×, every batch, forever** | 0.79×–1.22×, wandering for as long as it is held |
| 2,600–2,900 µs | every 6 blocks = 0.997× | 0.22×–1.32× | 0.63×–0.97× |
| 2,300 µs | every 7 blocks = 0.853× | 0.10×–1.20× | 0.50×–0.88× |
| ≥ 3,700 µs **and one block in 375 with no streamer time** (a slow read, a burst of control work) | 1.494×, with a 5 ms hole every 2 s | 1.5× thrown to **0.49×** at every hole | the same: st79 does nothing about this |

Two distinct failures, both in st73's code as much as in st79's:

1. **Not enough, all the time.** A few percent short of what 1.5× needs and
   the governor's regulation is a relaxation oscillation.
2. **Enough, but not just now.** With supply to spare on average, a single
   5 ms interruption throws the tape to a third of its speed, because at
   1.5× the slack is 2.6 ms.

### 3.5 Scratch-to-shuttle transition and acceleration (SOURCE, MODEL)

The climb from the drag to the shuttle speed is a straight ramp of 1/32 per
block and is not where the fault is. On storage that keeps up it is met by
at most two short refill batches while the ring is re-centred for the new
direction (turning from a forward scrub straight into a backward one, st73
is capped at 1.18× and 1.33× nine blocks apart) and is then steady. That
arrival is st73's and is kept, sample for sample.

---

## 4. Root cause

**The sustained shuttle has no speed control. It has a request (1.5×) and a
safety (the governor), and the safety is being used as the control.**

- The governor is correct about each block and is not a regulator: its
  output is a one-block step down and a 1/32-per-block ramp up.
- It was designed for a device that supplies a batch in 3.5 blocks, with
  half a block of slack at 1.5×. Any device state that does not meet that —
  continuously or for 5 ms — is audible as the tape being thrown down and
  climbing back.
- **st79's ceiling made a speed control out of a rule that moved both ways**
  (down when storage refused, up again when it judged there was headroom).
  In the model that is a tape sagging and recovering over a 20–45 % range
  for as long as the rocker is held — "accelerating and decelerating
  unpredictably", which is what hardware then reported. And it had nothing
  at all for failure 2.
- **st79's gate could not see it.** It allowed a held shuttle a speed range
  of a quarter of the song's speed and six ceiling drops in eight seconds,
  and called that settled. That tolerance was mine and it was wrong: a held
  rocker is allowed one speed.

**What is established and what is not.** That the code behaves this way
when supply falls short is established (SOURCE, MODEL, with mutation
coverage). **Which of the two failures the physical device is in — and why
its streamer has less to give than it had at st73 — is not measured.** The
st76 → st77 diff adds work to every audio block (the stem-scratch voice's
per-block and per-frame hooks) and changes no line of the shuttle, which is
consistent with the streamer's share having shrunk below what 1.5× needs;
it is an inference. st80's correction does not depend on knowing: it holds
one speed in both regimes. The device reports which it was (§7.3).

A third possibility that would look the same to the ear and is **not**
addressed by st80: the rocker being *read* as released for a moment, which
restarts the 750 ms count and replays the stroke. st80 adds a counter for
exactly that (`brk=`, §7.3) so that it can be told apart.

---

## 5. The correction (SOURCE)

`st_scr_ceiling()` in `st_scratch.h`, rewritten. A held shuttle in one
direction has a ceiling on what it asks for.

**Within a hold the ceiling only ever comes down.** A speed that can only
fall, and has a floor, settles. One that may also rise can hunt.

What it comes down *on* is what the tape actually did, measured a window
(24 blocks, 128 ms) at a time once the tape has arrived at its ceiling:

| | Rule |
|---|---|
| **Short window** | the mean speed is more than 1/128 under the ceiling, or some block was more than 5/256 under it — **and** storage pushed the tape down afresh in that window (climbing out of an earlier hole is that hole's tail, and counts for nothing). st73's own easing is exactly 1/64 deep and averages 1/256: never short. |
| **Arriving** | not measured: 24 blocks from when the tape first reaches its ceiling (or is first pushed back on the way up). This is where st73's two re-centring caps fall. |
| **One short window** | let pass, once per hold. |
| **Two in a row** | storage is not supplying what is asked. The tape cannot have used more than it was given, so the second window's mean *is* the supply; the ceiling goes to **15/16 of it**, in one step. |
| **A later short window** | the tape is still being reached. The ceiling comes down 1/16 — 1/8 if the tape was thrown a quarter down or more — and never, for this reason, below the 0.75× drag. |
| **After any step** | the fall to the new ceiling is not measured. |
| **The song's own ends** | not storage. The governor eases a shuttle into the first and last frame exactly as it eases it into the end of memory; the audio block says which it is (`st_xport_edge_is_song()` → `st_scr_xport_edge()`), and blocks spent there are not measured. Without this a shuttle run into the end of the song would teach the next one, anywhere in the song, to start slow. |
| **Floor** | 0.5×. |

**And it is remembered.** The next hold starts at what the last one settled
on: the tape climbs straight to a speed storage is known to hold. Stopping
the transport keeps it (`st_scr_xport_rest()`); power-off forgets it.

**It does not creep back up between holds either.** The first cut of st80
let a long clean hold raise the next one by 1/32, so the speed could recover
if a temporary load had gone. On the storage model two holds in every six
were then pushed just past what storage holds and had to find it out again —
a brief wobble every few holds, on a device whose supply never changed. That
is the fault being fixed, in miniature, so it was removed: a held rocker
gives one speed, and the same one next time. The cost is that a shuttle
slowed by something temporary stays slowed until the power is cycled
(`lrn=` shows the value).

**What is not touched.** With storage that keeps up no window is ever short,
the ceiling is 1.5× throughout, and the shuttle is st73's sample for sample
(the render gate compares the audio). Strokes, master scratch, independent
stem scratch, the stationary hold, the release, the lights, loops, reverse,
FX, song navigation, the library and the st79 upload stream: no line
changed. The governor still has the last word on every block.

**Release.** Unchanged from st73: the hand comes off, the velocity returns
to the song's own and the transport plays on from where the tape is. The
gate checks the position 40 blocks after release in both directions at
every supply level.

---

## 6. Results in the model (MODEL)

One hold of 16 s from the shuttle's first block, the rocker never moving;
then released and held again for 8 s.

| Streamer per block | First hold: settles at | steps | last step at | 4 s → 16 s | Held again, and six more times |
|---|---|---|---|---|---|
| 4,300 µs fwd / back | 1.500× | 0 | — | st73's: 1.476×–1.500× | st73's |
| 3,700 µs | 1.500× | 0 | — | st73's | st73's |
| 3,500 µs fwd | 1.036× | 1 | 0.49 s | **1.036×–1.036×** | climbs to 1.036×, flat |
| 3,500 µs back | 1.042× | 1 | 0.50 s | **1.042×–1.042×** | flat |
| 3,200 µs | 1.036× / 1.037× | 1 | 0.49 s | flat | flat |
| 2,900 µs fwd | 0.934× | 1 | 0.45 s | 0.927×–0.934× | the same |
| 2,900 µs back | 0.876× | 2 | 1.10 s | flat | flat |
| 2,600 µs | 0.934× / 0.875× | 1 / 2 | 0.45 s / 1.49 s | ≤ 0.007× range | the same |
| 2,300 µs | 0.750× / 0.759× | 2 / 1 | 0.56 s / 0.45 s | flat | flat |

No speed swing of 1 % or more after the fourth second in any deficit case,
either direction; no stall anywhere. Seven further holds at each level run
at the same speed as the first settled on, with no step and no swing.

With storage that stumbles — the streamer's time varying ±300 µs at random
and one block in 375 with none — over a 48 s hold:

| Streamer | First 16 s | **Last 16 s** | Ceiling |
|---|---|---|---|
| 4,300 µs | 0.49×–1.50× (the holes reach it while it learns) | **1.081× flat**, 0 swings | 1.081× after 4 steps |
| 3,500 µs | 0.93×–1.04× | **0.911× flat** | after 3 steps |
| 2,900 µs | 0.62×–0.90× | **0.750× flat** | after 4 steps |

For comparison, st79 on the 4,300 µs case is thrown to 0.49× at every hole
for all 48 seconds.

### What this costs, stated plainly

- **The first shuttle after power-on, on a device that cannot supply 1.5×,
  is still shaken for about half a second** — the time needed to tell a
  shortage from an arrival. Later holds start at the learned speed and are
  steady from the start.
- **With intermittent stumbles the first hold takes several of them to
  settle** (one step per stumble that reaches the tape; about 10 s in the
  model above). Each is audible. After that they do not reach the tape.
- **The speed it settles at is whatever the device can hold, not 1.5×.** In
  the model's deficit cases that is 0.75×–1.04×. If the device's supply is
  below the song's own speed, a *forward* shuttle will be slower than
  playback. That is a true statement about the device's storage budget, and
  restoring 1.5× means recovering streamer CPU, which is a separate job.
- A device that stumbles in a way no slack absorbs ends at the 0.75× drag
  with the stumbles still audible. The model has no such case; the device
  might.
- **What is learned only goes down until power-off.** A shuttle slowed
  during a heavy moment stays at that speed for the rest of the session.
- Shuttling inside a loop, or with a stem reversed, loads storage
  differently; what is learned there carries over to shuttling elsewhere.

---

## 7. Hardware acceptance

### 7.1 Nothing regressed

- [ ] Boots as `st80`; library, navigation, playback, upload (stream and `U`) as st79.
- [ ] Master scratch strokes, baby scratches, stationary hold: as st76/st79.
- [ ] Independent stem scratch and its side LEDs: as st78.
- [ ] Loops, reverse, FX with a hand on the tape: as before.

### 7.2 The shuttle

With a song playing, hold FUNCTION + rocker forward for **10 s**, release
the rocker, hold again for 5 s. Repeat backward. Repeat once with an effect
engaged, once inside a latched loop.

- [ ] Smooth climb into the shuttle.
- [ ] First hold after power-on: at most about half a second of unsteadiness, then **one speed**.
- [ ] Second and later holds: steady from the start.
- [ ] Release: plays on from where the tape is, no jump.
- [ ] Stop, play, shuttle again: still steady from the start, **at the same speed as before**.
- [ ] Shuttle into the end of the song and into its start, then shuttle mid-song: the mid-song shuttle is no slower for it.

### 7.3 Read back `STSCR2` (console open) after the session

| Field | Meaning | Tells you |
|---|---|---|
| `ceil=a,b,c` | ceiling now / lowest / times lowered, in 1/256 (384 = 1.5×) | `384,384,0`: storage kept up with 1.5× throughout |
| `lrn=` | what the next shuttle will start at (0 = 1.5×) | the speed this device holds |
| `sh=` | measured windows that were short | climbing while the rocker is held steady = still being reached |
| `vmin=` | slowest block of a shuttle at its ceiling | with `ceil`, how steady |
| `gov=` | blocks the governor capped | |
| **`brk=`** | shuttles that ended with FUNCTION still down | **should not move while the rocker is held steady.** If it does, the rocker is being read as released, and that — not storage — is the fault: a different problem from the one st80 addresses |

If the shuttle is still unsteady, those six numbers say which of the three
causes it is. Please send them.

---

## 8. Tests (MODEL / HOST)

| Gate | What | Result |
|---|---|---|
| `tests/test_scratch_gate.c`, "the shuttle holds one speed (st80)" | the rules on chosen caps; a 16 s hold at seven supply levels × two directions, every block's speed examined (range, swings, monotone ceiling, settle time, second hold, release position); a shuttle run into the last and the first frame of the song; a 48 s hold on storage that stumbles | 21 cases, 5,071 checks, 0 failures |
| Scratch renders | production scratch ≡ independent st73 model, byte for byte (mix, vocal, drums) | identical |
| Shuttle mutations (SC-1 … SC-24) | incl. SC-1 (no ceiling: st78), SC-2 (the ceiling may rise in a hold: st79), SC-3 (arrival measured), SC-11 (a shaken tape called steady), SC-23/24 (the end of the song taken for a shortage) | all 24 red |
| All other mutation suites | 17 suites | all 409 other mutants red (433 in total) |
| Wiring check §O | `main.c` reads the ceiling out and writes nothing back; the one reset keeps what was learned | pass |
| CI | four jobs | `stemtape-player`, `build`, `stemtape-m0`, `release-report` — all success (run 47753621570) |

The oscillation detector that st79 lacked: a **swing** is the speed
travelling at least 1 % of the song's speed one way after having travelled
at least that the other. The gate requires **zero** from the fourth second
of a hold on, and a total range of 2 %, at every deficit level, in both
directions, and on a second hold from its first third of a second. st78
makes about 30 a second on the same input; st79 fails it at every deficit
level.
