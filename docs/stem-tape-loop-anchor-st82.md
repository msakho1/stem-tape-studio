# STEM TAPE st82 — The Loop Anchor

st82 changes one thing: what the transport does when a running loop is
**resized**. Everything else is st81.

Each statement is labelled by where it comes from:

| Label | Meaning |
|---|---|
| **HARDWARE** | reported from a physical SP-1 |
| **SOURCE** | read from the code that is in the build |
| **MODEL** | the production control and transport code run against the gates' modelled buttons, streamer and tape — *not* the device |

**Nothing in st82 has been run on a physical SP-1.**

---

## 1. Identity

| | |
|---|---|
| Build tag | `st82` (boot banner `STEMTAPE BUILD st82`) |
| Commit | `b541b9d7e7fd73b07c87e6307866ecf55f3443f9` (firmware source as of `68641f9`; CI run 48212550677, all four jobs green) |
| Binary | 162,632 B, SHA-256 `7e472c49e46e26965ab90d3081366bd7cff87a535483bb90063acc838a107a50` |
| RAM | 227,586 B used, 34,558 B free (floor 32,768) |
| Baseline | `st81`, `46a0424` |
| Changes | `src/st_transport.h` (the anchor rule), `src/main.c` (its four call sites, one diagnostic field, the tag) |
| Not changed | `st_loop.c`, `st_ctl.c`, the gestures, loop entry, latching, release, the seam, the pins, scratch, shuttle, FX, reverse toggling, navigation, the library, the upload stream |


---

## 2. What hardware said (HARDWARE)

st81: resizing an active loop changes its musical position. When shortening a
loop and subsequently restoring its original length, the resulting loop
contains a different section of the song.

The same thing was reported at st70 ("lengthening a loop sounded like the
loop moving"). st71 found and fixed dropped button presses and recorded that
"loop anchoring itself is unchanged since st68". That was true of the window
and missed the point; see §3.

---

## 3. The cause (SOURCE, MODEL)

### 3.1 What was already right

A loop is `[loop_start, loop_start + length)`. `loop_start` is the frame
where PLAY went down.

- **SOURCE.** `st_loop.c` writes `start_frame` in exactly one place, on entry.
  A resize recomputes `end_frame` from it and nothing else. `main.c`
  publishes that pair unchanged. Nothing else writes either.
- **MODEL.** The reported sequence — 1 bar → 1/2 → 1/4 → 1/8 → 1/4 → 1/2 →
  1 bar — driven through the production control pass from raw button
  readings, at 16 places in the lap, latched and momentary: the published
  window ends as `[start, start + 1 bar)` every time, on st81 as on st82.

So the *window* never moved. The gates had always checked that, to within
700 frames, and passed.

### 3.2 What was wrong

What was **played** did not follow the window.

**SOURCE.** Since st67, a head beyond the end of the window — however it got
there — was left to "finish the period it is in". `st_xport_loop_end()`
treats the window as repeating from `loop_start` and returns the first
`loop_start + n × length` **above the playhead**; the transport ran to that
frame and only then wrapped to `loop_start`. This was built for loop
*entry*, where it stands in for a seek the product ruled out (the head is a
450 ms hold past the captured start when the loop engages). It also fired
whenever a **resize** shortened the window behind the head.

The effect: shorten a loop with the playhead past the new end, and the
device keeps playing a slice of the song chosen by where the playhead happens
to be — outside the loop just asked for — for up to a whole new length. Then
it jumps to the real start.

- One bar shortened to a half with the head in the second half plays the
  **second** half, then jumps to the first.
- Shortened again, a quarter out of the middle; again, an eighth from
  wherever that left it.
- A reversed stem that wrapped during any of this was sent to the end of
  that same playhead-chosen period (`lp_end − 1`), outside the window.

**MODEL**, st81, the reported sequence at 120 BPM, a press every 0.5–1 s:

| Place in the lap when the first press lands | Master outside the published window |
|---|---|
| 0.7 s | 360–534 ms, in two stretches |
| 1.0 s | 256–386 ms |
| 1.3 s | 168–248 ms |
| worst single shortening found | 360 ms |

And frame by frame, st81 under the new gate: with the window at
`[73216, 121216)` the transport played source frames `73216 … 169215` —
133,088 lane-frames (four stems) from outside the loop while that one step
was being watched.

### 3.3 What is and is not established

Established (SOURCE + MODEL): the mechanism in §3.2, and that it is the only
place in the resize path where anything depends on the playhead's position.

**Not established:** that this is everything the device does. In the model,
st81's *restored* one-bar loop was already frame-exact — the wrong material
is heard while the loop is short and for up to one length after each
shortening, not after the restore has settled. If a device on st82 still
plays a different section once the original length is back, §7 says what to
read off it.

---

## 4. The correction (SOURCE)

**After a resize every head is inside the window, and stays there.**

| Head | When a resize leaves it outside | Where it goes |
|---|---|---|
| The forward group (all ordinary stems, as one) past the new end | on the audio block that sees the resize | a seamed wrap to **`loop_start`**: the same fade, jump and pinned landing as every lap's wrap (`st_xport_resize_arm()`); the run is held to the frame that fade ends on (`st_xport_pending_end()`) |
| The group travelling backward under a hand, above the new end | — | nothing: it is walking *into* the window through its last frame, where a backward lap begins |
| A reversed stem at or above the new end | on that same block | the window's last frame, where its own wrap would put it (`st_xport_resize_rev()`) |
| A reversed stem's ordinary wrap | always | the **window's** last frame, `lp_hi − 1` — no longer the end of the master's period |

Not changed:

- **Entering a loop moves nothing.** The first lap still ends on the next
  whole length from the start. The audio thread tells a new loop from a
  resized one by the window itself — a new loop has a new start
  (`st_xport_lap_t`) — so entry cannot be mistaken for a resize.
- **Lengthening moves nothing.** The head is already inside the longer window.
- **Releasing moves nothing.**
- The window arithmetic, the gestures, the seam, the pins.

What is heard from outside the window after a shortening: the fade of that
one wrap, `ST_SEAM_FRAMES` = 128 output frames (2.7 ms), going down.

A reversed stem's move is like its own wrap on every lap: a plain seek, not
faded, and that stem is silent for the few milliseconds its new sector takes
to arrive. It is one more seek in the transport — the workflow's two
"closed set of seeks" checks now count four in `st_transport.h` and six in
the audio path, and name it.

### What it costs

When a loop is shortened behind the head, it restarts from its anchor **at
the moment of the press** rather than on the next multiple of the new length.
The loop's timing is then the press's. (When the head is already inside the
new window nothing moves and nothing restarts.) Keeping the old timing would
need the landing frame to be somewhere other than the loop's start, and only
the start is held in memory for a gapless landing.

---

## 5. Results (MODEL)

The reported sequence, st82, same conditions as §3.2: **0 ms** outside the
window at every phase. Frame-exact, per step and after the restore:

| | st81 | st82 |
|---|---|---|
| Source frames played at the half-bar step (window `73216 … 121215`) | `73216 … 169215` | `73216 … 121215` |
| Lane-frames from outside the window | 133,088 while one step was watched | ≤ 512 per shortening (the fade, four lanes) |
| Every lap's wrap lands on | the anchor | the anchor |
| Restored bar: first and last source frame | exact | exact |

---

## 6. Tests (MODEL / HOST)

`tests/test_loop_resize_gate.c` — 55 cases, 40,247 checks. New in st82,
all checking **which source frame was rendered**, not how long the loop is:

- the rig records the lowest and highest tape frame every audible lane
  played, every frame played from outside the *published* window, and where
  every loop jump started and landed;
- **the reported sequence**: 16 places in the lap × latched and momentary,
  every step watched for a whole lap — first frame = anchor, last frame =
  anchor + length − 1, every wrap from the end to the anchor, exactly; then
  the same pressed straight through at four pitches; then with a stem
  reversed;
- **every phase, tape forward**: each of the six shortenings, from places
  1,877 frames apart all round the lap, at four pitches — a head past the new end lands on the anchor
  within one fade; a head inside is not moved; restored, the loop plays the
  frames it had;
- **every phase, tape backward** (a hand on the tape): not moved on its way
  in; every backward wrap lands on the window's last frame; restored; then
  released into forward laps on the anchor;
- **entry is untouched**: a loop engaged with the head past its end is not
  moved and wraps on the next whole length — including when that lies beyond
  the song; resized during that lap, it is brought back; the next loop is
  left alone again;
- **a reversed stem's wrap** during the master's entry lap lands in the window;
- **600 random resizes** at random moments, stems reversed, four pitches.

`.github/scripts/stemtape_player_loop_resize_mutations.py` — 19 mutants, all
red. LR-13 is st81's transport exactly and LR-16 is st81's reversed-stem
wrap; LR-14 (land on a frame worked out from the playhead), LR-15 (treat
entry as a resize), LR-17, LR-18 and LR-19 are the ways the correction
itself could be wrong.

`.github/scripts/stemtape_player_transport_mutations.py` — 26 mutants, all
red. T-26 removes the bound that stops a head being brought back on the
frame its fade was armed to end at; the randomized transport and scratch
gates catch it (a tape that speeds up under the fade plays on past that
frame), and they caught it during this work when the bound was briefly taken
out as redundant.

The wiring check holds `main.c` to the same calls, in the same order, as the
test rig's audio block.

Full regression: all source gates, all 54 host test commands, the
scratch-render comparison against st73 and all 18 mutation suites.

---

## 7. Hardware acceptance

1. **The reported fault.** Latch a one-bar loop. Hold FUNCTION and press
   VOL− three times, then VOL+ three times, at different points in the bar
   and at different speeds. At every step what repeats must begin at the
   same place — where PLAY went down — and the restored bar must be the
   original bar. Repeat holding PLAY instead of latching.
2. **With a stem reversed**, the same.
3. **Entry and release are as before**: engaging a loop does not replay
   anything; releasing lets the pass play out.
4. **Transitions**: a shortening that lands with the playhead past the new
   end is one loop wrap, and should sound like one.
5. **Nothing else changed**: playback, scratch, shuttle, FX, reverse,
   navigation, upload — as st81.

If a different section is still heard after the original length is
restored, stop, open a serial console and copy the `STLP` line:

```
STLP idx=3 lo=1234000 hi=1356932 act=1 lat=1 ent=3 ex=2 lt=2 up=5 dn=7 tap=0 eof=0 run0=0 endlp=0 rsz=2,0
```

| Field | Reading | Means |
|---|---|---|
| `lo` | the loop's anchor | Read it before and after the resizes. With `ent` unchanged it **must not change**. |
| `ent`, `ex` | loops entered / released | If these went up during the resizes, a loop was released and a new one started — a button being read as PLAY, not the transport. |
| `up`, `dn`, `idx` | presses that lengthened / shortened; the division now | Three and three, ending at `idx=3`. Fewer means a press was lost. |
| `rsz=a,b` | times a resize brought the group (a) or a reversed stem (b) back into the window | Confirms the new rule ran. |
