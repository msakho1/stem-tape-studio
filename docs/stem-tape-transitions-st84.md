# st84 — transition audio, pitch and playback stability

**Status: built, CI-tested, NOT hardware-tested.** st84 answers the first
hardware session on st83. It is an experimental hardware-validation build on
top of st83; **st82 remains the stable production firmware** and is untouched.

Every claim below carries one of four labels, and they are not
interchangeable:

| Label | Means |
|---|---|
| **HARDWARE** | reported from the device (st83's first session; nothing from st84 yet) |
| **SOURCE** | read in the firmware source |
| **MODEL** | shown by a host test that links the production modules; storage and timing are modelled |
| **EMULATED** | Cortex-M4 instruction counts of the production render code in an emulator — a count of instructions, not device time |

No diagnostics output from the st83 session was available, so **no cause in
this document is confirmed on hardware**. Section 7 is the capture that
confirms or refutes each one.

---

## 1. Identity

| | |
|---|---|
| Build tag | `st84` (boot banner `STEMTAPE BUILD st84`) |
| Commit | `31009f322c7bfd63ff85c5f493a5e6ba73ff4428` |
| CI | run 48337848434 — all four jobs green (`build`, `stemtape-m0`, `stemtape-player`, `release-report`) |
| Binary | 178,568 B, SHA-256 `60cca8f5d0a1312e1f13759fb60ee9f3d0fa357ad52ec1bee397c1a00c637ead` — `stemtape_player.bin` in the `stemtape-player-audit` artifact of CI run 48337848434 (st83 +2,676 B) |
| RAM | 228,226 B used of 262,144; **33,918 B free**, 1,150 B above the 32,768 B floor (st83: 228,226 used, 33,918 free; st84 +0 B) |
| Development baseline | `st83` — `48f952660869f9525135ec55db6ec4e11ad19bf3`, 175,892 B, SHA-256 `a0d922862e2bde2b938be726cf34a34d5eea0197dd05b019bc4e10cdb8f454dd` |
| **Stable production firmware** | **`st82`** — `b541b9d7e7fd73b07c87e6307866ecf55f3443f9` (CI run 48212550677), 162,632 B, SHA-256 `7e472c49e46e26965ab90d3081366bd7cff87a535483bb90063acc838a107a50` |

Not changed: the storage format, the library, the uploader, the companion app,
the number of rendered streams (four), the transition architecture (one clock,
a fixed tempo map, per-stem source assignment). No feature was added and none
removed.

---

## 2. What was reported, and what was found

| Reported (HARDWARE, st83) | Found | Evidence | Changed in st84 |
|---|---|---|---|
| Crackling during transitions, and in a sustained intermediate mashup | The two-song render path is the most expensive the firmware has ever run — more per output frame than the four-independent-cursor path that st65 measured overrunning the audio block. It runs on every frame of a mashup, at any pitch. | EMULATED (section 3) + SOURCE (st65/st68 history) | A two-cursor walk: the same samples at about 60 % of the cost |
| Incoming stems not clear or distinct | A stem left part way through its crossing stays filtered — by design of the envelope, and the rocker only stopped *exactly* on a stem's boundary by luck. Let go at 85 % the drums sit behind a 4 kHz low-pass indefinitely. Completed stems themselves were never attenuated. | SOURCE + MODEL | The stem in flight always finishes its crossing |
| Playback stopped in an intermediate mashup; PLAY needed | The outgoing song reaching its last frame ended playback, whatever the incoming song was doing — and left two songs on the lanes, so the PLAY that followed rewound both. A transition made near the end of a song runs straight into this. | SOURCE + MODEL (st83's own test asserted it) | The other song takes the clock and plays on; a true end leaves one song |
| After a completed transition the song could be pitched down but not back up | The +2.5 semitone ceiling was applied to the performer's rate; the matched multiplier was applied underneath it. A song matched 4 semitones down topped out at −1.5. | SOURCE + MODEL | The pitch is the song's effective rate; range and grid are its own |

**Is the stop related to the crackle?** The end-of-song rule is a separate
defect: it does not need a crackle to happen, only a song to end. But a
processor overrun has its own route to a stop — the audio thread starves the
streamer and the control thread, and after 4 s the watchdog resets the device,
which comes back stopped. The two are told apart on the device by `MASH2 ovr=`
/ `eof=` against a boot banner (section 7). Both are addressed; which one it
was is **not known**.

Two things that were looked for and **not** found:

- **Storage.** In the model a two-and-two mashup reads fewer sectors than one
  song at the pitch ceiling, the streamer's per-pass work is the same as for
  one song, and nothing in the transition's storage services runs more than
  once per event. No storage change was made. The device's read times with two
  songs alternating on the card remain unmeasured.
- **Renderer arithmetic.** A new observer follows where every rendered frame
  came from (section 6). In a sustained mashup at or below 1× there is not one
  step in 7.7 million frames per lane; above 1× there is only the one-frame
  shortfall st82's resampler has for any song, about once a second. No
  truncated block, no re-placement. So the model gives no arithmetic source of
  crackle — which is why the processor is the leading explanation and not the
  only one.

---

## 3. The processor (EMULATED)

`tests/render_cost_m4.c` compiles the production cursor, decode, mix and
transition-filter code for Cortex-M4 and counts instructions per 256-frame
block in QEMU (arm-none-eabi-gcc 13.2, `-Os`, the render function at `-O2` as
in the firmware). **These are instruction counts, not microseconds**: the device's
cycle cost depends on the flash, the cache and the rest of the audio block. The
*ratios* are what matter, because two of the rows are paths the device has
already answered for.

| Render path | Instructions per output frame | Known on hardware |
|---|---|---|
| Unity (ordinary playback, pitch at zero) | 49 | clean |
| Locked walk (any pitch, one song) | 219 – 243 | clean across the pitch range (st68 →) |
| Grouped walk (one stem reversed, pitched) | 464 – 472 | clean at +2.5 st (st68) — the most expensive path that is |
| Four independent walks | 494 – 500 | **overran the block at +2 st and above** (st65) |
| **st83 mashup** | **540 – 573**; 589 with a stem crossing | crackled |
| **st84 mashup** | **321 – 346**; 366 with a stem crossing | not tested |
| Mashup with a stem reversed (general walk, both builds) | 609 | not tested |

st83's mashup cost more than a path the device is known not to afford at high
pitch, and it paid that at *every* pitch — a mashup never takes the unity path.
st84's is below the grouped walk, which the device does afford.

For scale: at 64 MHz and 48 kHz the whole core is 1,333 cycles per output
frame, and an instruction is rather more than a cycle.

What this does not establish: that the processor *was* the cause (no `over=`
figure exists), or that 330 instructions fit — the rest of the audio block (FX
rack, mixer, I²S, bookkeeping for about three runs a block against one and a
half) is not in the count. `MASH2 us=` and `over=` are the measurement.

**A stem reversed during a mashup still takes the general walk**, in both
builds. If crackle remains only with a stem reversed, that is why.

---

## 4. What changed

### 4.1 Two songs are two cursors (`st_rs_cursor.h`)

st83 walked a general partition of the four lanes, finding each group's lead
again on every frame. st84 resolves the partition once per run into two cursors
and walks each once. It is not a new arithmetic: every clamp, index, fraction
and carried frame is formed as before, and the gate compares the two walks
sample for sample (section 6). A partition with three or four leads is not a
pair and takes the general walk, unchanged.

### 4.2 The stem in flight finishes (`st_mash_gest.h`) — **a behaviour change**

st83: release the rocker and the transition stops where it is. st84: it stops
on a whole number of stems.

- Let go with a stem part way across and it **carries on, at the same pace and
  in the same direction, to the end of that stem's crossing**, and stops there.
- A stem that had only just been started — under 375 ms of travel
  (`ST_MASH_COMMIT`) — **goes back** instead, so letting go a moment late at
  the end of one stem does not send the next.
- Held across a boundary, it does not pause at it.
- Cancel, arm and complete are unchanged.

The performer can still rest at any intermediate *mix* — zero to four stems
across — but no longer with a stem held half-filtered. This departs from
st83's "release = hold position" where "position" meant a point inside a
stem's sweep; it is the direct answer to "a completed stem must play at full
range", because a stem can no longer be left incomplete.

### 4.3 A song that runs out (`st_mash.h`: `st_mash_song_over()`, `st_mash_end()`)

- A song ends with a stem of the other song playing forward: **that stem takes
  the clock and playback goes on**, with no seek and no dropped frame. The
  stems still assigned to the song that ended are silent — the performer did
  not send them across, so they are not sent — and they come back if the tape
  is wound back inside that song. The beat lights and the loop follow the song
  that is playing.
- Nothing else is playing: **that is the end of playback**, and of the
  transition. Every lane is pointed at the song the clock was on, which becomes
  the song and the selection. PLAY restarts one song.
- Armed with no stem across: the song's end is simply its end.

### 4.4 The pitch (`st_pitch.c`, `st_pitch.h`)

The pitch is the song's **effective rate against its own tempo** — the
performer's rate times whatever a transition matched the song to.

- The range is −12 … +2.5 semitones **of the song's own tempo**, as for any
  song.
- A matched tempo is where the pitch **starts**. Nothing moves at the
  hand-over: the rate before completion is the rate after it.
- From an off-grid start the first step lands on the grid point next to it.
  A song matched at −3.86: up gives −3.5, −3.0 … **0.0 exactly** … +2.5; down
  gives −4.0, −4.5 … −12. A double click is one grid point further than a
  single.
- At 0.0 the song is at exactly its own tempo and takes the unity path again.
  No reset is needed; snap home still works and does the same in one gesture.
- With a transition in progress the steps are the outgoing song's and both
  songs keep their multipliers; the ceiling binds on **whichever song is
  faster**, so the pitch stops where the faster song reaches +2.5 of *its*
  tempo.
- Arming with the pitch above zero: the match is made inside what the pitch
  leaves of the ceiling. (st83 matched as if the pitch were at zero and then
  slowed both songs the moment it armed.)

How it is held: when no transition needs the multiplier, a step states the
song's rate outright and the audio thread sets the multiplier back to one on
the same block it first reads the new rate — one word, so there is no block
rendered with one and not the other. With every multiplier at one this is
st82's pitch code path, to the bit.

### 4.5 Diagnostics (`main.c`)

`MASH mr=` becomes `mr=n,p` and a second line is added:

    MASH2 blk= us=avg/max over= ovr= end= eof= pit=r/e fold=

| Field | Meaning |
|---|---|
| `blk=` | audio blocks timed with a transition in progress |
| **`us=avg/max`** | their mean and worst execution time, µs. The budget is 5,333 |
| **`over=`** | how many ran past it |
| `ovr=` | a song ran out and the other took the clock |
| `end=` | playback ended with a transition in progress |
| `eof=` | songs that ended and stopped the transport (any) |
| `pit=r/e` | performer's rate / the song's effective rate, ×1000 |
| `fold=` | pitch steps that stated the song's rate outright |
| `MASH mr=n,p` | two-song runs; of which on the two-cursor walk. `n − p` took the general walk |

---

## 5. Gesture reference — what differs from st83

| Gesture | st83 | st84 |
|---|---|---|
| Hold ROCKER UP / DOWN, armed | moves the transition while held | the same |
| **Release the rocker** | stays exactly where it is | **the stem in flight finishes** (or goes back if under 375 ms in); rests on a whole number of stems |
| Rocker click, after a completed transition | ±½ semitone of the performer's rate, top +2.5 of *that* | ±½ semitone **of the song's tempo**; first step lands on the grid; top is +2.5 of the song's own tempo |
| The outgoing song ends mid-transition | playback stops | the incoming song plays on |

Everything else in `docs/stem-tape-transitions-st83.md` §3 stands.

---

## 6. Tests

| | |
|---|---|
| Transitions gate | `tests/test_mash_gate.c` — **22 cases, 926 checks** (st83: 19, 762) |
| Its mutation suite | **56 mutations**, all turn the gate red (st83: 36). Four of the new ones are the st83 behaviours themselves |
| Regression | every host command and all 19 mutation suites; the source gates; the wiring check with a new item pinning st84's `main.c` wiring against the gate's |

By the request's list:

| Asked for | Where |
|---|---|
| Sustained mixed-source playback | "a sustained mashup": 160 s at four speeds; every block renders all 256 frames; every frame comes from exactly one rate-step after the last; every two-song run takes the two-cursor walk |
| Completed stem gain and filter restoration | "a stem that has completed its crossing": at 0–4 stems across, there and back, every stem fully open and the filter touching none; the gesture case shows the transition never rests anywhere else |
| Transport continuity | "the ends of the songs": the outgoing song ends, playback does not stop, no frame dropped, no step in the incoming stems; both ending is the end, with one song on four lanes |
| Effective pitch limits | "the pitch after a transition": ceiling +2.5 and floor −12 of the song's own tempo; with two songs the ceiling binds on the faster |
| Gradual restoration to native | thirteen single steps from −3.86 to +2.5 through exactly 0.0, each checked against the speed the tape is actually read at |
| Fractional offsets | matched at ×0.800 (−3.86 st), ×0.75 (−4.98 st) and ×1.0909 (+2.01 st after a step) |
| Repeated transitions, different BPMs | 120 → 150 → 100 with pitch steps between; and "one transition after another" from st83 |
| The two walks agree | "two songs are two cursors": 60,000 randomized runs compared sample for sample, and a whole performance hashed both ways |

**What the tests are not.** `main.c` does not compile on the host; the gate's
audio block is a transcription that CI pins against it call by call. The
control-thread hand-over at a song's end, the pitch context and the
diagnostics exist only in `main.c` and are reviewed, not exercised. Nothing
here says what a transition sounds like.

---

## 7. Hardware procedure

### 7.1 Reading the diagnostics

The device prints its diagnostic block on its USB serial port every 2 s
**while playing, and only while a host has the port open**. Printing costs
time on a thread the streamer shares, so **listen first with nothing attached,
then attach and read once**. The counters are totals since power-on, so one
reading after the test is the whole test.

1. Close the companion app and anything else that may hold the port.
2. Power on (boot banner `STEMTAPE BUILD st84`). Do the test with nothing
   attached to the serial side.
3. **Without stopping playback**, open the port, wait for one complete block
   (it ends with the `STEMIO` line), copy it, close the port.

   - macOS: `screen /dev/tty.usbmodem* 115200` (leave with `Ctrl-A` `K`)
   - Linux: `screen /dev/ttyACM0 115200`
   - Windows: PuTTY → Serial → the device's COM port, 115200
   - any, with Python: `python -m serial.tools.miniterm <port> 115200`

4. Copy these lines: `MASH`, `MASH2`, both `XPORT` lines, `STEMIO`.
5. Power-cycle between tests so each reading starts from zero.

### 7.2 The tests

**T1 — baseline.** One song, pitch at zero, 60 s. Read. This is what "clean"
looks like on this device: note `XPORT ausmx=` and `STEMIO rdusmx=`.

**T2 — sustained mashup, pitch at zero.** Arm (FUNCTION + hold VOL+), hold the
rocker up until two stems have crossed, release, and **leave it for 60 s**.
Listen for crackle. Read.

**T3 — the same with the pitch up.** As T2, then two clicks up (+1). 60 s. Read.

**T4 — crossing.** Arm, then send stems across and back repeatedly for 60 s.
Read.

**T5 — the outgoing song ends.** Arm about 20 s before the end of a song, send
two stems across, and wait past the end. Playback must continue on the incoming
song; then send the remaining stems (rocker up) and let it complete.

**T6 — pitch after a transition.** Complete a transition between two songs of
clearly different tempo. Click the rocker up repeatedly: the pitch must rise a
half semitone at a time to the song's own tempo and on to +2.5 above it.

**T7 — release.** Arm, hold the rocker up for about one second, release, and
do nothing: the stem must finish crossing on its own and be at full brightness
within two seconds.

### 7.3 What the numbers decide

| Reading | Means |
|---|---|
| `MASH2 over=0`, `us=` max well under 5333 | **not the processor** |
| `MASH2 over>0`, or `us=` max near or above 5333 | **the processor.** `us=avg` says how close the ordinary block is; compare T2 with T3 (rate) and T4 (filter) |
| `MASH mr=n,p` with `p` well below `n` | the general walk is being taken: a lane is not joining its song's cursor. Report `n`, `p` and what was held |
| `XPORT stall=` or `MASH sil=` climbing, `over=0` | **storage**: `STEMIO rdusmx=` against T1's |
| `MASH rs=` climbing in T2 (nothing touched), or `err=` over 131072 | **the transport**: a lane is being re-placed; that is a click each time |
| `over=0`, `stall`/`sil` flat, `rs` flat, and it still crackles | none of the above: a defect the model does not have. Report the reading whole |
| Playback stopped, `MASH2 ovr=` rose, `eof=` did not | should not happen in st84: the other song should have played on |
| Playback stopped, `eof=` rose, `end=` rose | both songs ran out: correct |
| Playback stopped and the **boot banner** reappears / counters are back at zero | a **reset** (watchdog), not an end of song — the starvation route of section 2 |

---

## 8. Limitations and unverified assumptions

1. **No cause is confirmed on hardware.** The processor explanation rests on
   instruction counts and the st65/st68 history, not on an `over=` reading.
2. **The count is not the cost.** 330 instructions a frame is the render loop
   alone, on an emulator; the device may still not have room. If T2 shows
   `over>0` the next step is in the audio block around the loop, and the
   reading says how far there is to go.
3. **A reversed stem in a mashup is as expensive as in st83.**
4. **Above 1× the resampler comes up one frame short about once a second**, for
   any song, in st82 as here. In a mashup where the incoming song was matched
   *up*, its stems are above 1× with the pitch at zero. Not changed (it is
   st82's own and "no unrelated changes" applies); not expected to be audible,
   and not heard on st82.
5. **One frame is repeated when the first stem crosses, and one skipped at
   completion** — the renderer leaving and rejoining its unity path, as it does
   on the first pitch click from zero in st82.
6. **The incoming song starts at its first downbeat.** If its drums do not
   come in until bar 9, the incoming drums are silent for the first eight bars
   after arming, however well the transition works. Unchanged; a cue point
   would be a new feature. Worth ruling out when judging T2 by ear.
7. **Sync is the metadata's.** As st83.
8. **Storage with two songs is unmeasured on the device.** As st83.
9. **The control-thread side of sections 4.3 and 4.4 is `main.c` only** — not
   exercised by any host test.
10. **The stem-in-flight rule changes a gesture that had been specified.** If
    resting inside a stem's sweep is wanted after all, it is one constant
    (`ST_MASH_COMMIT`) and one branch to revisit.
11. **RAM headroom is unchanged and still thin**: 33,918 B free, 1,150 B above
    the 32,768 B floor — st84's new state fitted in what the linker had
    already rounded up. The renderer's stack frame grew from 276 B to 332 B
    (the two cursors' state); the audio block's is 452 B as before. Stack use
    on the device is not measured.
