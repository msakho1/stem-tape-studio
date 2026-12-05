# Stem Tape st76 — st73 scratch and scrub restored into st75

A targeted restoration. Base: st75 (`d1cfebc`). Reference: st73
(`7db38e39c3d2042787c49c1443ff8d94759320c7`). The binary you supplied
(135,836 B, SHA-256 `06b28144…d2d3`) matches st73's build record. Nothing was
reverse-engineered from it: the restoration is from the st73 source.

---

## 1. What was restored, and from where

| Source | st76 | Why it is the scratch path |
|---|---|---|
| `src/st_scratch.h` | **st73's file, byte for byte** | the gesture (FUNCTION + rocker, the rail's shared three-pass debounce, 750 ms to scrub) and the audio thread's velocity: thrown to 2× in two blocks, running down an eighth of the excess a block to a 0.75× drag, 1× a block slew, a new stroke on every press, 1.5× scrub with st73's 1/32 climb from the drag, the governor's cap and crawl, engage/release from the transport's own rate |
| `src/st_transport.h` | **st73's file, byte for byte** | st74 and st75 only added scratch machinery here (the paired centred ring, the anchored ring, the governor's pair constants). Everything else in it was already st73's |
| `src/main.c`, the audio block | **st73's code** for: the governor's direction and its three-sector refill, the velocity call, the direction storage is told, the ring request (`st_xport_want()` with `want_dir`, three-sector batches, every stem), the streamer's read length, the priming rounds | |
| `src/main.c`, removed | st75's fader fold, ring anchor, programmed-stroke counters; st74's variable read length (`g_stem_refill_run`) | |

Nothing else in `main.c` that the scratch touches differs from st73. A
comparison of `main.c` st73 → st76 leaves only: the build tag; the FX and
LED changes of st74/st75; and read-only scratch diagnostics (`STSCR3`), which
count and time but do not steer.

Shared transport, control and rendering files were not reverted:
`st_ctl.c`, `st_ctl_pass.h`, `st_fx*`, `st_led_mvp*`, the stream, mailbox and
resampler code are st75's.

## 2. What was kept from st75

Everything that is not the scratch: ordinary playback and four-stem
synchronisation, pitch, independent reverse, loop resizing, all four FX,
master targeting by default, stem targeting while FUNCTION + Track is held,
holding the same stem again for master, all-eight acknowledgement on FX
entry **and exit**, the musical effect lights, normal playback lights in FX
mode, latching, volume, power handling. The authoritative shared transport
and the release position are st73's and st75's alike (the same code).

## 3. How equivalence was checked

1. **Source.** `st_scratch.h` and `st_transport.h` are identical to st73.
   The scratch hunks of `main.c` are identical to st73 (§1).
2. **st73's own scratch gate, unchanged, passes against st76**: 19 cases,
   4,157 checks. It is now the gate again, with st74's loop-traversal case
   added (20 cases, 4,351 checks).
3. **Renders.** The renderer runs the production gesture, control pass,
   transport, ring and resampler over real PCM. For the mix, vocal and drum
   takes, st76's firmware path writes **byte-identical WAVs** to the st73
   velocity model the renderer re-created independently in st74. CI fails if
   that ever stops being true.
4. **st73's mutation list** (55) is the scratch mutation suite again.

## 4. Unavoidable differences from st73

- **FX and lights are st75's** — by request. A scratch inside FX mode drives
  the same transport; what the lights and the FX target do around it is
  st75's.
- **`STSCR3` and `STFX2`** diagnostic lines exist (st74/st75). They add a
  few counter updates and one cycle-counter read per stroke; they change no
  speed, position or timing of the scratch.
- **The rest of the audio block** carries st74/st75's FX-light telemetry, so
  its CPU time is not exactly st73's. The render path, the governor's inputs
  and the scratch's arithmetic are st73's.
- **In the storage model, st73's scrub is governed along the whole of a long
  loop** (four-beat loop: about one block in five), where st74's paired
  feeding was not. That is st73's feeding, accepted on the device (st73
  scrub 8/8); the loop case therefore no longer bounds governed blocks per
  lap. Every beat is still crossed in order, both ways, at every loop
  length.

## 5. Hardware acceptance (short)

Compare against the reference st73 build if you can, the same song, the
same gestures.

1. FUNCTION + one short forward press, then backward: thrown and running
   down, as st73.
2. Rapid alternating presses: st73's wicka response.
3. Hold one direction: slows to the drag, then scrub at 750 ms; forward and
   backward as st73.
4. Release FUNCTION mid-scrub: plays on from there, no jump.
5. Scrub through a latched loop, ½ beat and one bar, both ways: every beat.
6. FX: enter (all eight ×2, master), FUNCTION + Track hold → stem, hold
   again → master, leave (all eight ×2, then normal lights).
7. One pass each: play/pause, pitch, loop resize, reverse, each effect
   latched, volume, FUNCTION 5 s power-off.

Score the scratch and scrub against st73 directly: same / different (and
how).
