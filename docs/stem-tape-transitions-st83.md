# STEM TAPE st83 — Stem-Based Song Transitions

> **Superseded in part by st84.** st83's first hardware session found crackling,
> unclear incoming stems, an unexpected stop and a pitch limit;
> `docs/stem-tape-transitions-st84.md` has the causes and the changes. Where the
> two documents differ — the rocker's release, a song's end during a
> transition, the pitch after one — st84's is current.

st83 adds one thing to st82: the performer can move from the song that is
playing to the next one in the playlist **one stem at a time** — drums, bass,
instruments, vocals — and stay anywhere on the way for as long as they like.

It is an **experimental hardware-validation build**. It does not replace st82.

Each statement below is labelled by where it comes from:

| Label | Meaning |
|---|---|
| **HARDWARE** | reported from a physical SP-1 |
| **SOURCE** | read from the code that is in the build |
| **MODEL** | the production transition, transport, ring and cursor code run on the host against synthetic tape and a modelled streamer — *not* the device |
| **CI** | produced by the firmware workflow on the real toolchain |

**Nothing in st83 has been run on a physical SP-1.** No statement in this
document about how a transition sounds, how much CPU it takes, or whether the
card keeps up is a hardware statement. Section 9 is the list of what has to be
measured and listened to before any of it can be called validated.

---

## 1. Identity

| | |
|---|---|
| Build tag | `st83` (boot banner `STEMTAPE BUILD st83`) |
| Commit | `48f952660869f9525135ec55db6ec4e11ad19bf3` |
| CI | run 48251385880 — all four jobs green (`build`, `stemtape-m0`, `stemtape-player`, `release-report`) |
| Binary | 175,892 B, SHA-256 `a0d922862e2bde2b938be726cf34a34d5eea0197dd05b019bc4e10cdb8f454dd` — `stemtape_player.bin` in the `stemtape-player-audit` artifact of CI run 48251385880 (st82 + 13,260 B; 19.3 % of the 892 KB flash region) |
| RAM | 228,226 B used of 262,144; **33,918 B free**, 1,150 B above the 32,768 B floor (st82: 227,586 used, 34,558 free; st83 adds 640 B) |
| Baseline | `st82` — commit `b541b9d7e7fd73b07c87e6307866ecf55f3443f9` (docs `dcd015e`), 162,632 B, SHA-256 `7e472c49e46e26965ab90d3081366bd7cff87a535483bb90063acc838a107a50` |
| Branch | `claude/stemtape-m0-safety-audit-1vg9pq` |

**Recovering st82.** st82 is untouched: check out `b541b9d` (or take the
`stemtape_player.bin` of the `stemtape-player-audit` artifact of CI run 48212550677) and flash it as before. No
st83 commit rewrites history, and st83 changes nothing on the card — the song
format, the library and the selection block are what they were, so a device
flashed back to st82 plays the same library.

**What was not changed.** The storage format, the library, the transfer
protocol, the companion app and the uploader. No song has to be re-prepared.

---

## 2. What it does

- **Four stems, always four.** The device still decodes four stereo stems.
  During a transition each of the four is read from *either* the outgoing song
  or the incoming one. Nothing is pre-rendered, nothing extra is stored.
- **One stem at a time**, in the order **drums → bass → instruments → vocals**.
  Going back is the same order backwards.
- **A stem crosses in silence.** Through the first half of its step the stem's
  own *transition filter* closes (a two-pole low-pass, 18 kHz down to 120 Hz)
  and then its gain falls to zero. At the middle, silent, its audio source is
  switched to the same stem of the other song. Through the second half it opens
  again. It is never opened on audio that has not arrived from storage.
- **You can stop anywhere.** Two stems of one song over two of the other is a
  place to stay. So is a stem held half-closed.
- **Both songs keep their place.** There is one transport clock. The song the
  clock is *not* on is kept at a fixed musical relationship to it (section 4),
  whether any of its stems can be heard or not. A stem that goes back to a song
  joins it where that song has got to — it does not restart, and it does not
  resume from where it left.
- **Reaching the end completes the change.** With all four stems on the
  incoming song and open, that song becomes the song: the beat lights, loops
  and the selection follow it, and the rocker is the pitch control again.

---

## 3. Gestures

### 3.1 The complete reference

Only the rows marked **new** or **changed** differ from st82.

| Gesture | Action | |
|---|---|---|
| FUNCTION + **tap** VOL+ | Next song (ordinary song change) | **changed**: acts on the *release* of a press shorter than 500 ms. st82 fired 120 ms into a hold. |
| FUNCTION + **hold** VOL+ (500 ms) | **Arm** the next song for a transition | **new** |
| **Hold** ROCKER UP (300 ms, then for as long as held) | Move the transition toward the incoming song — 2 s per stem | **new**, only while a transition is armed |
| **Hold** ROCKER DOWN | Move it back toward the outgoing song | **new**, only while armed |
| Release the rocker | The transition stays where it is | **new** |
| FUNCTION + **hold** VOL− (500 ms) | **Cancel**: walk back to the outgoing song at the same pace, then disarm | **new**, only while armed |
| FUNCTION + tap VOL− | Restart / previous song | unchanged |
| ROCKER **click** (up / down) | Pitch ±½ semitone; double-click ±1 | unchanged — also while a transition is armed |
| FUNCTION + PLAY ×1 / ×2 | Half speed / snap home | unchanged; snap home **also** returns a song to its own tempo if a completed transition left it matched (section 4.4) |
| FUNCTION + ROCKER | Master scratch / shuttle | unchanged |
| FUNCTION + a stem fader | Stem scratch | unchanged |
| PLAY hold / FUNCTION + Track / faders / Tracks / FX overlay | Loop, reverse, volume, solo, FX | unchanged |

### 3.2 How the shared buttons are resolved

Three new gestures use buttons that already meant something. None of the
existing meanings was removed.

**FUNCTION + VOL+.** In st82 this was "next song", fired 120 ms into the press
whether or not the button was let go. It is now timed: let go inside 500 ms it
is "next song", as before, fired on the release; still held at 500 ms it arms,
once, and its release then does nothing. A press shorter than 120 ms is
released on the first reading that says so (rapid taps are as quick as st82's);
a longer one needs two readings in a row, so one bad sample of the button
ladder in the middle of a hold cannot turn "arm" into "load the next song".

**The rocker.** In st82 a rocker *click* was a pitch step and *holding* it did
nothing. With a transition armed — and only then — a hold moves the
transition. A click is still a pitch step: the pitch module commits a single
click 350 ms after the press (it is waiting to see whether it is a
double-click), the hold is recognised at 300 ms, and the click the press began
is withdrawn before it was ever applied. With no transition armed the rocker is
exactly what it was.

**FUNCTION + VOL−.** Unchanged unless a transition is armed. Armed, a tap is
still restart/previous on the release; a 500 ms hold cancels.

**FUNCTION + Volume belongs to navigation only while no loop is running and
the FX overlay is closed** — that is st78's rule and it is unchanged. With a
loop running the pair resizes the loop; with the overlay open it is the
overlay's. In either case neither *arm* nor *cancel* exists. So:

- to **arm**, release the loop and close the overlay first;
- once armed, loops, resizing, the overlay and everything else work as usual;
- to **cancel** while a loop is running, either release the loop first, or
  simply hold the rocker down until the transition is back at the outgoing
  song (it stays armed there, harmlessly, until cancelled).

### 3.3 Lights

| When | Track LEDs |
|---|---|
| Arm accepted | T1 + T4, then T2 + T3 (240 ms) |
| Arm refused | all four, three quick flashes in 250 ms (the existing "failed" pattern) |
| Cancelled | T2 + T3, then T1 + T4 (240 ms) |
| Completed | the existing "next song" chase T1 → T4 |
| While armed | a stem playing the **incoming** song blips its Track LED for 60 ms once a second; a stem **part way across** (filter moving, or silent at the middle) blips four times as often. The blip inverts the LED — a lit one goes dark, a dark one lights — and for the rest of the time the LED is whatever every other layer made it. |

Track LEDs map to stems as elsewhere: T1 vocals, T2 drums, T3 bass, T4
instruments. So a transition lights T2, T3, T4, T1 in that order.

---

## 4. Tempo and alignment

### 4.1 The match (SOURCE: `st_mash_match()`)

Only two numbers per song are used, both already stored by the companion:
`bpm_q8` and `downbeat_frame`. The incoming song is played at

    speed_in = speed_out × bpm_out / bpm_in × 2^octave

with *octave* tried at 0 (matched), +1 (the incoming song in double time) and
−1 (half time). Of the candidates inside the envelope **[0.5×, 1.1554×]** — the
floor is the varispeed's own, the ceiling is the pitch ceiling, which is a
storage-throughput figure — the one that leaves the incoming song nearest its
own speed wins.

Examples (MODEL): 120 → 126 BPM: ×0.952. 70 → 140: double time, ×1.000.
128 → 100: ×1.28 is over the ceiling, so half time, ×0.640.

There is **no key matching and no time-stretching**: a song played at ×0.952 is
also 0.85 semitones flat, exactly as the varispeed would make it.

### 4.2 When the arm is refused

Nothing changes and the "failed" pattern is shown when:

| Reason (`MASH arm refused: n`) | |
|---|---|
| 1 | there is no next song (one song, no library, or the next song's record has not been read yet — section 8) |
| 2 | either song's `bpm_q8` is missing or outside 40–300 BPM |
| 3 | either song's `downbeat_frame` is not inside the song |
| 4 | no octave puts the incoming song inside the envelope |
| 5 | a transition is already armed, nothing is playing, or a song change is in progress |
| 6 | the incoming song's record does not describe a playable song |

### 4.3 The alignment (SOURCE: `st_mash_map_begin()`)

The incoming song's **first downbeat** is laid on the **bar line of the
outgoing song at or before the moment of arming** (4/4 is assumed, as it is
everywhere in this firmware). From then on a bar of one song is a bar of the
other. The incoming song is therefore always entered from its beginning; there
is no cue point to choose.

### 4.4 After completion

The incoming song goes on at the speed the match gave it — there is no jump of
tempo or pitch at the end of a transition. It stays there until the performer
resets it with **snap home** (FUNCTION + PLAY ×2), which now returns the song
to its own tempo as well as zeroing the pitch. A further transition from that
song is matched to it *as it is being played*.

### 4.5 The pitch range during a mashup

The varispeed, half speed and the pitch clicks all work and act on both songs
together. One limit: if the faster of the two songs is being played above its
own tempo (say ×1.05), the top of the pitch range is reached that much sooner,
because no stem is ever read faster than the tape may be read. Both songs give
way together, so they stay in time.

---

## 5. Existing functions during a mashup

Nothing was disabled, at any stage of development or in the build.

| Function | During an armed transition or sustained mashup | Evidence |
|---|---|---|
| Momentary / latched loop | Works. The loop window is carried into each stem's own song: the incoming stems loop the *same bars* of their song. | MODEL: 3 speeds, ≥ 8 laps each, no stem ever rendered outside its window |
| Loop resizing, immutable anchor | Works; st82's rule holds for the clock's stems exactly, and the incoming stems' window keeps its own start. | MODEL: 1 → ½ → ¼ → ⅛ → ¼ → ½ → 1 at 3 speeds |
| Stem reverse | Works for a stem of either song. Released, it rejoins its song where that song has got to. A reversed stem can itself be taken across. | MODEL |
| Master scratch / shuttle | Works: both songs go under the hand, in the ratio of their tempos, and turn round together. | MODEL: shuttle back/forward, rest, 400 random strokes, also inside a loop |
| Stem scratch | Works for a stem of either song: the hand has *that stem's own song* under it — its place, its length and its copy of the loop — and the other three play on. Let go, the stem is back where its song has got to. If the stem is taken across *while it is held*, the change is made in silence, the hand is put down again on the new song where that song is, and the stem opens under it. | MODEL: a stem of each song, inside a loop thrown past both ends, a stem changed across and back while held, and after completion |
| Varispeed, half speed | Work (section 4.5). | MODEL: four speeds, 160 s each |
| Stem volume, solo | Unchanged code; the transition's gain is applied before the mixer. | SOURCE |
| Master and per-stem FX | Unchanged code. The transition filter runs before the mixer and the rack, shares no state with the rack and reads or writes none of its settings (checked in CI). The rack's beat-synced times follow the song's played tempo. | SOURCE |
| PLAY / stop, end of song | Unchanged. The song the clock is on ending is the end of playback, as before. | MODEL (end of song) |
| Ordinary song change | FUNCTION + tap VOL± while armed is an ordinary song change: it abandons the transition and loads the song. | SOURCE |

**Bit-identical when inactive (MODEL).** With no transition armed, the st83
audio block and the st82 sequence render the same samples, leave every head on
the same frame and ask storage for the same reads — across pitch, a loop, a
resize, a reversed stem, half speed and a hand on the tape (535,000 frames).
All 54 host commands and all 18 mutation suites that existed at st82 pass
unchanged against st83's transport.

---

## 6. How it is built (SOURCE)

- **One clock.** `st_transport.h` runs the stems of the song the master is on,
  unchanged. A stem playing the other song is marked `foreign`; the transport
  skips it everywhere and `st_mash.h` moves it: it stands at
  `anchor_other + (clock − anchor_clock) × k`, runs at the clock's rate times
  the tempo ratio, is steered by a small servo, and is re-placed on the same
  run whenever the clock jumps (a loop wrap, a seek, a turn).
- **Per-stem song geometry.** Each stem's head carries its own song's start
  block, length and sector count; the streamer reads each stem with *its*
  song's geometry.
- **Per-stem generation.** What the read-ahead ring stores for a sector is
  `sector + generation`. Switching a stem's source moves its generation, so
  everything the ring held of the old song is unreachable from the next
  instruction on, and a read that was in flight for the old song is published
  under the old generation — stale on arrival, never played.
- **Many rates in one renderer.** The cursor walk takes a rate per lane; lanes
  with identical state and rate share one walk (normally two walks for two
  songs). The unity, locked and grouped paths of st82 are untouched and are
  the only ones run when no transition is in progress.
- **Per-stem loop pins.** A stem on the other song has its own entry/exit pins,
  at the sectors the loop maps to in that song, valid only under the
  generation they were read for.
- **The clock can change song.** When the clock's song has no forward stem
  left (the last one crossed, or was reversed), the clock moves to the other
  song without a seek: the stem that becomes master was already standing where
  the map said.
- **Deferred selection.** Completing a transition changes the selection in RAM.
  It is written to the card only when nothing is playing, with the audio
  thread stood down, by the same hand-shake a song change uses. **No flash
  write happens while a song is streaming.**

---

## 7. Instrumentation

All on the existing diagnostics output; nothing has to be enabled.

**New: the `MASH` line.**

    MASH act= home= clk= pos= dk= op=a,b,c,d mul=x,y arm= done= canc= ref=n,r
         sw= lat=last/max rs= turn= park= flip=n,c err= sil= mr= per=

| Field | Meaning | What to look for |
|---|---|---|
| `act` | a transition is in progress | |
| `home`, `clk` | deck of the outgoing song; deck the clock is on | |
| `pos` | 0–1024, 256 per stem | |
| `dk` | hex: bit k set = stem k on deck 1 | |
| `op` | each stem's opening, 0 silent … 256 open | |
| `mul` | each deck's speed × 1000 | 1000 = own tempo |
| `arm` `done` `canc` | armed, completed, cancelled | |
| `ref=n,r` | arms refused, last reason (section 4.2) | |
| `sw` | stems switched to the other song | |
| **`lat=last/max`** | **transition latency**: blocks (5.33 ms each) from a switch to that stem's first audio | host model with 16 ms reads: 3–12 |
| `rs` `turn` `park` | incoming stems re-placed by a seek; of which for a turn; stems whose place left their song | `rs` should rise only at loop wraps, turns and switches |
| `flip=n,c` | the clock changed song; … cancelling a pending loop wrap | |
| `err` | worst distance of a slaved stem from the map, 1/65536 frame | under 131072 (two frames) |
| **`sil`** | runs in which an incoming stem that should sound was silent | should not climb in steady playback |
| `mr` | runs rendered with two songs on the mixer | |
| `per` | selections written after the fact | |

**Existing lines to read alongside it.**

| Line | Field | Use |
|---|---|---|
| `XPORT` | `ausmx=` | worst audio-block time, µs — **the CPU measurement**. The block period is 5,333 µs. |
| `XPORT` | `u= l= g= i=` | runs by render path. In a mashup the two-song path is counted under `i=` and separately as `MASH mr=`. |
| `XPORT` | `stall= over=` | stalled blocks; blocks over budget |
| `XPORT sil=` | per-stem silent runs / max | underruns per stem |
| `STEMIO` | `rdus= rdusmx= rate=` | storage read time and throughput |
| the budget line | % | audio thread load |

---

## 8. Limitations and unverified assumptions

**Not run on hardware.** Everything in sections 2–6 is SOURCE or MODEL.

1. **`main.c` is not testable on the host.** The audio block in
   `tests/test_mash_gate.c` is a transcription; CI pins the two against each
   other call by call, but a transcription can agree with a `main.c` that is
   wrong in a way the pins do not see. The streamer's per-stem pins, the
   next-song record read and the deferred selection write exist **only** in
   `main.c` and are reviewed, not exercised.
2. **CPU is unmeasured.** With two songs on the mixer the renderer decodes each
   stem separately and walks two cursors instead of one. How much of the 5.33 ms
   block that takes, with FX running and a loop wrapping, is a hardware number
   (`XPORT ausmx=`). If it does not fit, the symptom is `over=` climbing and
   audible glitches during a mashup, not during ordinary playback.
3. **Storage is modelled.** In the model a two-and-two mashup at the pitch
   ceiling reads *fewer* groups than one song at the ceiling (13,338 vs 13,908
   in 32 s), because the envelope holds every stem at or under the ceiling. But
   the two songs are far apart on the card and the reads alternate between
   them; whether the card's read times stay what they are for one song is a
   hardware number (`STEMIO rdusmx=`).
4. **An incoming stem does not stall the mix.** If the clock's own stems miss
   their audio the whole mix pauses together, as before. If an *incoming* stem
   misses, that stem is silent and the rest plays on; it comes back where its
   song has got to.
5. **Sync is only as good as the metadata.** There is no beat tracking. If a
   song's `bpm_q8` is slightly off, or its tempo drifts, the two songs drift;
   if `downbeat_frame` is off, they are offset from the start. 4/4 is assumed.
6. **Sub-frame timing.** Off unity, a stem read above 1× gives up one source
   frame (21 µs) at some sector ends — st82's resampler does this for every
   stem. In a mashup the two songs do it at different moments, so for a few
   milliseconds they are one frame apart before the servo closes it. Not
   expected to be audible.
7. **The hand-over waits for a loop.** If a loop is running when the last stem
   arrives, the audio is complete but the beat lights, the selection and loop
   capture go on counting in the old song's frames until the loop is released.
   Audio is unaffected.
8. **The selection is written late.** After a completed transition the new
   selection is stored only once playback is stopped. Power off before that
   and the device comes back on the song the transition started from.
9. **The next song's record.** It is read ahead of time. Straight after a
   completed transition it has to be read again for the *new* next song, which
   borrows four rows of the loop kit for a few milliseconds; if a loop exit is
   being played from those rows at that moment the read waits, and an arm in
   that window is refused (reason 1).
10. **Stem scratch when the stem changes song.** A stem that is taken across
    while it is being scratched cannot keep its place: the tape under the hand
    becomes the other song's. The hand is put down again where that song is,
    so the fader's position no longer corresponds to where it was first taken.
    (The first st83 build had a defect here — the stem stayed silent under the
    hand until it was let go; the host gate found it and it is fixed in this
    build. Not heard on hardware.)
11. **Dropouts at turns.** When the tape is turned round or a stem is sent
    somewhere new, the sector it needs may not be in memory. For the clock's
    stems that is a brief stall of everything (as in st82); for incoming stems
    it is a brief silence of those stems. In the model this is under 1 % of a
    passage of 400 random strokes; the real figure depends on the card.
12. **RAM headroom is thin.** The transition adds no audio buffer — its state
    is 640 B — but st82 was already close to the floor: st83 has 33,918 B free
    against the required 32,768, so **1,150 B** of headroom is left for
    anything that follows. The floor itself is unchanged and CI enforces it
    (`stemtape` RAM category: 3,015 B of its 4,096 B cap). Stack use on the
    device is not measured; the audio block's frame is 452 B and the
    renderer's 276 B in the linked image.

---

## 9. Hardware acceptance checklist

Use a library with at least three songs whose tempo and downbeat are known to
be right. Capture the serial output throughout. For each item note pass/fail
and, where a line is named, its numbers.

### A. Nothing changed for ordinary playback

- [ ] A1. Boot banner reads `STEMTAPE BUILD st83`.
- [ ] A2. Play a song through with no transition. `MASH act=0 … mr=0`. Sounds as st82.
- [ ] A3. FUNCTION + tap VOL+ changes song; five quick taps move five songs. Note that it now acts on release.
- [ ] A4. FUNCTION + tap VOL− restarts; again within 2 s goes to the previous song.
- [ ] A5. Rocker click = pitch step; double-click = whole step. Holding the rocker does nothing.
- [ ] A6. Loop, resize 1 → ⅛ → 1 (st82's test), reverse a stem, master scratch, shuttle, stem scratch, FX: as st82.
- [ ] A7. Power-off hold works at any time, including during a transition.

### B. Arming

- [ ] B1. Playing, no loop, overlay closed: FUNCTION + hold VOL+. At about half a second: T1+T4 then T2+T3. The song does **not** change. `MASH arm=1 act=1`; the `MASH arm:` line shows the two tempos and the speed.
- [ ] B2. With a loop running: FUNCTION + VOL+ resizes the loop and nothing arms.
- [ ] B3. With one song in the library, or a next song without a tempo: refused, "failed" blinks, `MASH arm refused: n`.
- [ ] B4. Two songs whose tempos are an octave apart (e.g. 70 / 140): arms at ×1.000 with `octave ±1`.

### C. Forward, one stem at a time

- [ ] C1. Hold ROCKER UP. Over about a second the **drums** dull and fade; a moment of no drums; the incoming song's drums fade in and brighten. T2 blips fast, then once a second.
- [ ] C2. Release the rocker with drums on the incoming song. Leave it for a minute. **Do the two songs stay in time?** (`err=` under 131072, `rs=` not climbing.)
- [ ] C3. Continue: bass (T3), instruments (T4), vocals (T1), in that order.
- [ ] C4. Is there any click at the moment a stem is silent? Any click as it re-opens?
- [ ] C5. At the end: "next song" chase; `MASH done=1 act=0`; the beat lights follow the new song; **no jump of pitch or tempo**.
- [ ] C6. `lat=last/max` — note it.

### D. Backward and cancel

- [ ] D1. Take drums and bass across. Wait 20 s. Hold ROCKER DOWN until bass is back. **Is the outgoing bass where the outgoing song now is** (in time with the outgoing vocals), not where it left and not from the start?
- [ ] D2. Take it across again: it joins the incoming drums in time.
- [ ] D3. FUNCTION + hold VOL−: everything walks back; T2+T3 then T1+T4; `canc=1`. The outgoing song is exactly as before.

### E. Every existing function during a mashup (drums + bass across)

- [ ] E1. **Loop** (momentary and latched), one bar. Do all four stems loop cleanly, the incoming ones the same bar? **Listen for a gap in the incoming stems at each wrap** — that is what their own loop pins are for (limitation 1).
- [ ] E2. **Resize** 1 → ½ → ¼ → ⅛ → ¼ → ½ → 1. Same bars at the end, both songs.
- [ ] E3. **Reverse** an outgoing stem; release. Reverse an incoming stem; release. Each comes back in time.
- [ ] E4. Take three stems across, then **reverse the vocals**. Playback continues; `flip=` rises by one. Release.
- [ ] E5. **Master scratch** and **shuttle** both ways. Both songs move together and come back in time.
- [ ] E6. **Stem scratch** an outgoing stem, then an incoming one. Each is its own song under the fader; the other three play on; let go, it is back in time.
- [ ] E6b. Hold a stem scratch on the *next* stem due to cross and move the transition past it with the rocker. The stem goes quiet, then comes back under the fader as the incoming song. No click, no stuck silence.
- [ ] E7. **Pitch** clicks up and down; **half speed**; **snap home**. Both songs follow, in time.
- [ ] E8. **Faders, solo** on stems of each song.
- [ ] E9. **FX**: master, then on an outgoing stem, then on an incoming stem. Echo and stutter in time. Move a stem across with an FX on it.
- [ ] E10. **Stop and play** mid-mashup. Resumes as a mashup.
- [ ] E11. Start a loop, then move a stem across inside it.
- [ ] E12. FUNCTION + tap VOL+ while armed: an ordinary song change; `act=0`.

### F. Measurements

For each: ordinary playback; armed with nothing across; two-and-two; three-and-one; two-and-two with a one-bar loop; two-and-two with FX on; two-and-two at the top of the pitch range.

- [ ] F1. `XPORT ausmx=` (µs, against 5,333) and `over=`.
- [ ] F2. The budget line's audio %.
- [ ] F3. `STEMIO rdus= rdusmx= rate=`.
- [ ] F4. `XPORT stall=` and `XPORT sil=`; `MASH sil=`.
- [ ] F5. `MASH lat=last/max` over at least ten stem switches.
- [ ] F6. `MASH err=` after five minutes of two-and-two.

### G. Ends and edges

- [ ] G1. A short incoming song: let it run out during a mashup. Its stems go silent; the outgoing song plays on.
- [ ] G2. Let the outgoing song end during a mashup. Playback ends as it does without one.
- [ ] G3. Arm in the first bar of a song.
- [ ] G4. Complete a transition, **stop**, power off, power on: the new song is selected. Complete another, power off **without stopping**: the device comes back on the earlier song (limitation 8).
- [ ] G5. Complete A → B, then arm B → C straight away. If refused once (limitation 9), try again a second later.
- [ ] G6. Complete with a loop running; release the loop; the lights move to the new song then (limitation 7).
- [ ] G7. Thirty minutes of transitions, loops and scratching: no lock-up, power-off still works, `XPORT over=` and `stall=` noted.

---

## 10. Tests and CI

| | |
|---|---|
| New host gate | `tests/test_mash_gate.c` — 19 cases, 762 checks. Every rendered sample names its song, stem and frame. |
| Its mutation suite | `stemtape_player_mash_mutations.py` — 36 mutations (of production source, and of the gate's copy of `main.c`'s wiring where the code is `main.c`'s), all turn the gate red |
| Song-navigation gate | 19 cases, 125 checks (tap / hold / arm / cancel added) |
| LED acceptance matrix | 17 cases, 597 checks. New case: every frame with a transition armed is compared with the frame the same inputs give without one — the side row and the other stems' LEDs never differ, a stem's own LED differs only inside its 60 ms and is inverted there, nothing shows when stopped, and ARM / CANCEL are drawn whole. Four new mutants in the LED suite (42 in all), all red |
| Regression | every host command and mutation suite that existed at st82 |
| Wiring check | a new item pins `main.c`'s transition hooks against the gate's audio block, call by call; six existing pins updated where st83 changed pinned text, each with its reason |
| CI | run 48251385880 — all four jobs green (`build`, `stemtape-m0`, `stemtape-player`, `release-report`) |
| Compilers | Firmware: `arm-zephyr-eabi-gcc` 12.2.0 (Zephyr SDK 0.17.4), as st82. Host gates in CI: gcc 15.2.0 (the `ubuntu-26.04` runner); locally also gcc 13.3 |

**A host-compiler note.** The first st83 CI runs failed one check of the new
gate ("silent at its middle") on the runner only. The cause is gcc 15.2's
optimiser, not the firmware source: the test loop that walks the envelope —
forty lines of unsigned arithmetic — is compiled wrongly by gcc 15.2 at `-O2`
(it reports an opening other than 0 and then prints 0), and the same loop with
no project header goes wrong the same way, while gcc 13, clang 18, gcc 15.2 at
`-O1`, and the address and undefined-behaviour sanitizers all agree on the
right answer. The check now takes each point through a call the compiler
cannot fold, and the gate, its mutants and every other host command pass
under gcc 15.2 as well as gcc 13.3. The firmware image is built by a different
compiler (arm gcc 12.2, unchanged since st82), so this says nothing either way
about the image.

What the gate covers, by the request's own list: song identity and source
frame for every rendered stem; forward and backward progression; sustained
mashups (160 s at four speeds, no re-placement, drift under a tenth of a frame
at or below 1×); the tempo match and bar alignment; completion and
cancellation; loops, resizing, reverse, the hand on the tape, a hand on one
stem, varispeed during a mashup;
late storage, a stale read with colliding sector numbers, starvation and
recovery; the ends of both songs; storage demand; and bit-identity with st82
when inactive. RAM and CPU are CI's and hardware's respectively.
