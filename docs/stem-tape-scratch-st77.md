# Stem Tape st77 — independent stem scratching

Base: st76 (`c63e299`, hardware-validated, 22/22). Master scratch and scrub
are st76's, untouched: `st_scratch.h` and `st_transport.h` are not modified,
and with no fader gesture the audio block takes the same path it took in
st76 (the transport gate's output is byte-identical before and after the
change).

**Nothing in this document was heard or measured on the device.** Every
number below is from host gates against a modelled streamer, tape and fader
rail, or is arithmetic. §9 lists what only hardware can say.

---

## 1. The gesture

Hold **FUNCTION** and move **one stem's fader**. That stem follows the fader
— up is forward, down is backward, still is still — while the other three
play on as one tape. Release FUNCTION and the stem is back with them.

| | |
|---|---|
| Takes a stem | its fader travelling 48 counts (1.3 % of travel) from where it stood when FUNCTION went down, seen on two consecutive readings of that fader |
| Distance | 6.5 frames of tape per count: the whole travel is half a second of audio |
| Speed | whatever the hand does, up to twice the record's own speed; a faster hand slips (the excess is given up, not played later) |
| At rest | the playhead is exactly still and the stem is silent (ramped, 2.7 ms) |
| Release | FUNCTION up — or anything in §3 that takes the hand |

The fader's absolute position means nothing; only its travel since it took
the stem does.

## 2. How it works, and why this way

st55 attempted this by moving the scratched stem's stream, and stranded it
(postmortem 2.7b, 2.9). st77 does not move a stream at all.

- **The scratched stem stays an ordinary member of the transport.** Its
  stream keeps the master's frame and fraction, block after block, through
  loop wraps and pitch, exactly as a stem whose storage is late already does
  — silent, moving with the master. The transport is told not to wait for it.
- **A voice takes its place in the mix**: a second small playhead that reads
  the *same stem's ring* wherever the fader has taken it — real source
  audio, linearly interpolated, inserted between the decode and the mixer.
  So the stem's own fader gain, mute and solo, the meters, the FX rack in
  either scope, master volume and the loop seam all see the scratched stem
  exactly as they would see it playing.
- **Release is not a resynchronisation.** The voice stops, the stem's ring is
  asked for the master's sector again, and when that sector and the two
  after it are in memory the stem is faded in: at the master's frame and
  fraction, because it never had any other. No seek; the other three stems
  are not read, moved or re-requested.

New code: `src/st_stem_scr.h` (pure, shared by `main.c` and the gates).
`main.c` gains glue only. `st_transport.h`, `st_scratch.h`,
`st_stem_stream.c`, `st_stem_bufmbox.*`, `st_rs_cursor.h` are unchanged.

## 3. Ownership — one transport owner per stem, decided the same way every time

| Situation | Outcome |
|---|---|
| Master scratch (FUNCTION + rocker) begins while a stem is scratched | **Master scratch wins.** The stem is let go and rejoins; all four move as one tape. Enforced twice: the gesture is blocked by anything on the Volume rail, and the audio thread detaches nothing while the master's word is on |
| A fader moved during a master scratch | Nothing |
| The stem is playing reversed | Never detached (gesture and audio thread each refuse) |
| FUNCTION + Track (latch, reverse, FX target), PLAY, a Volume button | Ends the stem scratch; the stem rejoins. The other gesture proceeds as in st76 |
| A second fader moves while the first is still moving | Ignored |
| A second fader moves after the first has been still 150 ms | Takes over: the first stem is let go (and rejoins), then the second is taken. One stem at a time |
| The song stops, ends or is reloaded | The hand is off; nothing waits to come back |
| FUNCTION released | Session ends, always |

## 4. Fader and volume

- While FUNCTION is down the ordinary fader→volume poll does not run (as in
  st76), so the fader under the hand cannot change its stem's volume.
- After release, **the scratched stem's volume stays where it was** until its
  fader is brought back to within 3/256 of it (about 43 counts) or across
  it; then the fader is an ordinary fader again. No jump.
- Jitter: a 48-count distance gate with two consecutive readings to take a
  stem; an 8-count backlash on the owner's reading so a still fader moves
  nothing.

## 5. Loops, pitch, FX

- **Pitch**: the other three stay at the song's pitch. The scratched stem
  moves at the speed of the hand; release rejoins at the master's frame and
  fraction at every pitch (gate: 0, +5, −7, +12).
- **Loops** (momentary and latched): the master laps exactly as before. A
  stem inside the loop is **held inside it** — it stops at the loop's ends
  as it does at the song's, and the first movement away is heard. Release
  puts it at the master's place in the loop. Loop release semantics are
  unchanged.
- **FX**: master and stem-targeted effects process the scratched stem like
  any audio, because it enters the frame before the rack. A stem scratch
  arms with FX mode open and changes no latch, target or effect.

## 6. Storage, ADC and power

| st55 failure | st77 |
|---|---|
| ADC traffic (14–16 conversions a pass) | **No conversion added.** Still exactly 10 `ladder_read()` call sites and three conversions a pass. The gesture uses the one fader reading the power service already takes under FUNCTION, and may only say *which* fader the next pass reads |
| Phantom Track presses from that traffic | Same rail traffic as st76 |
| Storage starvation | The voice reads whole batches from its own stem's ring only, never faster than two thirds of the tape it has in memory per block. The streamer's rotation gives each stem at most one read per round. Gate: 9 s of hard scratching, 0 stalled blocks, 0 silent blocks on the other three; reads 284 / 535 / 284 / 284 |
| Stem separation | No stream is moved. Every block: all ordinary stems at the master's frame and fraction |
| Crackling at edges | Every edge is a 2.7 ms ramp (take, rest, release tail, rejoin) |
| Broken power-off | The power service is unchanged and reads no stem-scratch state. A fader at rest under FUNCTION powers off at 5.000 s, with a stem under the hand or not |

RAM floor (32,768 B free) — see §10.

## 7. Lights

- The scratched stem's **Track LED is held steady**: full while the stem is
  moving, mid-level while it is held still. It is the one Track LED not
  following the music.
- The **side row** shows direction as master scratch does (`. # # .` still,
  `. . # .` forward, `. # . .` backward; outer LEDs when an effect holds the
  middle two).
- The other three Track LEDs, the loop chase, effect lights, reverse and the
  FX acknowledgements are unchanged; the acknowledgement is still topmost.
- With FX mode open an engaged effect keeps its Track LED.
- Gone on the frame the hand is off. A resting hand shows the power
  countdown after 0.4 s, as a resting master-scratch hand does.

## 8. Diagnostics

`STSSC g=takes,releases,switches a=takes,blocks cap= miss= vmx= rj= nz= hold=`

`cap` blocks storage set the stem's speed · `miss` blocks its head stood on
tape not in memory · `vmx` peak frames/block (512 = 2×) · `rj` most blocks a
stem took to come back · **`nz` the furthest a fader that never took a stem
read from its FUNCTION-down position — the fader-noise measurement the
thresholds are waiting for** · `hold` stems whose volume awaits their fader.

## 9. Limitations

1. **Not heard.** Feel and sound are untested: 6.5 frames/count, the servo
   (≈40 ms to 90 % of a step, ≈21 ms behind a steady hand), the 2× ceiling
   and the ramps are arithmetic choices.
2. **Fader noise is still unmeasured** (postmortem M3). 48 / 8 counts are set
   against the power governor's validated 16-count bound. If the rail is
   noisier, a stem may be taken by jitter; if `nz` stays far below 48 the
   gate could be made finer.
3. **First movement**: a stem is taken up to ~90 ms after its fader starts
   moving (gate), and the first 48 counts are not played.
4. **Power clock and slow drags.** The owner's fader is read every pass, so
   the power service's "fader in use" (16 counts between readings) now
   corresponds to about a quarter of the record's speed. Five seconds under
   FUNCTION with the fader at rest *or dragged more slowly than that* powers
   the device off; the countdown shows from 0.4 s.
5. **Loops clamp, they do not wrap** for the scratched stem. A loop engaged
   while the stem is outside it does not hold it until it enters.
6. **Storage bounds fast scratching.** Sustained travel is limited by one
   ring of six sectors; in the model the voice was held back in 13 % of
   blocks of a deliberately excessive scratch. On the device this is unknown.
7. **Rejoin gap.** After release the stem is silent until its ring holds the
   master's sector and two more: 2–6 blocks (10–32 ms) in the model.
8. **Taking a stem inside a loop's pinned sectors** can start with a short
   silence: the voice reads the ring, not the loop pin.
9. **Master scratch straight after a stem scratch** may be slowed for the
   first few blocks while that stem's ring returns (≤ 6 stalled blocks
   allowed by the gate).
10. **Audio-thread cost of the voice is not measured.**
11. A fader that was *not* the scratched one but was moved under FUNCTION
    still jumps its volume on release — st76's behaviour, unchanged.
12. One stem at a time.

## 10. Verification

| | |
|---|---|
| New gate `test_stem_scratch_gate.c` | 18 cases, 1,262 checks: gesture and jitter, direction and distance, stationary, rhythm and speed, release at four pitches, de-click, volume takeover, switching, master-scratch priority, reverse, loops (three pitches + short loop), momentary loop, FX, storage (four scenarios), power hold, control safety, song edges, two-minute soak |
| Its mutations | 39, all red |
| Existing gates | all pass unchanged; transport gate output byte-identical with no stem detached; master scratch gate 20 cases / 4,351 checks |
| LED matrix | 15 cases, 524 checks (new stem-scratch case) |
| Wiring check | new section M (13 properties) pins `main.c`'s glue to the gates' transcription, incl. 10 `ladder_read()` sites and the power service reading no stem-scratch state |
| Static | declaration order, link closure, RAM ownership, power liveness |

Build identity and resource usage: §12.

## 11. Hardware acceptance (focused)

Play a stem song. Note `STSSC` before and after if a console is attached.

**Stem scratch**
1. FUNCTION alone, 3 s, faders untouched → no stem changes; nothing audible.
2. FUNCTION + fader 1 up → vocal scratches forward; other three unaffected.
3. Same, down → backward.
4. Rapid up/down → rhythmic scratches following the hand.
5. Slow vs fast strokes → pitch follows hand speed.
6. Hold the fader still → that stem silent, others playing.
7. Release FUNCTION → stem returns in time with the others, no click.
8. Repeat 2–7 for faders 2, 3, 4.

**Volume**
9. After 7, the stem's volume is what it was; moving the fader changes
   nothing until it reaches the old level, then follows normally.

**Ownership**
10. Scratch fader 1, stop, move fader 3 → fader 3's stem scratches, stem 1 back.
11. During a stem scratch press the rocker → master scratch takes over as in st76.
12. FUNCTION + Track double-tap (reverse) during a stem scratch → reverse works.

**Composition**
13. Stem scratch at pitch +5 and −5; release → in time.
14. Latched loop: scratch a stem, release → stem back in the loop, loop intact; release the loop normally.
15. With a latched effect on master, and on the scratched stem → effect applies.

**Lights**
16. The scratched stem's Track LED is steady; side row shows direction;
    everything normal on release.

**Safety / regression**
17. FUNCTION 5 s, faders still → power off (also with a stem taken and held still).
18. 20 s of active scratching → does not power off.
19. No crackle, no phantom solo/track presses, no stem out of time afterwards.
20. One pass each: play/pause, pitch, loop resize, reverse, each effect,
    master scratch and scrub (should be exactly st76).

Report `STSSC` `nz=`, `cap=`, `miss=`, `rj=` if available.

## 12. Build identity and resources

| | |
|---|---|
| Build tag | `st77` (boot banner `STEMTAPE BUILD st77`) |
| Commit | `1e5e600d5ea2c8bf5474186661659ee508632f34` (firmware change: `651d5c0`) |
| Binary | 142,364 B (st76: 137,180; +5,184) |
| SHA-256 | `3998af7d6c7bcc15b01c8b4a732a6b406d06c305993719b8f69df15e2d2a0f1f` |
| RAM | 224,990 B used, **37,154 B free** — 4,386 B above the 32,768 B floor (st76: 37,410 free; st77 costs 256 B) |
| Stack frames | `stem_audio_block` 396 B (st76: 380), `stem_render_run` 252 B (st76: 228), `st_fx_process_block` 100 B |
| ADC | 10 `ladder_read()` call sites, as st71–st76 |
| CI | run 47585740178 — four jobs green; 87 steps in the firmware job |
| Mutations | 300 across 15 suites, all red: stem scratch 39 (new), scratch 55, LED 38, FX composition 36, FX rack 29, transport 25, loop resize 12, song end 12, reverse resync 11, resampler cursor 11, resample lock 8, volume route 7, loop pitch 6, reverse composition 6, reverse start 5 |

The audio thread's CPU time with a stem under the hand is not in this table:
it has not been measured.

## 13. Recoverable checkpoints

| Build | Commit | |
|---|---|---|
| st71 | `d034401` | hardware-validated baseline, 50/50 |
| st73 | `7db38e3` | the scratch and scrub reference |
| st74 | `f950cd4` | hardware-validated non-scratch checkpoint, 37/47 |
| st76 | `c63e299` | **hardware-validated, accepted, 22/22** — master scratch and scrub |
| st77 | `1e5e600` | this build; not yet on hardware |
