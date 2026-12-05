# Stem Tape st70 — control composition and audio-reactive LEDs

st69 is the hardware-validated FX DSP checkpoint (`docs/stem-tape-fx.md` §10).
st70 changes no effect algorithm and nothing in the transport. It is about the
buttons and the lights: every musical layer — pitch, loop, reverse, FX — has
to stay reachable while the others are in use, and the LEDs have to show all
of them at once.

**Status of the three hardware findings**

| | Finding | Status in st70 |
|---|---|---|
| B | Reverse double-press in FX mode flashes an LED, reverses nothing | **Root cause confirmed, fixed, host-verified end to end** (§2) |
| C | Loop animation disappears in FX mode; LEDs show one mode at a time | **Fixed by design: layered LEDs**, host-verified (§6) |
| A | FX cannot be engaged without first latching a loop | **NOT reproduced. No root cause confirmed.** (§1) |

Everything below marked *host-verified* was run on production code on a host
or in CI. Nothing in this document has been run on the device.

---

## 1. Finding A — FX only after latching a loop: not reproduced

I could not make this happen, and I have not found a cause. That is the
honest state, and st70 should not be read as fixing it.

**What was checked.**

* *The control path, as source.* `st_vol_route.h` (the Volume rail's
  debounce and ownership), `st_fx_ctl.c` (chord, scope, target, momentary,
  latch, parameter), `st_ctl.c` (Track mask, PLAY, loop, reverse), the pass
  that connects them, and `main.c`'s FUNCTION branch. No input to the chord,
  to an effect's engage, or to the published mask depends on a loop. The
  loop appears in exactly one place — `loop_owns_volume`, true only while a
  loop runs **and** PLAY or FUNCTION is held — and it gates the target walk
  and the parameter gesture, not engaging an effect.
* *The audio path, as source.* `st_fx_prepare()` runs every block,
  unconditionally. `st_fx_ins_mode()` decides from "is the rack running" and
  the scope. Neither reads the loop. All four render paths (unity, locked,
  grouped, independent) go through the one insertion point.
* *By execution.* The composition gate now runs the **production control
  pass** from raw rail readings. With no loop at any point: the chord opens
  the overlay, each of the four buttons engages and releases its effect, each
  latches, GLOBAL entry works at the 25 ms cadence a FUNCTION hold imposes,
  and nothing solos, pauses, or changes volume or pitch. All 16 combinations
  of pitch / loop / reverse / FX are exercised, eight of them with no loop.

**What I did find nearby, and fixed, without claiming it is the cause.**

* With the overlay open, FUNCTION + Track toggled the latch on the *press
  edge* and was also half of a reverse double-tap (finding B). A player
  switching between "latch" and "reverse" in FX mode got latches toggling on
  and off under their fingers.
* A FUNCTION press used for an overlay gesture was not marked as used in
  `main.c`'s inherited FUNCTION branch. Released inside 600 ms it was also
  counted as a tap-tempo tap. Inert for a stem song's audio, but it is a
  gesture doing two things.
* With no loop running, FUNCTION-held gestures are decoded by `main.c`'s
  FUNCTION branch at 25 ms per pass rather than 8 ms. The Track ladder needs
  three agreeing reads, so a FUNCTION + Track tap shorter than about 75 ms is
  not seen. (While a loop's FUNCTION press is *consumed* — the pass a loop is
  latched — the branch is skipped and decoding is at 8 ms. That is the one
  loop-dependent difference in timing I can point to. It is a marginal-tap
  effect, not an on/off one, and it is unchanged in st70.)
* In STEM scope the default target is stem 1 (vocal). An effect engaged
  there processes one stem; in GLOBAL scope (FUNCTION held when the chord
  starts) it processes the mix. If the loop was latched with FUNCTION and
  FUNCTION was still down for the chord, the two sessions were in different
  scopes. This is a guess about the hands, not a finding.

**What st70 adds so the next session is decisive.** A diagnostic line, read
after the fact like the XPORT lines (attach the serial console after playing):

```
STFX open=1 scope=S tgt=0 mom=0 lat=2 act=2 par=10,10,7,7 opens=3 closes=2 eng=5 nl=4 lt=1 tg=0 pm=0 rv=0 runs=1820,0 rev=0
```

| Field | Meaning | If FX "does not engage" and this is… |
|---|---|---|
| `opens` | chords resolved to "open" | 0 → the chord is not being recognised |
| `eng` / `nl` | times an effect became active / of those, with no loop | 0 → overlay open but the Track press is not reaching it |
| `runs=s,g` | audio runs the rack processed, STEM / GLOBAL | 0 with `eng` > 0 → control says active, audio is not running the rack |
| `scope` `tgt` | where the rack is | `S` and `tgt=0` → it *is* running, on the vocal stem only |

§9 has the procedure. If `nl` and `runs` both count up while nothing is
heard, the answer is in scope/target or in the effect's audibility on that
stem, and that is a design conversation rather than a routing bug.

---

## 2. Finding B — reverse in FX mode: root cause

**Two lines, in two modules, that were each right on their own.**

1. While the overlay is open it claims every Track button
   (`track_consumed`), so a held effect does not also solo its stem.
2. `st_ctl.c`'s reverse detector read the Track mask *after* those claims
   had been subtracted (`out->track_mask`).

So with the overlay open the detector never saw a Track edge. FUNCTION +
double-tap reached only the overlay, where FUNCTION + Track meant "toggle
this effect's latch" — on each press edge. Two taps toggled the latch on and
off; depending on timing the effect ended latched.

**What the flashing LED was.** The FX overlay's display of an *active effect*
on that Track LED (`decide_fx()`, 1/16-note flash). It was the latch of the
effect on that button. It was never reverse: until st70 the LED module had no
reverse input and drew no reverse state anywhere.

**Why the gates were green.**

* `tests/test_ctl.c` check 36 **asserted the defect as a requirement**:
  "while the FX overlay owns a Track button it is an effect, not a reverse
  toggle".
* The composition gate (`test_fx_compose_gate.c`) *transcribed* `main.c`'s
  control pass. The transcription was accurate; the assumption it carried —
  a claimed Track is hidden from the dispatcher, full stop — was the bug. It
  never tried a reverse with the overlay open, and asserted
  `reverse_toggles == 0` after a latch gesture.
* The gates that render a reversed stem (`test_transport_gate.c` and
  friends) are handed `reverse_req` directly. No gate went from a button to a
  reversed sample.
* The LED tests set `fx_latched` by hand and checked the flash; nothing asked
  what a reverse should look like.

In short: resolved gestures were injected below the point where the two
modules meet, and the one test at that point encoded the wrong contract.

**The fix.**

* `st_ctl.c` detects FUNCTION + Track taps on the **unmasked** ladder. The
  overlay's claim still keeps a claimed Track out of the solo mask.
* One detector decides what a FUNCTION + Track press was. Two taps of the
  same button inside 450 ms: reverse. One tap: reported as `fn_tap`, once —
  when the window closes, or at once when FUNCTION is lifted (in FX mode).
* `st_fx_ctl.c` no longer latches on the press edge. It latches on `fn_tap`.
* A Track pressed under FUNCTION is never a solo (it was, overlay shut, since
  st68: each tap of a reverse gesture cut the other three stems).
* A reverse light now exists, fed from the audio engine's heads (§6).

---

## 3. Production changes

| File | Change |
|---|---|
| `src/st_ctl_pass.h` (new) | The control pass — volume route → overlay → loop tap → consumption → dispatcher — as one function. `main.c` calls it; the gates call the same function. |
| `src/st_ctl.[ch]` | Reverse on the unmasked ladder; `fn_tap` / `fn_tap_track`; `fn_tap_resolves_on_release`; FUNCTION-held Track never solos (`fn_trk`); a superseded single tap is reported. |
| `src/st_fx_ctl.[ch]` | Latch on `fn_tap_mask`; FUNCTION + rocker target walk (`rocker_up_down`, `rocker_down_down`, `rocker_consumed`); a FUNCTION-held press is not a momentary effect or a parameter hold. |
| `src/st_fx.[ch]` | `st_fx_visual()`, `st_fx_vis_level()`: a `const` read of kernel state. **Append-only; no kernel line changed.** |
| `src/st_led_mvp.[ch]` | Layers instead of an overlay tier (§6). |
| `src/main.c` | Calls the pass; marks an overlay-used FUNCTION press as spent; publishes the reversed-heads mask and the rack's visual word from the audio thread; `led_service()` draws from them; STFX diagnostic; tag `st70`. |

Not touched: the four effect kernels, `st_fx_insert.h`, the transport, the
stream, storage, the sector format, MIDI, power, EOF handling. No scratch.

---

## 4. Final gesture map

`Vol−`/`Vol+` are the volume buttons; *rocker* is the pitch rocker; *chord*
is Vol− and Vol+ together (within 120 ms, released within 600 ms).

| Gesture | Overlay shut | Overlay open |
|---|---|---|
| PLAY tap | play / pause | same |
| PLAY hold (450 ms) | momentary loop; release ends it | same |
| PLAY held + FUNCTION | latch the loop | same |
| PLAY tap, loop latched | release the loop (position kept) | same |
| PLAY or FUNCTION held + Vol− / Vol+, loop running | halve / double the loop | same |
| Rocker | pitch ∓1 semitone | same |
| FUNCTION + PLAY ×1 / ×2 | slow toggle / snap home | same |
| Vol− / Vol+ | master volume | master volume — unless an effect is held |
| Chord | open the overlay, STEM scope | close it (latches and scope kept) |
| FUNCTION + chord | open, GLOBAL scope | close it |
| Track hold | solo that stem | **that effect, while held** |
| FUNCTION + Track **×2** (450 ms) | **reverse that stem: engage / switch / release** | **same** ← st70 |
| FUNCTION + Track **×1** | nothing | **latch / unlatch that effect** ← st70: decided on release |
| Effect held + Vol− / Vol+ | — | that effect's parameter (hold repeats) |
| FUNCTION + rocker | (inherited) | **FX target stem ∓1, STEM scope** ← st70, loop or no loop |
| FUNCTION + Vol− / Vol+, no loop | (inherited) | FX target stem ∓1 |
| FUNCTION held 5 s, nothing else | power off | same |

**What changed for the hands, st69 → st70.** Three things, each the smallest
change that removed a collision:

1. *Latch* is still FUNCTION + the effect's button. It now lands when the tap
   is known to be single — on FUNCTION release, or 450 ms after the tap if
   FUNCTION stays down — instead of on the press edge. That is what lets the
   same hands do a reverse.
2. *Target* gains FUNCTION + rocker, which works during a loop. FUNCTION +
   Volume still walks the target when no loop is running and still resizes
   the loop when one is (st69's rule). Nothing was taken away.
3. *FUNCTION + Track never solos.*

No modal state was added. There is still one overlay with two scopes.

**Physical limits, not software choices.**

* PLAY and the four Track buttons share one resistor ladder with PLAY at the
  top: while PLAY is down the Track buttons cannot be read. An effect already
  held stays engaged across a PLAY press; an effect cannot be *started*,
  latched or released, and a reverse cannot be tapped, while PLAY is held.
  Use FUNCTION (latch the loop) to free the hand.
* The Track ladder resolves one button, or Track 1 + Track 3. Two effects can
  be *held* together only as that pair; any set can be *latched*.
* Volume and rocker share a ladder that reports one state: a rocker press and
  a volume press cannot be seen together.
* While FUNCTION is held and no dispatcher has consumed it, the control loop
  runs every 25 ms: a FUNCTION + Track tap must be down about 75 ms. This is
  how reverse has behaved since st68.

---

## 5. Composition contract, as tested

*Host-verified* on the production control pass (`test_fx_compose_gate.c`, 17
cases, 418 checks; `test_reverse_compose_gate.c`, 4 cases, 508 checks):

* FX engages, releases and latches with no loop, in both scopes.
* A latched and a held effect are untouched while a loop is entered, latched,
  resized and released.
* Reverse engages, switches and releases with the overlay open or shut, with
  or without a loop, and the latch on that button does not move.
* Loop resize works with an effect held or latched; the parameter gesture and
  the target walk work during a loop; neither leaks into the other.
* Opening and closing the overlay changes no transport state: no play tap, no
  loop change, no reverse change, no pitch or volume step.
* From each of the 16 pitch / loop / reverse / FX combinations: the rocker is
  one pitch step; Vol+ is one master step; reverse engages, switches,
  releases; the chord opens; a Track engages and releases; effect + Volume
  moves the parameter; FUNCTION + tap latches; FUNCTION + rocker walks the
  target; the loop resizes and releases (or enters and latches). Exactly one
  master-volume step occurs — the intended one — and nothing solos.
* Reverse release returns only that stem to the master position, on the
  master's frame **and** fraction; the loop release keeps the audible
  position (unchanged transport code, re-checked here from the buttons).

---

## 6. LED architecture

### Layers, not a winner

`st_led_mvp_decide()` used to return from an FX tier while the overlay was
open. Now the transport draws its frame first, exactly as with the overlay
shut, and each layer is drawn over it:

| Layer | Draws | Source |
|---|---|---|
| Power / boot / transfer | whole frame (unchanged, still exclusive — safety) | sequence state |
| **Base** | Track row: stem meters, or the loop chase when a loop runs. Side row: S1 loop marker, S4 beat (stopped: battery gauge) | song frame, beat timing, stem meters |
| **FX** | overlay open: Track row = the four effects, over the chase; side row = stems (target / GLOBAL / parameter bar). Overlay shut: S2 = tone effects, S3 = time effects | rack state published by the audio thread |
| **Reverse** | the reversed stem's light, on whichever row means stems | the audio engine's heads |
| Solo | Track row, overlay shut only | Track mask |

Composition is `max()`, never a sum. Effect lights are capped at 200 of 255,
so the loop chase's full-brightness LED stays the brightest on a row it
shares with four effects.

**The loop chase in FX mode** is the same `beat_index` from the same
`st_beat_pulse()` call on the published playhead. The overlay is not
consulted when it is computed, so opening or closing it cannot reset or shift
it, and there is no free-running animation anywhere. *Host-verified*: over
1,500 control passes (12 s) of a latched loop, a device that opens the
overlay, holds and latches effects, moves a parameter and closes it shows the
same chase LED on every pass as one that never opened it, and never two LEDs
at full.

In FX mode the side row's loop marker (S1) and beat (S4) give way to the stem
display; the chase carries the loop.

### Per effect

| | Light | Measured from |
|---|---|---|
| **T1 Filter** | Level of the *filtered* signal. Close the filter on a bright source and the light falls with the sound. | the lowpass's output state (`f_ic2`) |
| **T2 Echo** | A flash as each repeat arrives, each dimmer as the feedback decays; continues after release for as long as the tail; dark when it has rung out. | the delay-line taps the kernel read this block, and its last repeat sample |
| **T3 Distortion** | Level of the *driven* signal: more drive, more light on the same input; follows the input's envelope. | the distortion's output state (`d_lp2`) |
| **T4 Stutter** | On for the first half of each retriggered fragment, off for the second: one flash per retrigger, starting at it. On throughout the first, live pass. | the retrigger state machine (`s_state`, `s_pos / s_play`) |

An engaged effect on a silent stem sits at a low floor (36) rather than dark,
so "on, nothing to process" and "off" differ. The echo's tail has no floor.

**Reverse** is a steady light (150) that blinks **off** on each beat — the
inverse of the beat pulse, and of nothing else on the device. Overlay shut it
is on the reversed stem's Track LED, over its meter. Overlay open it moves to
that stem's side LED: the Track row is effects there, so a reversed stem and
a latched effect on the same button are two different lights in two different
rows. It is drawn only from `g_stem_reverse_pub`, which the audio thread
builds from the heads' own `reverse` flags after applying a toggle.

**Target and parameter.** STEM scope: the target stem's side LED at full.
GLOBAL: all four at 110. While a parameter is being moved (and 700 ms after):
a four-LED bar, five steps per LED.

**Latched effects after leaving the overlay.** The Track row is the stems
again. S2 carries the brighter of filter / distortion, S3 the brighter of
echo / stutter, with the same behaviour as above. (Stopped, the side row is
the battery gauge and they are not shown.)

### How timing is derived from the audio

The audio thread calls `st_fx_visual()` once per block, after the block's
last run. It reads state the kernels already keep and returns one 32-bit
word: three levels (1.5 dB steps, peak-held, falling 3 dB per block), the
stutter's state and sixteenth of its fragment, and which effects are live.
The word goes into one atomic. `led_service()`, in the control thread, reads
the latest word whenever it draws (every 8 ms) and maps it to brightness.

There is no LED-side timer for any effect. An echo's flash is on time because
the level it shows *is* the repeat being read back; a stutter's because its
phase *is* the playhead's position in the fragment.

*Host-verified* with the real rack (`test_led_compose_gate.c`, 6 cases, 612
checks): from one noise burst the echo light flashes within 16 ms of
burst + k × the rack's own delay length, over a repeat present in the
rendered audio, each flash dimmer, one after the button is released, dark no
later than the rack going idle; the stutter light gives one flash per
retrigger (±1 over 24), each within one block of the rack's retrigger
counter moving, at the fragment's period; filter and distortion lights are
ordered exactly as the rendered output level across the parameter range, and
the distortion light correlates above 0.8 with the output level under a
tremolo.

*Not verified, and cannot be on a host:* how any of this looks. Brightness
perception, whether 36 reads as "on", whether the reverse notch is legible at
fast tempi, and whether a parameter bar is readable in 700 ms are hardware
questions (§9 D).

---

## 7. Realtime, memory

**The kernels did not change.** `st_fx.c`'s diff against st69 is append-only,
and the cycle model gives the same figure for every scenario when the st69
and st70 rack sources are built identically.

The LEDs cost the audio thread one call per block.

Candidate: **st70, `0731bad`**, CI run 47448946807, all four jobs green.
128,060 bytes, SHA-256
`8512f46e3616cb829fb5ca46e784948bb693f10034eb81c386b8287ed0e0d2b7`.

| From the linked image | st69 (`3f00538`) | st70 (`0731bad`) |
|---|---:|---:|
| Rack, all four (modelled cyc/frame) | 242.2 | 242.2 |
| Rack, all four, distortion hardest | 322.2 | 322.2 |
| Rack, worst single block | 541.8 | 541.8 |
| filter / echo / distortion / stutter | 46.4 / 65.2 / 118.6 / 12.6 | 46.4 / 65.2 / 118.6 / 12.6 |
| `st_fx_visual` (the LEDs' whole audio-thread cost) | — | 342 cycles per block = 1.34 per frame, 0.10 % of the core |
| FLASH | 126,128 B | 128,060 B (+1,932) |
| RAM used / free (linker) | 224,350 / 37,794 | 224,350 / 37,794 |
| Above the 32,768 B floor | 5,026 B | 5,026 B |
| Stack frames: render run / audio block / rack | 236 / 332 / 100 | 228 / 332 / 100 |

The cycle figures are a model priced from the linked ELF, not a measurement
on the device. The linker's RAM figure did not move: the few tens of bytes of
new state fit inside existing section alignment. No per-sample LED work, no
new audio buffer, no added storage read or ADC conversion.

What the audio thread gained: `st_fx_visual()` (11 loads, 3 CLZ, a short
loop of 8 delay-line taps), one atomic store for its word, one for the
reversed-heads mask, and two counters per rack run for the STFX line. What
the control thread gained: the unpack, and the layer compositing in
`st_led_mvp_decide()` (the same 8 LEDs, a few compares each).

New RAM: 3 hold bytes, 2 atomics, the STFX counters (26 B), a 5-byte
parameter-bar timer, and 5 bytes of new control state. No buffer.

---

## 8. Verification

| Gate | What is real | Cases / checks | Mutations |
|---|---|---|---|
| `test_fx_compose_gate.c` | the production control pass, both ladders, LED decision | 17 / 418 | 24, all red |
| `test_reverse_compose_gate.c` | that pass driving the real transport, stream, mailbox, reverse; tape-encoded samples | 4 / 508 | 6, all red |
| `test_led_compose_gate.c` | the real rack driving the real LED decision | 6 / 612 | 15 (with the matrix), all red |
| `test_st_led_mvp.c` | the LED decision's own rules | 12 / 234 | |
| `test_ctl.c`, `test_fx_ctl.c`, `test_vol_route_gate.c` | each module | 198 / 98 / 56 checks | 7 (vol route), all red |
| wiring check | `main.c` calls the pass once, with the real readings, in order; publishes and unpacks the LED word; reverse light from the heads | J-6, K-1, K-4 | |
| every st69 gate | retained | 47 host builds in CI | 29 (rack), all red |

Mutations for the confirmed defects: **FC-13 / RC-1** (reverse detected on
the claimed mask — the st69 defect), **FC-14 / RC-2** (latch on the press
edge — the flashing LED), **FC-12 / LM-1** (the overlay display erases the
loop chase), **FC-15 / RC-3** (FUNCTION + Track solos), **RC-4** (the engine
ignores a correct request — invisible to any control-flag check), **LM-2**
(an echo tail with no light), **LM-7** (reverse drawn on an effect's LED).

**Host-verified vs hardware-dependent**

| Host-verified | Hardware-dependent |
|---|---|
| Gesture recognition and ownership from raw rail values | Real ladder voltages, bounce, edges dwelling in a neighbouring band |
| Reverse request → engine head → reversed samples → rejoin | That it is *heard* reversed, cleanly |
| LED values as a function of rendered audio and rack timing | Legibility, brightness, PWM |
| Loop chase identical with the overlay used over it | |
| Modelled cycle cost of `st_fx_visual` | Measured audio-thread load; that st69's performance result still holds |
| | **Finding A** |

---

## 9. Hardware acceptance procedure

Flash st70. Serial console **detached** while playing; attach afterwards to
read `STFX` and `XPORT`.

**A. FX without a loop (finding A — do this first, on a fresh boot).**

1. Play a song. Do not touch PLAY or FUNCTION.
2. Press Vol− and Vol+ together, briefly, and release. *Expect:* one side LED
   lights solid (S1, the target stem) and the Track row goes dark.
3. Hold Track 1, then 2, then 3, then 4, a few seconds each. *Expect:* that
   Track LED lights and the effect is audible **on the vocal stem** (STEM
   scope, target 1).
4. Release everything. Press the chord again (close). Hold FUNCTION, press
   the chord, release both (GLOBAL: all four side LEDs dim). Repeat step 3.
   *Expect:* the effect on the whole mix.
5. Stop, attach the console, note the `STFX` line. `opens`, `eng`, `nl`,
   `runs` and `scope` say which link is missing if any step failed (§1).

**B. Reverse in FX mode (finding B).**

6. Overlay open. Hold FUNCTION, tap Track 3 twice. *Expect:* stem 3 audibly
   reversed; **side** LED 3 lit, blinking off on the beat; Track LED 3 dark.
7. FUNCTION + tap Track 3 **once**, release FUNCTION. *Expect:* effect 3
   latches (Track LED 3 lights, following the sound); stem 3 still reversed.
8. FUNCTION + Track 1 twice: reverse switches to stem 1. Again: released.
   *Expect:* the stem rejoins in time, no click, no other stem disturbed.
9. Close the overlay; repeat 6 and 8. *Expect:* the reverse light on the
   **Track** LED; the other stems do **not** cut out during the taps.

**C. Composition.**

10. Latch a loop (PLAY hold, tap FUNCTION). Open the overlay. *Expect:* the
    chase keeps stepping on the Track row.
11. Hold an effect; FUNCTION + Vol− / Vol+ resizes the loop; the effect
    stays; the chase follows the new length.
12. Effect held + Vol±: the parameter moves; the side row shows a bar.
13. FUNCTION + rocker: the target stem moves (side LED); pitch does not.
14. Rocker alone: pitch moves; nothing else.
15. PLAY: the loop releases at the audible position; the latched effect keeps
    sounding.
16. All four latched, +2 semitones, a loop, one stem reversed — st69's
    performance test with everything on. *Expect:* no crackle, no slow-down.

**D. The lights.**

17. Echo latched on a stem with clear transients: T2 flashes with the
    repeats, dimmer each time. Unlatch: flashes continue, then stop.
18. Stutter held: T4 flashes at the retrigger rate; change its parameter and
    the flash rate follows.
19. Filter held, sweep the parameter: T1 dims as the sound darkens.
20. Distortion held, raise the parameter: T3 brightens.
21. Close the overlay with effects latched: S2 / S3 carry them.
22. Judge: is the floor visible, is the reverse notch readable, is the chase
    still the clearest thing on the row?

**E. Regression.** st69's procedure (`docs/stem-tape-fx.md` §8) and st68's 24
tests, including power-off, idle-off and recovery.

---

## 10. Open

* **Finding A** (§1).
* An effect cannot be started while PLAY is held (physical).
* FUNCTION-held taps are decoded at 25 ms (inherited FUNCTION branch); making
  that 8 ms means restructuring that branch, which also holds tap tempo,
  brightness and the power-off countdown. Not done blind.
* The inherited FUNCTION + Track "bank jump" still runs under a FUNCTION +
  Track press of 75 ms or more. With a stem song it changes no audio and
  writes nothing to storage; it is dead weight, left alone.
* Brightness constants (floor 36, cap 200, reverse 150, GLOBAL 110, the
  −33…−3 dBFS window) are first values, chosen on a host.
* Scratch (master and per-stem) is the next stage and is untouched.

---

## 11. st70 hardware result — a partial checkpoint

**st70 (`0731bad`, 128,060 bytes, SHA-256
`8512f46e3616cb829fb5ca46e784948bb693f10034eb81c386b8287ed0e0d2b7`) was tested
on the device. It is a recoverable PARTIAL checkpoint, not a validated
release.**

Confirmed on the device:

* FX with no loop — the overlay opens in ordinary playback; all four effects
  work, latch, and work in GLOBAL scope and per stem. Finding A of §1 is
  narrowed by this: ordinary playback and latched loops work; what does not
  is FX during a **momentary** (PLAY-held) loop.
* Reverse in FX mode — all seven tests: engages, is audibly genuine, releases
  without leaving FX mode, switches stems, coexists with a latch on the same
  button, no longer cuts the other stems, and the reverse light is accurate.
* FX inside a latched loop; a loop engaged while FX is active; loop
  shortening with a reversed stem; the loop chase inside FX mode, following
  resize and pitch; four-stem sync; no stray volume or pitch; clean full-range
  pitch, pitched loops and pitched reverse; loop release keeping position; FX
  sound unchanged; latching responsive; power-off and recovery.

Failed on the device, and the subject of st71 (`docs/stem-tape-loop-st71.md`):

* **Lengthening a loop with a stem reversed** — a severe feedback-like sound,
  then playback stops and PLAY has to be pressed again.
* **Ordinary loop resizing** — lengthening sounds like the loop moving to a
  later part of the track; after resizing, the original four-step indication
  cannot be recovered.
* **FX during a momentary loop** cannot be engaged.
* **Effect-specific lights** (§9 D, items 17–22) other than the loop chase.

Recoverable checkpoints: st70 `0731bad` (partial), st69 `3f00538` (FX DSP),
st68 `a4901aa` (transport).
