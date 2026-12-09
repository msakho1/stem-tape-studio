# STEM TAPE — Hardware Control Reference (SP-1)

The authoritative map of every physical control on the STEM TAPE firmware,
verified line by line against the current source. It is meant to be
cross-referenced with the STEM TAPE Web instructional system and adapted into
the public hardware guide.

---

## 0. About this reference

### 0.1 Firmware identity

| | |
|---|---|
| Firmware | `firmware/stemtape_player` (Zephyr, nRF52840) |
| Build tag | **`st84`** (boot banner `STEMTAPE BUILD st84`) — **EXPERIMENTAL, for hardware validation. Not hardware-tested. It does not replace st82.** |
| Built at | `31009f322c7bfd63ff85c5f493a5e6ba73ff4428` (CI run 48337848434, four jobs green) |
| Binary | 178,568 B, SHA-256 `60cca8f5d0a1312e1f13759fb60ee9f3d0fa357ad52ec1bee397c1a00c637ead` (RAM 228,226 B used, 33,918 B free) |
| Previous experimental build | `st83`, `48f952660869f9525135ec55db6ec4e11ad19bf3` — 175,892 B, SHA-256 `a0d922862e2bde2b938be726cf34a34d5eea0197dd05b019bc4e10cdb8f454dd`. Hardware (first session): both songs audible; crackling, unclear incoming stems, an unexpected stop, pitch limited after a transition (§21.6) |
| **Maintenance baseline** | **`st82`**, `b541b9d7e7fd73b07c87e6307866ecf55f3443f9` (CI run 48212550677) — 162,632 B, SHA-256 `7e472c49e46e26965ab90d3081366bd7cff87a535483bb90063acc838a107a50` (RAM 227,586 B used, 34,558 B free). Firmware source commit `68641f9`. Untouched and independently recoverable. |
| Before that | `st81`, `46a0424` — 162,092 B, SHA-256 `cd2c50e54f85af635e80e8a7054ec27123c9e3ac010f2a223279c7e82318ed4f` (hardware: loop resizing changed what was played, §8.4) |
| Branch | `claude/stemtape-m0-safety-audit-1vg9pq` |

Sections 0–2 and 4–13 were verified line by line against the source at st77;
st78 added §3.2, §14.6, §15.4, §16.1 and rule 3a of §17; st79 changed §16.1
(the upload stream).
**st80 changed**: §11 only (the sustained shuttle). **st81 changed**: §11
again, after st80's forward shuttle failed on hardware. **st82 changed**:
§8.4 only (what is played when a running loop is resized). **No control,
gesture or light at the front panel changed in st80, st81 or st82.**
**st83 changed**: FUNCTION + VOL+ / VOL− now act on the release of a short
press (§3.2), a long press arms or cancels a stem-based transition, and the
bare rocker held moves an armed one — all in the new §21, which is **not
hardware-tested**. Everything else is st82's, and with no transition armed the
audio is st82's sample for sample in the host model
(`docs/stem-tape-transitions-st83.md`).
**st84 changed**: §21 only — what the rocker's release does, what a song's end
does during a transition, and the pitch after one (§21.6;
`docs/stem-tape-transitions-st84.md`). **Not hardware-tested.**

Where the historical documentation, or a source comment, disagrees with the
code, **the code is described** and the disagreement is listed in §19.

### 0.2 Status labels

Each feature carries one of these:

| Label | Meaning |
|---|---|
| **VALIDATED** | Implemented, and passed a recorded physical hardware test on a build whose code for that feature is unchanged in st77. The build is named. |
| **VALIDATED (earlier code path)** | Passed on hardware, but st77 changed something next to it. The change is named, and the st77 hardware test (st77 doc §11) re-checks it. |
| **IMPLEMENTED** | In the code and covered by host tests, but **no hardware result is recorded** in this repository. |
| **INHERITED** | Code kept from the original SP-1 Tape Looper firmware. It is still reachable, but it is not part of the STEM TAPE control design. |
| **PLANNED** | Specified in documentation, **not in the firmware**. |

**st77 itself has not been run on hardware.** "VALIDATED" means the feature
passed on an earlier build and its code did not change in st77. The
hardware records used are:

| Build | Commit | Result | Covers |
|---|---|---|---|
| st71 | `d034401` | 50 / 50 | loop resize, reverse + loop, momentary loop + FX, effect lights, regression incl. power |
| st73 | `7db38e3` | 36 / 54 | scrub (750 ms / 1.5×) accepted; FX target acknowledgement 8 / 8 |
| st74 | `f950cd4` | 37 / 47 (scratch 0 / 10) | scrub and loop traversal, FX targeting and acknowledgements, musical lights, transport, pitch, loop, reverse, power |
| st76 | `c63e299` | **22 / 22** | master scratch and scrub 8 / 8, FX and lights 7 / 7 (incl. FX exit flash), regression 7 / 7 (incl. play/pause, pitch, loop resize, reverse, each effect latched, volume, 5 s power-off) |
| st77 | `1e5e600` | **not yet tested** | — |

Sources: `docs/stem-tape-loop-st71.md` §11, `docs/stem-tape-scratch-st73.md`
§15, `docs/stem-tape-scratch-st74.md` §21, `docs/stem-tape-scratch-st76.md`
§9.

### 0.3 Notation

- **FUNCTION** — the FUNCTION button. It is a dedicated GPIO, so holding it
  does not affect any other control's reading.
- **PLAY**, **T1–T4** (Track 1–4) — one shared resistor ladder (AIN0).
  PLAY is the top step of that ladder.
- **VOL−**, **VOL+**, **rocker ▲** (FWD/up), **rocker ▼** (RWD/down) — a
  second shared ladder (AIN1).
- **Fader 1–4** — continuous controls, one per stem.
- **Stems** — T1/Fader 1 = **Vocal**, T2 = **Drums**, T3 = **Bass**,
  T4 = **Instrument**.
- **LEDs** — eight lights, all **single-colour**. The firmware controls
  only **brightness**, 0–255 per LED (soft-PWM); colour is not under
  firmware control.
  - **Track row** T1–T4: directly above Track buttons 1–4.
  - **Side row** S1–S4: S1 is nearest PLAY, S4 nearest FUNCTION. The source
    notes that this end-to-end direction is **not hardware-confirmed**
    (`st_led_mvp.h`, "DIRECTION CAVEAT").
- **Control pass** — the main loop reads the controls once per pass:
  about every **8 ms** normally, every **25 ms** inside most FUNCTION-held
  paths (main.c FUNCTION branch).

### 0.4 Global timing facts

These affect every gesture.

| Fact | Value | Source |
|---|---|---|
| Track/PLAY press recognised | 3 agreeing passes ≈ 24 ms | `st_ladder.h` (settle), `st_ctl.h` TIMING |
| Track release recognised | 2 idle passes ≈ 16 ms | `st_ctl.h` |
| VOL/rocker press recognised | 3 agreeing passes ≈ 24 ms (75 ms in 25 ms passes) | `st_vol_route.h` `ST_VOL_ROUTE_SETTLE` |
| A single Volume press is held back before acting | up to **120 ms**, to rule out the two-button FX chord | `st_fx_ctl.h` `ST_FX_CHORD_ARRIVAL_MS` |
| FUNCTION presses shorter than ≈ 60 ms | may be missed in 25 ms-pass paths | `docs/stem-tape-loop-st71.md` §10 |

---

## 1. Control summary (stem song selected)

"Stem song selected" means a valid STEM TAPE song is loaded, the normal
state after boot. Rows are listed in order of precedence where controls
compete; §17 gives the full priority order.

| Gesture | Starting state | Result | § |
|---|---|---|---|
| FUNCTION held 2.0 s (FUNCTION only) | Off, or charge standby | Power on | 2.1 |
| FUNCTION held 5.0 s (FUNCTION only) | On | Power off | 2.2 |
| Nothing for 300 s | On, stopped | Automatic power off | 2.3 |
| PLAY tap | Any | Play / stop (the tape spins up and down) | 3.1 |
| Fader 1–4 | FUNCTION up | That stem's volume | 4.2 |
| VOL− / VOL+ | No loop modifier held, no effect held | Master volume | 4.1 |
| Hold T1–T4 (any combination) | Playing or stopped | Momentary solo | 5 |
| Rocker ▲ / ▼ click | FUNCTION up | Pitch ±½ semitone (deferred 350 ms) | 6.1 |
| Rocker double-click | FUNCTION up | Pitch ±1 semitone | 6.1 |
| FUNCTION, then PLAY tap | Any | Half-speed toggle (deferred 450 ms) | 6.2 |
| FUNCTION, then PLAY double-tap | Any | Snap home: pitch 0, half-speed off | 6.3 |
| FUNCTION + double-tap T*n* | Overlay open or shut | Reverse stem *n* on/off | 7 |
| Hold PLAY ≥ 450 ms | Playing | Momentary loop | 8.1 |
| …then FUNCTION | Momentary loop | Latch the loop | 8.2 |
| PLAY tap | Loop latched | Release the loop | 8.3 |
| PLAY or FUNCTION held + VOL− / VOL+ | Loop running | Loop length ½ / ×2 | 8.4 |
| VOL− + VOL+ together (≤ 120 ms apart, released ≤ 600 ms) | Any | FX mode open / close | 9.1 |
| FX mode: hold T*n* | Overlay open | Momentary effect *n* | 9.3 |
| FX mode: FUNCTION + single tap T*n* | Overlay open | Latch / unlatch effect *n* | 9.4 |
| FX mode: hold T*n* + VOL− / VOL+ | Overlay open, FUNCTION up | Effect *n*'s parameter | 9.5 |
| FX mode: FUNCTION + hold T*n* 600 ms | Overlay open | FX target = stem *n* (same stem again → master) | 9.6 |
| FX mode: FUNCTION + VOL− / VOL+ | Overlay open, no loop owning Volume | Step the FX target | 9.6 |
| **FUNCTION + tap VOL+** | No loop active, FX mode closed | **Next song** (st78). **st83: acts on the release** of a press shorter than 500 ms (st82 fired 120 ms into the press) | 3.2, 21 |
| **FUNCTION + hold VOL+ 500 ms** | Playing, no loop active, FX mode closed | **st83: arm the next song** for a stem-by-stem transition | 21 |
| **FUNCTION + VOL−** | No loop active, FX mode closed | **Restart the song**; again within 2 s → **previous song** (st78) | 3.2 |
| **FUNCTION + hold VOL− 500 ms** | A transition armed, no loop active, FX mode closed | **st83: cancel** the transition | 21 |
| **Rocker ▲ / ▼ held ≥ 300 ms** | A transition armed, FUNCTION up | **st83: move the transition** toward the incoming / outgoing song (a click is still a pitch step) | 21 |
| FUNCTION + rocker | Playing | Master scratch | 10 |
| FUNCTION + rocker held 750 ms one way | Master scratch | Scrub at 1.5× | 11 |
| FUNCTION + move Fader *n* ≥ 48 counts | Playing | Independent stem scratch (st77) | 12 |
| FUNCTION + PLAY held 0.35–5 s, release | Any | Inherited loop-length mode toggle (no audible STEM TAPE effect) | 15.2 |
| FUNCTION + PLAY held 5 s | Any | LED brightness toggle (saved) | 14.4 |
| FUNCTION tap ×4 in rhythm | Any | Inherited tap tempo: USB-MIDI clock | 15.1 |
| Hold T1 + T4, then plug in USB | Device off | UF2 bootloader (firmware recovery) | 16.2 |

---

## 2. Power management

### 2.1 Power on — VALIDATED (st71, st76)

| | |
|---|---|
| Gesture | Hold **FUNCTION alone** for **2.000 s**. |
| Starting state | Off (SYSTEM_OFF), or charge standby (USB connected, device off). |
| Order | Press FUNCTION. Touch nothing else. Keep holding. |
| Timing | One timer measures "FUNCTION held with **every other control inactive**". Any other button, the rocker or Volume resets it to zero; it starts again when that control is released. |
| Feedback | In standby, **S1 lights** as soon as a clean hold is running (press feedback). At 2.000 s the **boot sequence** plays (§14.2), then the battery gauge (§14.3). |
| Release | Not required to turn on — the device turns on at 2.000 s while the button is still down. |
| After power-on | **The same press cannot power the device off.** FUNCTION must be released at least once before the 5 s power-off becomes possible ("release-to-rearm"). |
| Edge cases | On battery with nothing pressed, standby powers straight back off. A watchdog reset, or a boot after a recorded fault, skips standby and comes up on. |
| Sources | `st_pwr_hold.h` (`ST_PWR_ON_MS 2000`, release-to-rearm); `main.c` boot standby loop (`st_pwr_gov_init_off()`, `led_on(0)` press feedback). |

### 2.2 Power off — VALIDATED (st71, st76; st77 adds §12 and its test)

| | |
|---|---|
| Gesture | Hold **FUNCTION alone** for **5.000 s**. |
| Starting state | On, with power-off armed — FUNCTION has been released at least once since power-on. |
| What resets the timer | Any other intentional control: a Track button, PLAY, a Volume button, the rocker, or a **moving** fader. Fader movement means ≥ 16 counts between consecutive readings; a fader counts as "in use" for 250 ms after that. A fader that is merely resting somewhere does **not** reset the timer. |
| Feature states that do NOT block it | None can. Loops, FX, reverse, solo, scratch, stem scratch, transfer — the power timer reads only FUNCTION, the two button ladders, one fader reading and the clock. This is a safety invariant, checked in CI. |
| Countdown | After **400 ms** of clean hold, the side row fills **S1 → S4**: S1 at 0.4 s, S2 at 1.25 s, S3 at 2.5 s, S4 at 3.75 s. Power-off fires at 5.0 s. |
| When no countdown appears | If any FUNCTION gesture was used during this press (FUNCTION + PLAY, the inherited bank jump, the inherited chop surface), the countdown is not drawn. **The device still powers off at 5.000 s.** |
| Countdown with a hand on the tape | Drawn during a master-scratch session (§10) and a stem-scratch session (§12) whenever the hand is at rest. |
| Power-off sequence | Track row full for 100 ms; side row full for 100 ms, then fades out over 300 ms. The device then waits for FUNCTION to be released, settles 60 ms, and enters SYSTEM_OFF. With USB connected it resets instead and returns to charge standby. |
| Edge cases | A hold during a USB upload powers off mid-upload; the A/B storage design keeps the previous song intact. **st77:** under a stem scratch, a fader dragged slower than about ¼ of record speed no longer resets the timer (st77 doc §9.4). |
| Sources | `st_pwr_hold.h/.c` (`ST_PWR_OFF_MS 5000`, `ST_PWR_SETTLE_PASSES 2`, `ST_PWR_FADER_MOVE_COUNTS 16`, `ST_PWR_FADER_ACTIVE_MS 250`); `main.c` `power_hold_service()`, `power_off()`, FUNCTION-branch countdown (`HOLD_MS_TO_OFF`). |

### 2.3 Idle auto-power-off — IMPLEMENTED

| | |
|---|---|
| Rule | **Stopped and untouched for 300 s → off.** |
| What counts as activity | Any control interaction, including fader movement; the transport turning (playing, or still spinning down); an active USB upload. A song playing for longer than 5 minutes is **not** idle. |
| Sources | `st_pwr_idle.h` (`ST_PWR_IDLE_MS 300000`); `main.c` `power_hold_service()` (`in.transport_active`, `in.transfer_active`). |

---

## 3. Playback

### 3.1 Play / stop — VALIDATED (st76)

| | |
|---|---|
| Gesture | **Tap PLAY** (press and release in under 450 ms). |
| Starting state | Stem song selected, FUNCTION up. |
| Timing | Acts on **release**, about 24 ms after. A press held past 450 ms while playing becomes a loop (§8) and does not stop playback. A PLAY press made while FUNCTION is held, at any point in the press, is a FUNCTION chord and never toggles playback. |
| Start | The tape **spins up over 350 ms**, with pitch rising, like a turntable. |
| Stop | The tape **spins down over 600 ms**, with pitch falling. The spin-down is audible and counts as playback for the idle timer. |
| End of song | Playback stops by itself. The next PLAY starts from the **beginning** of the song. |
| USB-MIDI | A PLAY tap sends MIDI **Start (0xFA)** or **Stop (0xFC)**. End of song sends Stop. |
| Lights | See §14.1. |
| Edge case | A transfer session (§16.1) stops playback. |
| Sources | `st_ctl.c` (`play_tap`, `play_fn_chord`); `main.c` `stem_ctl_apply()`, `stem_streams_at_song_end()` / `stem_streams_rewind_to_start()`, end-of-song handling (`g_stem_eof_req`); `st_inertia.h` (`ST_INERTIA_SPINUP_MS 350`, `ST_INERTIA_SPINDOWN_MS 600`). |

### 3.2 Song navigation — VALIDATED (st78)

The SP-1 holds a **playlist** of up to 64 songs (§16.1). One is *selected*;
it is the one PLAY plays, and the selection survives power-off.

| | |
|---|---|
| **Next song** | Hold **FUNCTION**, press **VOL+** once. |
| **Restart the song** | Hold **FUNCTION**, press **VOL−** once. |
| **Previous song** | Hold **FUNCTION**, press **VOL−**, then **VOL− again within 2 s**. Each further VOL− inside the window goes back one more song. |
| Required state | No loop active, and FX mode closed (see "Ownership" below). Playing or stopped. |
| When it acts | One press, one action. A tap acts when it is **released**; a press held longer acts **120 ms** after it began. Holding the button does nothing more. |
| The 2 s window | Opens on a restart, restarts on each previous, measured from the press that was accepted. After it closes, VOL− is a restart again. FUNCTION may stay held between presses, or be released and pressed again inside the window. A **next** closes it. |
| Ends of the playlist | Next from the last song goes to the first. Previous from the first goes to the last. |
| Playing | The current song ends on a 5 ms fade (no click); the new song starts **from its beginning**, playing, all four stems together, on the normal tape spin-up (350 ms). |
| Stopped | The new song is selected and stays stopped. A restart returns to the beginning without starting. |
| Several quick presses | Each counts. Five fast VOL+ presses land five songs on, however long a song takes to load. |
| One song | Next, previous and restart all restart it. |
| No songs | Nothing changes; the "empty" lights show. |
| End of a song | Unchanged: it **stops**. There is no automatic advance to the next song. |
| Lights | Track row only — see §14.6. Next: a light runs T1→T4. Previous: T4→T1. Restart: all four, collapsing to T1. |
| Power-off hold | Unaffected. A Volume press is another control down, so it stops the 5 s FUNCTION clock by itself; FUNCTION held alone afterwards still powers off after 5 s. |

**What a song change keeps and resets**

| | Next / Previous | Restart |
|---|---|---|
| Play / stop state, master volume, stem volumes, LED brightness | kept | kept |
| Latched effects, effect parameters, FX target | kept | kept |
| Echo tail, stutter fragment, filter state (the *sound* in the effects) | cleared | cleared |
| Pitch and half speed | **reset** | **kept** |
| Loop, reverse, any scratch in progress | cleared | cleared |
| Playhead | beginning | beginning |

**Ownership of FUNCTION + Volume** (see §17 rule 3a)

1. A loop is active → FUNCTION + VOL± resizes the loop (§8.4).
2. FX mode is open and no loop → FUNCTION + VOL± steps the FX target (§9.6).
3. Neither → song navigation.

A **latched effect with FX mode closed does not block navigation.** A loop
starting, FX mode opening or a USB transfer beginning cancels a pending
"previous": the next FUNCTION + VOL− is a restart.

**Edge cases**

- Release **FUNCTION last**. If FUNCTION is lifted before a quick Volume tap
  is released, the tap is a master-volume step — the same rule as loop resize
  and the FX target walk.
- FUNCTION + **both** Volume buttons within 120 ms is the FX-mode chord
  (§9.1), not a next-then-previous.
- If the chosen song cannot be read, the previous song is loaded again from
  its beginning and the "failed" lights show.
- On a device still using v1.3 single-song storage the playlist is that one
  song: all three gestures restart it.

Sources: `st_songnav.h` (`st_nav_press()`, `st_fnvol_owner()`,
`ST_NAV_BACK_WINDOW_MS 2000`, `st_nav_audio_step()`, `st_nav_fade_out()`);
`st_fx_ctl.c` `chord_service()` (the one-per-press edge);
`main.c` `song_nav_press()`, `song_nav_housekeeping()`, the FUNCTION branch's
navigation block, `lib_nav_service()`, `lib_stage_song()`, the reload fence in
`looper_audio_block()`; `docs/stem-tape-library-st78.md` §5–§6.
Tests: `tests/test_song_nav.c` (18 cases), 28 mutations.

---

## 4. Volume

### 4.1 Master volume — VALIDATED (st76 "volume"; st71 "no stray volume change")

| | |
|---|---|
| Gesture | **VOL−** / **VOL+**. |
| Starting state | No loop modifier held (§8.4), no FX effect button held (§9.5), FUNCTION up. |
| Steps | 16-step perceptual table (Q8): `0, 2, 3, 4, 6, 8, 11, 16, 23, 32, 45, 64, 90, 128, 181, 256`. About 3 dB per step, from silence to unity. Clamps at both ends. |
| Starting level | Step 10 (45/256, about −15 dB) at boot. |
| Timing | One step per press. A single press is held back up to 120 ms (FX-chord check, §0.4). Holding repeats after **500 ms**, every **110 ms**. |
| Conflicts | Both buttons together = FX chord (§9.1). With a loop running and PLAY or FUNCTION held, Volume belongs to the loop, and master volume does not move for that press even if the modifier is released first. An effect held in FX mode turns Volume into that effect's parameter. The rocker can never step master volume, even though it shares the rail. |
| Lights | None. |
| Sources | `main.c` `g_vol_table[]`, `g_vol_idx = 10`; `st_vol_route.h` (`st_vol_route_master()`, `ST_VOL_ROUTE_REPEAT_DELAY_MS 500`, `ST_VOL_ROUTE_REPEAT_MS 110`). |

### 4.2 Stem volume (faders) — VALIDATED (earlier code path); st77 changed the write

| | |
|---|---|
| Gesture | Move **Fader 1–4**. |
| Mapping | Linear: raw counts 0..3700 → stem gain 0..256 (unity). No boost above unity. |
| Update rate | One fader is read per control pass, in rotation, so each fader updates about every 32 ms. |
| Starting state | FUNCTION **up**. With FUNCTION held, faders do not change volume; they become stem-scratch controls (§12). |
| st77 soft takeover | After a stem has been scratched, its volume **stays where it was** until its fader is brought back within 3/256 of that level, or moved across it. From then on the fader works normally. |
| Edge case (pre-existing, unchanged) | A fader moved while FUNCTION is held but **not** used to scratch is not taken over: its stem's volume jumps to the fader's position when FUNCTION is released. |
| Sources | `main.c` ordinary fader poll (`trk[fi].vol_q8`, `st_sscr_vol_allow()`); `st_stem_scr.h` `ST_SSCR_PICKUP_Q8 3`. |

---

## 5. Soloing — VALIDATED (st71 "PLAY + Track ladder combinations"; st76 regression)

| | |
|---|---|
| Gesture | **Hold** one or more of **T1–T4**. |
| Behaviour | **Momentary only.** While held, only the held stems are heard. On release, all stems return. Any chord of the four buttons works (all 15 combinations decode). |
| Timing | Acts about 24 ms after the press, ends about 16 ms after release. No hold threshold, no latch. |
| What a tap does | Nothing beyond a very short solo. There is **no mute** and no double-tap action. Any mute state saved by the inherited Tape Looper is cleared when a stem song loads. |
| With PLAY held | One Track button under PLAY still solos. Two or more Track buttons under PLAY read as PLAY only. The PLAY + Track ladder voltages are **predicted, not measured** (st71 §3). |
| With FUNCTION held | Never a solo. FUNCTION + Track is reverse (§7) or, in FX mode, latch or target (§9). |
| In FX mode | Never a solo. The Track buttons are effect buttons (§9.3). |
| Lights | The Track row shows the **held buttons at full** and the others dark. This overrides the meters and the loop chase. The side row is unchanged. Not shown while FX mode is open. |
| Sources | `st_ladder.h/.c`; `st_ctl.c` (`track_mask`, `fn_trk`); `main.c` `stem_ctl_apply()` (`trk[k].solo`), stem-load mute clear; `st_stem_mix.h` (solo/mute convention); `st_led_mvp.c` `decide_solo_tracks()`. |

---

## 6. Pitch, varispeed and half speed

Pitch and speed move together, like tape varispeed. There is no
time-stretching.

### 6.1 Pitch (rocker) — VALIDATED (st74, st76)

| | |
|---|---|
| Gesture | **Rocker ▲** or **▼**, FUNCTION up. |
| Single click | ±**½ semitone**. It is **deferred**: the change lands **350 ms** after the click, so that a double-click never passes through the half step. |
| Double click | Two clicks in the same direction within **350 ms** = ±**1 semitone**, applied on the second click. The pending half step is discarded. |
| Range | **−12.0 to +2.5 semitones** (0.5× to 1.155×). The ceiling is set by storage read throughput, not by the musical maths. Clamps at both ends. |
| Hold | Holding the rocker does nothing further; only press edges count. |
| Reset | A new song starts at 0. Snap home (§6.3) returns to 0. |
| Conflicts | FUNCTION + rocker is master scratch (§10). If the rocker was already down when FUNCTION was pressed, that press was a pitch click; the rocker must return to rest before it can scratch. |
| Lights | None. |
| Sources | `st_pitch.h/.c` (`ST_PITCH_MIN_HALF −24`, `ST_PITCH_MAX_HALF 5`, `ST_PITCH_DOUBLE_MS 350`); `main.c` (`pitch_owns_rocker`, `st_pitch_click()`, `st_pitch_tick()`). |

### 6.2 Half-speed playback — IMPLEMENTED

| | |
|---|---|
| Gesture | Hold **FUNCTION first**, then **tap PLAY once** (press shorter than 350 ms). |
| Timing | **Deferred 450 ms**, measured press to press, so it can be told apart from a double-tap. Toggles on and off. |
| Effect | **Half speed**: one octave down, glided over **120 ms**. It multiplies the rocker's pitch: +2 semitones at half speed is half of +2, and turning half speed off returns to +2. |
| Reset | Snap home (§6.3) or loading a new song. |
| Order matters | PLAY first, then FUNCTION, is the loop latch (§8.2), not this. |
| Sources | `st_fnplay.h/.c` (`ST_FNPLAY_TAP_MAX_MS 350`, `ST_FNPLAY_DOUBLE_MS 450`); `st_pitch.h` (`ST_PITCH_SLOW_Q16`, `ST_PITCH_SLOW_GLIDE_MS 120`); `main.c` `stem_slow_toggle()`, FUNCTION branch. |

### 6.3 Snap home — IMPLEMENTED

| | |
|---|---|
| Gesture | Hold **FUNCTION**, then **double-tap PLAY** (second press within 450 ms of the first). |
| Effect | Pitch returns to 0 and half speed turns off, **immediately on the second press**. The single tap's half-speed action is never applied. |
| Sources | `st_fnplay.c` (`ST_FNPLAY_ACT_SNAP`); `main.c` `stem_snap_home()`. |

### 6.4 Tape start/stop inertia — VALIDATED (part of play/stop)

See §3.1: 350 ms spin-up and 600 ms spin-down, pitch included. Not
adjustable from the controls.

---

## 7. Reverse (per stem) — VALIDATED (st71, st74, st76)

| | |
|---|---|
| Gesture | Hold **FUNCTION**, **double-tap T*n***. Both taps must happen while FUNCTION is held, with the second **release** within **450 ms** of the first release. |
| Toggle | The same gesture on the same stem turns reverse **off**. |
| One at a time | **Only one stem can be reversed.** Reversing another stem first returns the previous one to forward. |
| Behaviour | The reversed stem plays **backward from where it is**, independent of the others; the other stems continue forward as one tape. |
| On release | The stem rejoins the others **at the master position, including the fractional position**, in sync. |
| At song start | A reversed stem reaching frame 0 stops and is silent there until reverse is turned off. |
| In a loop | A reversed stem inside a loop wraps from the loop start to the loop end. Loop wraps never move it. |
| In FX mode | Works the same. In FX mode a single FUNCTION + tap is a latch (§9.4), so reverse needs both taps. |
| In a momentary loop | **Not reachable.** FUNCTION latches the loop first (§8.2). Reverse before the loop, or latch the loop first. |
| With scratch | A reversed stem is never moved by master scratch's change of direction, and **can never be stem-scratched** (§12). Reversing the stem that is being stem-scratched releases the scratch. |
| Lights | That stem's Track LED is a **steady light at 150/255 that blinks off on every beat** (the inverse of the beat pulse). It is steady if the song has no valid tempo. In FX mode an engaged effect on that LED takes precedence. |
| Sources | `st_ctl.c` (`ST_CTL_REVERSE_DBLTAP_MS 450`, `reverse_toggle`); `main.c` `stem_audio_block()` reverse request (`g_stem_reverse_req`); `st_transport.h` (`st_xport_backstop()`); `st_led_mvp.c` `layer_reverse()` (`ST_LED_REVERSE 150`). |

---

## 8. Looping (global loop) — VALIDATED (st71 50/50, st74, st76); RESIZING DEFECTIVE on hardware through st81; CHANGED st82, not yet hardware-tested

### 8.1 Momentary loop

| | |
|---|---|
| Gesture | **Hold PLAY** while playing. |
| Starting state | Playing, FUNCTION **up** at the moment PLAY goes down, and the song has a valid tempo. |
| Capture | The loop **start is the frame where PLAY went down**. |
| Entry | At **450 ms** of hold the loop engages. **The playhead is not moved on entry.** The loop boundary is treated as repeating from the start frame, so the first wrap happens at the next whole loop length after the start (see §19). |
| Length | Current division. **One bar** at power-on; the last choice is kept for the session. |
| Release (momentary) | Release PLAY → looping stops. **The playhead is not moved**: the current pass through the loop plays out and the song continues. |
| No valid tempo / no room | The loop is refused and nothing happens. A diagnostic line is printed over USB serial. |
| Sources | `st_loop.h/.c` (`ST_LOOP_HOLD_MS 450`, `st_loop_lengths[]`); `st_ctl.c`; `main.c` `stem_ctl_apply()` and `stem_audio_block()` ("LOOP ENTRY: THE TRANSPORT IS NOT TOUCHED", "LOOP EXIT"). |

### 8.2 Latching

| | |
|---|---|
| Gesture | During a momentary loop (PLAY still held), **press FUNCTION**. |
| Effect | The loop is **latched**: it continues after PLAY is released. Pressing FUNCTION again does nothing. That FUNCTION press is used up — it is not also a power-off countdown or any other FUNCTION gesture. |
| Sources | `st_loop.c` (`ST_LOOP_ACT_LATCH`); `st_ctl.c` (`fn_consumed`). |

### 8.3 Releasing a latched loop

| | |
|---|---|
| Gesture | **Press PLAY** (tap). |
| Effect | Looping stops on the **press**. The press and its release do nothing else: no pause, no new loop. The playhead is not moved. |
| Sources | `st_loop.c` (`ST_LOOP_ACT_EXIT`, `play_consumed`). |

### 8.4 Loop length

| | |
|---|---|
| Gesture | While a loop is running, hold **PLAY** (momentary) or **FUNCTION** (latched or momentary) and press **VOL+** (longer) or **VOL−** (shorter). |
| Divisions | **1/8 bar, 1/4 bar, 1/2 bar, 1 bar** (½, 1, 2, 4 beats). Clamps at both ends; does not wrap around. |
| Anchor | The loop **start never moves**; only the end changes. The loop is always `[start, start + length)`. |
| Shortening with the playhead past the new end (st82) | The playhead is brought back to the **loop start** at once, by an ordinary loop wrap (same fade, 2.7 ms). A reversed stem above the new end goes to the loop's last frame. From then on only the new, shorter loop is played. |
| Shortening with the playhead inside the new loop | Nothing moves; the loop simply ends sooner. |
| Lengthening | Nothing moves; the playhead carries on into the longer loop. |
| Timing | One step per press, whatever its length. Master volume never moves for these presses. A shortening that brings the playhead back restarts the loop from its start at the moment of the press. |
| Sources | `st_loop.c` (resize block); `st_ctl.c` (`vol_owned`, `vol_consumed`); `st_vol_route.h` rules 2–3; st82: `st_transport.h` "THE LOOP ANCHOR" (`st_xport_lap_note()`, `st_xport_resize_arm()`, `st_xport_resize_rev()`, `st_xport_backstop()`). |

**Hardware report, st81** (and st70): resizing an active loop changed its
musical position; shortening and then restoring the length gave a different
section of the song. **Cause** (source and model): the loop's *window* was
always anchored, but a playhead left past a shortened loop's end was allowed
to "finish the period it is in" — up to a whole new length of the song from
wherever the playhead happened to be, outside the loop — before going to the
start; a reversed stem could be sent outside the window altogether.
**st82** brings every head inside the window on the block the resize is
seen. Loop **entry** is unchanged (§8.1: the playhead is not moved, and the
first lap ends on the next whole length). Investigation, exact-frame tests
and the hardware check: `docs/stem-tape-loop-anchor-st82.md`. **Not yet
hardware-tested.**

### 8.5 Interactions and limits

- **FX**: all four effects work in momentary and latched loops. Under PLAY,
  only one Track button at a time can be read (§5).
- **Reverse** and **latching an effect** need FUNCTION, so they are not
  available during a momentary loop (§7).
- **Pitch and half speed** apply inside a loop; loop lengths are measured in
  song frames.
- **Master scratch** wraps the loop in both directions (§10).
- **Stem scratch** is held inside the loop (§12).

### 8.6 Lights

| State | Side row S1 | Track row |
|---|---|---|
| No loop | dark | stem meters |
| Momentary | **pulses with the beat** | **loop chase**: one LED at full brightness, T1 → T2 → T3 → T4 in tempo, T1 on the downbeat; held between beats |
| Latched | **solid** | loop chase |

S4 keeps the beat pulse throughout. The chase requires a valid tempo.
Sources: `st_led_mvp.c` `decide_playing()`.

---

## 9. Effects (FX mode) — VALIDATED (st71, st74, st76)

### 9.1 Opening and closing FX mode

| | |
|---|---|
| Gesture | Press **VOL− and VOL+ together**: the second within **120 ms** of the first, both released within **600 ms** of the second press. |
| Toggles | Opens if closed, closes if open. |
| Releases of 600–2000 ms | Ignored. |
| Held ≥ 2000 ms | Treated as the stock SP-1 pairing gesture: recognised for diagnostics only, **no action** in this firmware. |
| Target on opening | If no effect is latched, the target resets to the **master** (whole mix). If effects are latched, the previous target is kept. |
| With FUNCTION held | The chord still works, and uses up that FUNCTION press. |
| Lights | Opening: **all eight LEDs flash twice** (the acknowledgement, §9.8). Closing: **all eight LEDs flash twice** (st75, validated st76). |
| On close | Latched effects **keep playing**. Momentary effects stop. |
| Sources | `st_fx_ctl.c` `chord_service()` (`ST_FX_CHORD_ARRIVAL_MS 120`, `ST_FX_CHORD_RELEASE_MS 600`, `ST_FX_CHORD_PAIRING_MS 2000`). |

### 9.2 The four effects

There is one effect rack, applied to either the master or one stem.

| Button | Effect | Parameter (0–20, step 0.05) | Default |
|---|---|---|---|
| T1 | **Filter** — low-pass, 12 dB/oct | Cutoff 18 kHz → 180 Hz | 10 (1.8 kHz) |
| T2 | **Echo** — delay with feedback | Time ¾, ½, ⅜, ¼ beat; feedback 0.18–0.68 | 10 (⅜ beat, 0.43) |
| T3 | **Distortion** — tanh, level-trimmed | Drive ×1.5 to ×24 | 7 (×3.96) |
| T4 | **Stutter** — retriggered fragment | Fragment length 1/8 … 1/64 note | 7 (1/16) |

- **Signal order:** Stutter → Filter → Distortion → Echo.
- Effects engage over 12 ms.
- The echo is limited to a 341 ms buffer; a division that does not fit is
  halved.
- Parameters are kept for the session (not saved).

Source: `st_fx.h`.

### 9.3 Momentary effect

| | |
|---|---|
| Gesture | With FX mode open, **hold T*n*** (FUNCTION up). |
| Behaviour | On while held, off on release. Several can be held at once. While open, the Track buttons are effect buttons and never solo. |
| With PLAY held | One Track button at a time can still be read (§5). An effect already held stays on if PLAY is pressed. |
| Sources | `st_fx_ctl.c` `bank_service()`. |

### 9.4 Latching an effect

| | |
|---|---|
| Gesture | With FX mode open, hold **FUNCTION** and **tap T*n* once**. |
| Timing | In FX mode the tap takes effect when **FUNCTION is released**, or 450 ms after the tap, whichever comes first. A second tap within the window is reverse (§7), not a latch. A press held 600 ms is a target selection (§9.6). |
| Toggle | The same gesture again unlatches. |
| Persistence | Latches survive closing FX mode. |
| Sources | `st_ctl.c` (`fn_tap`, `fn_tap_resolves_on_release`); `st_fx_ctl.c` (`latch ^= fn_tap_mask`). |

### 9.5 Adjusting a parameter

| | |
|---|---|
| Gesture | FX mode open, **hold T*n*** (FUNCTION up), press **VOL+** (up) or **VOL−** (down). |
| Steps | One step per press. Holding repeats after **450 ms**, every **120 ms**. Every effect whose button is held moves together. Range 0–20, clamped. |
| Glide | The filter cutoff glides about 114 ms per step, so holding a button gives a continuous sweep. |
| Lights | The side row becomes a **4-LED bar** of the value: 5 steps per LED, and S1 never fully dark. It stays **700 ms** after the last step. |
| Conflicts | With a loop owning Volume (§8.4), Volume is the loop's length, not the parameter. |
| Sources | `st_fx_ctl.c` `param_service()` (`ST_FX_PARAM_HOLD_MS 450`, `ST_FX_PARAM_REPEAT_MS 120`); `st_led_mvp.c` `layer_fx()`; `ST_LED_PARAM_LINGER_MS 700`. |

### 9.6 Choosing the FX target

| | |
|---|---|
| Hold method | FX mode open, hold **FUNCTION** and **hold T*n* for 600 ms**. Commits at 600 ms **with the button still down**. Holding the stem that is already the target sends the target back to the **master**. This method works even while a loop owns FUNCTION + Volume. |
| Step method | FX mode open, hold **FUNCTION**, press **VOL+** or **VOL−**. Steps through master → Vocal → Drums → Bass → Instrument → master. Not available while a loop owns Volume. |
| Effect | The rack moves. The stem it leaves returns to dry immediately. Latches follow the rack. |
| Lights | The acknowledgement (§9.8): **all eight LEDs** for the master, **that stem's Track LED** for a stem. |
| Sources | `st_ctl.c` (`ST_CTL_FN_HOLD_MS 600`, `fn_hold`); `st_fx_ctl.c` `target_service()`, `target_walk()`. |

### 9.7 Effect lights

| Situation | What is shown |
|---|---|
| **FX mode open**, effect engaged or still ringing | That effect's Track LED shows what the effect is doing, replacing the meter for that LED: brightness follows the effect's output level, floor 56. |
| Filter light | Its ceiling falls as the cutoff closes (to 40 % of the range when fully closed). |
| Stutter light | Full brightness on the first pass; then **flashes with each retrigger** (on for the first half of the fragment). |
| Effect LED on the loop chase | Drawn as a **dip** in the chase LED (never below 160), so the chase stays the brightest light. |
| Other LEDs | Meters / chase unchanged; beat on S4, loop marker on S1. |
| **FX mode closed**, effects still on, playing | **S2** = tone effects (the brighter of Filter and Distortion). **S3** = time effects (the brighter of Echo and Stutter; while the stutter is repeating, its flash is shown). Floor 72. |
| Stopped | Side row returns to the battery gauge. |

Sources: `st_led_mvp.c` `layer_fx()`, `fx_light()`, `fx_on_side()`.

### 9.8 The acknowledgement flash

Two full-brightness flashes framed by dark, **280 ms** in total:

| ms | 0–40 | 40–110 | 110–170 | 170–240 | 240–280 |
|---|---|---|---|---|---|
| LEDs | dark | **on** | dark | **on** | dark |

- **All eight LEDs**: FX mode opened, FX mode closed, or target = master.
- **One Track LED**: target = that stem.
- Drawn on top of everything else; then the normal lights return.
- Never shown for a latch or a reverse.

Source: `st_led_mvp.h` (`ST_LED_ACK_*`), `layer_fx_ack()`.

---

## 10. Master scratch — VALIDATED (st76, 8 / 8)

| | |
|---|---|
| Gesture | Hold **FUNCTION**, then press the **rocker** ▲ (forward) or ▼ (backward). |
| Starting state | Stem song **playing**. The rocker must be at rest when FUNCTION goes down, or have returned to rest since. |
| What moves | The whole song, all four stems as one tape. The song's own audio is read at a signed speed; nothing is synthesised. |
| A press | A **stroke**: the tape is thrown to **2.0×** in about 11 ms, then slows toward a **0.75× drag** while the direction is held (≈1.39× at 37 ms, 1.08× at 64 ms, 0.84× at 117 ms, 0.75× after about 250 ms). A short tap is a chirp at the peak. |
| Alternating | Each press in the opposite direction is a new stroke (throw, brake, throw back). |
| Rocker at rest | The tape **stops exactly** and stays where it is. |
| Speeds | Absolute (relative to the tape's nominal speed), independent of pitch. |
| Storage limit | Speed can be lowered automatically so the tape never runs past what is loaded in memory. |
| Release | Release FUNCTION. Playback **continues from wherever the hand left the tape**, returning to the song's own speed within about two blocks (≈ 11 ms). No jump back. |
| Ends of song | Stops at frame 0 and at the last frame. Never ends the song while scratching. |
| Loops | Wraps the loop in **both** directions. |
| Lights | The **side row is replaced** while scratching. Held still: `. ▪ ▪ .` at 110. Forward: S3 full. Backward: S2 full. If an effect has its light on S2/S3 (FX mode closed), only the outer LEDs are used: S4 forward, S1 backward, both at 110 when still. The Track row (meters / chase) continues and the chase follows the tape, backward included. |
| Conflicts | FUNCTION alone does nothing. With a session open, the rocker is withheld from pitch and from the inherited chop surface. Master scratch takes priority over stem scratch (§12, §17). |
| Power | A hand resting on a stopped tape is "FUNCTION alone": the countdown appears and the device powers off at 5.000 s. Moving the rocker resets the timer. |
| Sources | `st_scratch.h` (`ST_SCR_PEAK_Q16 2.0×`, `ST_SCR_DRAG_Q16 0.75×`, `ST_SCR_DECAY_SHIFT 3`, `st_scr_ctl_service()`, `st_scr_xport_block()`); `st_transport.h`; `main.c` FUNCTION branch (`g_stem_scr_out.session`); `st_led_mvp.c` `layer_scratch()`. |

---

## 11. Scrubbing (sustained shuttle) — VALIDATED (st73, st74, st76); DEFECTIVE on hardware st77–st80; CHANGED st81, not yet hardware-tested

| | |
|---|---|
| Gesture | During master scratch, **hold one direction** of the rocker unbroken for **750 ms**. |
| Effect | The tape climbs from the drag to **1.5×** (in about 128 ms) and stays there while held. Works forward and backward. |
| Reset | A change of direction, or the rocker returning to rest, restarts the 750 ms count. Alternating strokes can never become a scrub. |
| Loops | Scrubbing crosses every beat of a loop in order, both ways, at every loop length (validated st74). |
| Lights | Scrubbing forward: S3 + S4 full. Backward: S1 + S2 full. Outer-LED variant when an effect has the middle side LEDs: the far end at full, the other end at 110. |
| Release | Same as §10. |
| Sources | `st_scratch.h` (`ST_SCR_SCRUB_HOLD_MS 750`, `ST_SCR_SUSTAIN_Q16 1.5×`, `ST_SCR_SCRUB_SLEW_Q16`, st79 `st_scr_ceiling()`); `st_led_mvp.c` `layer_scratch()`. |

**Hardware reports.** st77, st78: sustained fast-forward and rewind warbled
and unnatural compared with st73. **st79: still defective** — "the audible
transport speed repeatedly fluctuates, accelerating and decelerating
unpredictably despite constant physical input". st73 is the accepted
reference.

**st80: forward shuttle FAILED on hardware.** "Backward shuttle works
perfectly. Forward shuttle works as intended for approximately 15 seconds
after power-on … then begins fluctuating in speed and eventually loses its
fast-forward functionality. Subsequent forward shuttle attempts do not
restore the intended behavior. Power cycling temporarily restores [it], but
the problem returns."

**st81 — nothing is remembered, and a hiccup costs nothing.** The gesture,
the 750 ms hold, the climb, the 1.5× limit, the lights and the release are
unchanged. st80 kept the speed one hold had been slowed to for every later
hold in either direction until power-off, and took a step off it for every
recurring hiccup; in the storage model that walks a 1.5× shuttle to the
song's own speed in about fifteen seconds and leaves it there. Both are
removed.

| | |
|---|---|
| Every hold | Starts from 1.5×, in either direction, whatever any earlier hold did. Nothing on the shuttle's path survives a release, a turn, or stop/play. |
| Storage keeps up | 1.5×, sample for sample st73's shuttle (the render gate compares the audio). |
| A hiccup (one slow read, a burst of control work) | The governor's one dip and climb back to the **same** speed, as in st73. The speed asked for does not change — the first time in a hold or the fiftieth. |
| A shortage that does not stop (four measurement windows running, ≈0.5 s) | For the rest of **that hold only**, the speed asked for comes down in one step to 7/8 of what storage is measured to supply. It never rises during the hold. |
| Floor | **1.0625×**. Nothing can take a shuttle to the song's own speed or below. |
| Ends of the song | Being eased into the first or last frame is not treated as a storage shortage. |
| Streamer | Woken by a new storage request instead of finding it at the end of a 2 ms idle sleep. |
| Not affected | Strokes, master scratch, stem scratch, stationary hold, release, the governor. |

`STSCR2 … ceil=<now>,<lowest>,<times lowered> vmin= sh=<short windows>
brk=<shuttles ended with FUNCTION still down> cf= cb= gf=a/b gb=a/b vf= vb=`
(1/256 units, 384 = 1.5×). The last six are **by direction** (f forward,
b backward): the lowest ceiling a hold that way has had, the blocks storage
held the tape back out of the blocks shuttled, and the slowest block once at
speed. `lrn=` is gone with the thing it reported. `brk` climbing while the
rocker is held steady means the rocker is being read as released — an input
fault, not storage.

Investigation (forward against backward, path by path), the model
reproduction of the st80 failure, what st81 does **not** establish, and the
exact capture that settles it: `docs/stem-tape-shuttle-st81.md`. **Not yet
hardware-tested.** A device whose storage hiccups will still dip briefly at
each one; what st81 removes is the loss that followed.

---

## 12. Independent stem scratch — VALIDATED (st78: "sounds good", side LED feedback correct)

| | |
|---|---|
| Gesture | Hold **FUNCTION**, move **one stem's fader**. |
| Starting state | Playing. Nothing else in use: no rocker session, no Volume, Track or PLAY button, and FUNCTION not already used by FX or the loop. That stem not reversed. |
| Taking the stem | The fader must travel **48 counts** (about 1.3 % of its travel) from where it was when FUNCTION went down, seen on **two consecutive readings**. Measured on the host at about 90 ms after the fader starts moving. The first 48 counts are not played. |
| Movement | **Up = forward, down = backward.** Only travel counts, not absolute position: 6.5 frames of tape per count, so the full travel is about 0.5 s of audio. The playhead follows the fader smoothly (≈40 ms to settle). Speed follows the hand up to **2×**; a faster hand slips. |
| Fader still | The stem's playhead is **exactly still** and the stem is **silent** (2.7 ms fade). An 8-count dead zone rejects jitter. |
| Other stems | Continue as normal playback, completely untouched. |
| Audio | The stem's own source audio. Its fader gain, mute/solo, meters, FX (stem or master target), master volume and loop fades all apply to it as normal. |
| Release | **Release FUNCTION**. The stem fades back in at the **master's exact position and fraction**. No seek; the others are not touched. It can be silent for 2–6 blocks (≈10–32 ms) while its audio reloads. |
| Volume after release | Held at the previous level until the fader is brought back to it (§4.2). |
| One at a time | A second fader takes over only after the first has been **still for 150 ms**; the first stem rejoins, then the second is taken. |
| Ends the scratch | FUNCTION released; song stops or ends; master scratch (rocker); any Volume, Track or PLAY press; reversing that stem. |
| Loops | A stem inside a loop is **held inside it** (it stops at the ends; it does not wrap). On release it rejoins at the master's place in the loop. |
| Pitch | The other stems keep the song's pitch. The scratched stem moves at the hand's speed. |
| Lights | The scratched stem's **Track LED is held steady**: full while moving, 110 while still. The side row shows direction: S3 forward, S2 backward, S2 + S3 at 110 when still (outer LEDs when an effect has the middle two). Other lights unchanged. With FX mode open, an engaged effect keeps its Track LED. |
| Power | Fader at rest = FUNCTION alone: the countdown appears and the device powers off at 5.000 s. A drag slower than about ¼ of record speed also counts as rest (§2.2). |
| Storage | Fast scratching is limited by the stem's own memory buffer; the other three stems are never starved (host model). |
| Diagnostics | Serial line `STSSC … nz=` reports fader-rail noise, which has **not yet been measured**. |
| Sources | `st_stem_scr.h` (`ST_SSCR_ARM_COUNTS 48`, `ST_SSCR_HYST_COUNTS 8`, `ST_SSCR_FRAMES_PER_COUNT_Q8 1664`, `ST_SSCR_STEP_MAX 512`, `ST_SSCR_SWITCH_STILL_MS 150`); `main.c` (control-pass block, `g_stem_sscr_out.session` FUNCTION-branch block, `stem_audio_block()`, `stem_render_run()`); `st_led_mvp.c` `layer_stem_scratch()`; `docs/stem-tape-scratch-st77.md`. |

---

## 13. Faders and FUNCTION — summary

| FUNCTION | Fader moved | Result |
|---|---|---|
| Up | any | Stem volume (§4.2) |
| Down | ≥ 48 counts, playing, nothing else in use | Stem scratch (§12) |
| Down | less than 48 counts, or blocked | Nothing. Volume jumps on release (pre-existing behaviour). |

---

## 14. LED reference (whole system)

### 14.1 Priority, highest first

1. **Shutdown sequence.**
2. **Boot sequence.**
3. **Transfer**: Track row blinks at about 3 Hz (160 ms on / 160 ms off);
   side row shows the gauge.
4. **Solo** (Track row only, overlay shut): held buttons at full.
5. **Playing**:
   - Track row = per-stem **audio meters**, or the **loop chase** while
     looping.
   - **S4 = beat pulse.**
   - S1 = loop marker (§8.6).
   - Then the FX layer (§9.7), reverse (§7), master scratch (§10–11) and
     stem scratch (§12).
   - The **acknowledgement flash** (§9.8) is drawn over all of that.
6. **Powered on, not playing**: side row = **battery gauge**.
7. Untrusted battery reading: side row dark (a level is never invented).

**Song-navigation confirmations** (§14.6, st78) are drawn last of all, over
whichever of 4–7 applies, on the Track row only. Shutdown, boot and transfer
(1–3) still outrank them.

The power-off countdown (§2.2) is drawn directly by the FUNCTION branch
over the frame.

Source: `st_led_mvp.h` `st_led_mvp_decide()` priority list; `st_led_mvp.c`.

### 14.2 Boot and shutdown

| Sequence | Track row | Side row |
|---|---|---|
| Boot | full 0–100 ms | full 0–100 ms, fade 100–400 ms, then battery gauge (the boot sequence lasts 1,150 ms) |
| Shutdown | full 0–100 ms | full 0–100 ms, fade 100–400 ms |

### 14.3 Battery gauge (side row)

- 1–4 LEDs lit from S1.
- **Charging**: the top lit LED **blinks at about 1 Hz** (500 ms phases).
- **Charge complete**: all four solid.
- The thresholds are inherited **placeholders**, not yet calibrated.

Source: `st_led_mvp.h` `ST_LED_BATT_*`.

### 14.4 Brightness

| | |
|---|---|
| Gesture | Hold **FUNCTION + PLAY** for **5 s** (does not need release). |
| Effect | Toggles full / dim brightness, and **saves** the choice. |
| Status | IMPLEMENTED (inherited v1.2.2 behaviour, kept). |
| Source | `main.c` FUNCTION branch (`g_led_dim`, `g_meta.led_full`). |

### 14.5 Meters

The Track row while playing shows each stem's audio level, brightness only
(logarithmic, instant attack, 60–300 ms release, with a silence floor). It
is not tied to the tempo: a silent stem is dark.

Source: `st_stem_meter.h`.

---

### 14.6 Song navigation — VALIDATED (st78)

Track row only (T1–T4). The side row is never touched: it keeps the beat
while playing and the battery gauge while stopped. Each pattern replaces the
Track row for its duration; the frame underneath is back on the next frame.
"On" is full brightness (255).

| Event | Pattern | Step | Total |
|---|---|---|---|
| Next | one light runs **T1 → T2 → T3 → T4** | 45 ms | **180 ms** |
| Previous | one light runs **T4 → T3 → T2 → T1** | 45 ms | **180 ms** |
| Restart | all four, then the bar collapses to T1: **T1234 → T123 → T12 → T1** | 50 ms | **200 ms** |
| Empty playlist | **T1 + T4** on, off, on (T2, T3 dark) | 80 ms | **240 ms** |
| Failed to load | **all four**: on, off, on, off, on | 50 ms | **250 ms** |
| Loading | **T2 + T3** steady at level 110 (43 %) | — | from the end of the confirmation until the song is in; normally too short to see |

Frame-by-frame, for an animated guide (levels T1 T2 T3 T4):

```
NEXT      0-44 ms   255   0   0   0        PREVIOUS  0-44 ms     0   0   0 255
         45-89 ms     0 255   0   0                 45-89 ms     0   0 255   0
        90-134 ms     0   0 255   0                90-134 ms     0 255   0   0
       135-179 ms     0   0   0 255               135-179 ms   255   0   0   0

RESTART   0-49 ms   255 255 255 255        EMPTY     0-79 ms   255   0   0 255
         50-99 ms   255 255 255   0                80-159 ms     0   0   0   0
       100-149 ms   255 255   0   0               160-239 ms   255   0   0 255
       150-199 ms   255   0   0   0

FAILED    0-49 ms   255 255 255 255        LOADING             0 110 110   0
         50-99 ms     0   0   0   0
       100-149 ms   255 255 255 255
       150-199 ms     0   0   0   0
       200-249 ms   255 255 255 255
```

Source: `st_led_mvp.h` (`ST_LED_NAV_*`), `st_led_mvp.c` `layer_nav()`;
`main.c` `song_nav_show()`, `led_service()`. Tests: `tests/test_st_led_mvp.c`
`case_song_nav` (every millisecond of every pattern, in three contexts).

---

## 15. Inherited Tape Looper controls still reachable in stem mode

These are **INHERITED**. They live in `main.c`'s FUNCTION branch and run
whenever FUNCTION is held and no STEM TAPE feature has used that press. They
act on the original Tape Looper's state, not on stem playback. They are
**not part of the STEM TAPE control design** and have **no hardware result
recorded for stem mode**. Recommended for the public guide: **omit**
§15.2–15.4, or list them as "not used".

### 15.1 Tap tempo → USB-MIDI clock

| | |
|---|---|
| Gesture | Tap **FUNCTION alone** (each press under 600 ms) **4 or more times** at 50–200 BPM (taps 300–1200 ms apart, each within 20 % of the running average). |
| Effect | Sets a tempo grid that sends **USB-MIDI Clock (24 PPQN)**, even while stopped. Does **not** change stem playback speed. |
| Clear | Hold FUNCTION for ≥ 1 s within 1.5 s of a tap run. |
| Source | `main.c` FUNCTION release path (`tap_n`, `g_grid_*`), `audio_block_epilogue()`. |

### 15.2 FUNCTION + PLAY held 0.35–5 s → loop-length mode toggle

- Toggles the Looper's fixed/variable loop-length mode, and saves it.
- Plays a short LED animation on the side row: two whole-row flashes for
  "fixed", or a left-right sweep for "variable". The control loop is busy
  for about 0.5–1.4 s while it plays; audio continues.
- **No effect on stem playback.**
- Source: `main.c` `fnp_mode_toggle()`.

### 15.3 FUNCTION + Track held (about 75 ms) → bank jump

- Holding a Track button under FUNCTION for 3 passes runs `jump_to_slot()`.
  This changes and **saves** the Looper's song-slot index.
- It does **not** change the stem song, and stem playback is not reloaded
  while playing.
- It shares a gesture with reverse (§7) and FX latch/target (§9.4, §9.6):
  the **first** press of a reverse double-tap reaches this code.
- No audible effect on stem playback is expected, and reverse is validated
  on hardware. This is noted as a source finding (§19).
- Source: `main.c` FUNCTION branch (`bj_cnt`, `jump_to_slot()`).

### 15.4 FUNCTION + Volume / rocker → chop surface — REMOVED for Volume (st78)

- Through st77, with no loop running and FX mode closed, FUNCTION + VOL±
  stepped the Looper's chop offset. It acted on a Looper recording this
  firmware never has, and had no effect on stem playback.
- **st78: FUNCTION + VOL± is song navigation (§3.2).** The chop offset is no
  longer reachable from Volume.
- FUNCTION + rocker is master scratch on a stem song, so the rocker half of
  the chop surface is unreachable there, as before.
- Source: `main.c` FUNCTION branch (navigation block, then `g_chop_div`,
  `g_chop_off` for the rocker bands only).

---

## 16. USB transfers and firmware recovery

### 16.1 USB song transfer — IMPLEMENTED (companion-driven)

| | |
|---|---|
| Started by | The **host** (companion app) over USB CDC, by sending the 8-byte marker `SP1XFER!`. There is no button gesture. |
| On entry | Playback **stops**. Loop memory is released. |
| During | **Track row blinks at about 3 Hz**; side row shows the battery gauge. Counts as activity for the idle timer. **Does not** block the 5 s power-off. |
| Exit | Host command `X`, or automatically after **15 s** with no command. If the library or the selection changed, the selected song is loaded — stopped, at its beginning. |
| Sources | `main.c` `xfer_service()` (`MAGIC "SP1XFER!"`, 15 s timeout), `xfer_lib_command()`, `lib_xfer_exit()`, `stem_song_post_commit_reload()`. |

**Two kinds of storage** — the device tells the companion which it has:

| | v1.3 single-song storage | Song library (st78) |
|---|---|---|
| Holds | one song (plus a rollback copy) | up to 64 songs and a playlist |
| Upload | replaces the song; written to the inactive half | adds, replaces or deletes one song at a time; reorders without re-sending audio |
| Safety | a power loss mid-upload keeps the previous song | every change is all-or-nothing; a song is playable only after its audio has been read back and verified |
| Reached by | every device until a companion converts it | a companion's explicit "create library" command; the existing song is kept where it is |
| Companion | existing or new | new (an existing companion is read-only) |

Installing st78 does not convert the storage; it stays v1.3 until a companion
asks. Conversion is one-way.

Specification: `docs/stem-tape-library-protocol.md` (the `L` verb);
`docs/stem-tape-library-st78.md` (architecture, capacity, limitations);
`docs/stem-tape-transfer-v1.1.md`, `docs/stem-tape-bulk-upload-v1.md` (v1.3).
Status: **VALIDATED (st78)** — multi-song upload, playlist, navigation and
playback transitions tested on hardware with the companion. Tests:
`tests/test_song_library.c` (27 cases; power cut at every write), 31 mutations.

**st79 — faster uploads (IMPLEMENTED, not yet hardware-tested).** Nothing
changes at the front panel: transfer mode is entered, shown and left exactly
as above. With a companion that supports it, a song's audio now travels as a
*stream* — up to six 8 KB sectors in flight, written to the eMMC three at a
time, each still read back from the card and verified before it counts —
instead of one sector per round trip. An older companion keeps using the
st78 path, which is unchanged. The receive window is the loop memory that
transfer mode already releases on entry, so no playback buffer is borrowed
that has to be given back. The power-off hold is honoured throughout. The
device measures its own throughput (`L XSTATS`, and the `STFUP` diagnostic
line). Specification: `docs/stem-tape-library-protocol.md` §14; architecture,
modelled figures, limitations and the acceptance checklist:
`docs/stem-tape-fast-upload-st79.md`. Tests: `tests/test_fast_upload.c`
(18 cases; power cut at every write of a streamed upload), 68 mutations.

### 16.2 Firmware recovery (UF2 bootloader) — OUTSIDE THIS FIRMWARE

| | |
|---|---|
| Gesture | With the SP-1 **off**, **hold T1 + T4** and **plug in USB**. |
| Confirmation | **One** Track LED lights: UF2 bootloader mode. |
| Ownership | The bootloader image runs this check before STEM TAPE starts, so this firmware cannot affect it. |
| Removed | The Tape Looper's in-firmware "hold T1 + T4 for 1.2 s" reset-to-bootloader is **removed**. In STEM TAPE, T1 + T4 together is an ordinary two-stem solo. |
| Status | Procedure confirmed by the device owner (source comment). |
| Sources | `main.c` "enter_dfu() … REMOVED" note, power contract item D. |

---

## 17. Gesture priority and conflicts

When controls compete, the firmware resolves them in this order. Each rule
is in the named source.

1. **Power hold** is above everything. It is evaluated first on every pass,
   from physical facts only, and no feature can block, delay or shorten it
   (`power_hold_service()`; CI-checked).
2. **FX chord** (both Volume buttons) is seen before any other Volume
   consumer. A single Volume press waits up to 120 ms (`st_vol_route.h`
   rule 3, `st_fx_ctl.c`).
3. **Loop owns Volume** while a loop is running and PLAY or FUNCTION is held.
   This outranks master volume, effect parameters and target stepping
   (`st_vol_route.h` rule 2, `st_fx_ctl.c` `param_service()` /
   `target_service()`).
3a. **FUNCTION + Volume has exactly one owner** (st78, `st_songnav.h`
   `st_fnvol_owner()`):
   - a loop is active → the loop (rule 3);
   - else FX mode is open → the FX target walk (§9.6);
   - else → **song navigation** (§3.2).
   A latched effect with FX mode closed is not FX mode being open. One press
   is one action in all three: they share the overlay's one-per-press edge.
4. **Track buttons**:
   - FUNCTION held → reverse / latch / target, never solo (`st_ctl.c`
     `fn_trk`);
   - FX mode open → effects, never solo (`track_consumed_mask`);
   - otherwise → solo.
5. **One detector for FUNCTION + Track** (`st_ctl.c`), so the outcomes never
   overlap:
   - double-tap → reverse;
   - single tap → latch (FX mode);
   - 600 ms hold → target (FX mode).
6. **PLAY**:
   - with FUNCTION already down → FUNCTION + PLAY chord (§6.2, §6.3, §14.4),
     never play/stop and never a loop;
   - FUNCTION pressed after a loop has engaged → latch;
   - otherwise tap = play/stop, hold = loop.
7. **Rocker**:
   - FUNCTION held, playing → master scratch (withheld from pitch from its
     first sample);
   - FUNCTION up → pitch;
   - a rocker that was down before FUNCTION is a pitch click, not a
     scratch;
   - never master volume.
8. **Master scratch outranks stem scratch**, twice over: anything on the
   Volume/rocker rail blocks the fader gesture, and the audio engine detaches
   no stem while master scratch is active (`st_stem_scr.h`, `main.c`).
9. **Stem scratch is blocked** by a Volume, Track or PLAY press, or a
   FUNCTION press used by FX or the loop. Any of these during a stem scratch
   ends it. A reversed stem is never taken.
10. **Reverse**: one stem at a time.
11. **FUNCTION branch order** (`main.c`):
    - loop-used FUNCTION skips the branch;
    - master-scratch session;
    - stem-scratch session;
    - FUNCTION + PLAY tiers;
    - inherited bank jump;
    - FX chord;
    - **song navigation** (FUNCTION + VOL±, st78);
    - inherited chop surface (rocker bands only);
    - tap tempo / grid clear;
    - idle countdown.

---

## 18. Known limitations and edge cases (whole system)

0. **st82's loop resizing is not hardware-tested.** In the model the
   published loop window was already restored exactly by st81; what st82
   corrects is what was *played* while and after a loop was shortened. If a
   device on st82 still plays a different section once the original length
   is restored, the cause is not one the model contains
   (`docs/stem-tape-loop-anchor-st82.md` §3.3, §7).
1. **st81's shuttle is not hardware-tested**, and st79's upload stream has
   no hardware result recorded here yet. Every throughput figure for st79
   is modelled, not measured. st79's scrub ceiling and st80's were each
   tested on hardware and **failed** (§11); st81 removes what failed in
   st80. What causes the storage hiccups on the device, and whether the
   device can supply 1.5× in both directions, is **not measured**
   (`docs/stem-tape-shuttle-st81.md` §6–§7).
   (st77's independent stem scratch and st78's song library and navigation
   were tested on hardware with st78 and accepted.)
2. The **side-row direction** (S1 at the PLAY end) is not hardware-confirmed.
3. The **PLAY + Track ladder voltages** are predicted, not measured. Two or
   more Track buttons under PLAY read as PLAY only.
4. In 25 ms-pass paths, **FUNCTION presses shorter than about 60 ms** can be
   missed.
5. A **single Volume press is up to 120 ms late** (FX chord check). A single
   pitch click is 350 ms late, and a FUNCTION + PLAY single tap 450 ms late,
   both by design.
6. **Reverse and effect latching** are not available inside a momentary
   loop.
7. **Pitch is limited to +2.5 semitones** by storage throughput.
8. **Loops require a valid song tempo**; without one, the loop, the chase and
   the beat-locked lights are unavailable. Meters still work.
9. **A fader moved under FUNCTION without scratching** jumps its stem's
   volume on release.
10. **Fader-rail noise is unmeasured**: the stem-scratch thresholds are
    provisional.
11. **Battery gauge thresholds** are uncalibrated placeholders.
12. The **FUNCTION + PLAY mode-toggle animation** keeps the control loop busy
    for up to about 1.4 s (audio unaffected).
13. **Song navigation** (st78): no automatic advance at the end of a song; a
    playing song starts on the 350 ms spin-up after a change (no crossfade);
    the silent gap during a change is unmeasured; release FUNCTION last or a
    quick tap becomes a volume step. Full list:
    `docs/stem-tape-library-st78.md` §10.
14. The FX "pairing" hold (≥ 2 s) does nothing.
15. **Song library** (st78): 64 songs at most; no defragmentation; a
    replacement needs room for both copies; an interrupted upload restarts
    that song; the device's real storage capacity has not been measured.

---

## 19. Source findings — documentation versus code

Each item below was checked against the code, and **the code is
authoritative**. They are recorded so the public guide does not inherit them.

| # | Where | It says | The code does |
|---|---|---|---|
| 1 | `st_loop.h` header ("ENTRY … SEEKING BACK", "EXIT POSITION … loop_end") | Entry seeks back to the capture; exit resumes at loop end | `main.c` `stem_audio_block()`: **neither entry nor release moves the playhead** ("LOOP ENTRY: THE TRANSPORT IS NOT TOUCHED"; the release lets the current pass play out). This is a deliberate product ruling documented there. |
| 2 | `st_loop.h` ("PLAYBACK IS FORWARD ONLY … no reverse gesture") | No reverse | Per-stem reverse exists (§7). |
| 3 | `st_loop.h` ("DIVISION — FUNCTION + VOLUME") | FUNCTION must be held | `st_loop.c`: **PLAY or FUNCTION** held. |
| 4 | `main.c` comment at the classic Track decode ("Stem Tape's own control matrix gives them mute (tap), momentary solo (hold), lane loop (double-tap)…") | Tap mutes; double-tap = lane loop | **Tap = momentary solo only; no mute; no lane loop** (`main.c` "A TAP IS NOT A MUTE"; no lane-loop code exists). |
| 5 | `main.c` recovery note ("FUNCTION held 2.5 s -> power_off()") | 2.5 s | **5.000 s** (`ST_PWR_OFF_MS`). |
| 6 | `main.c` `next_slot()` ("Advance to the next song slot (FUNCTION tap)") | FUNCTION tap changes song | **Never called**; a FUNCTION tap is tap tempo (§15.1). |
| 7 | `main.c` FUNCTION branch (bank jump) | — | Still reachable on a stem song under FUNCTION + Track; changes the inherited slot index (§15.3). Candidate for explicit gating in a later firmware build — **not changed here**, by instruction. |
| 8 | `st_ladder.h` ("all fifteen masks are decodable … PLAY above all of them") | — | Correct for Track chords. PLAY + one Track was added in st71 with predicted bands (`st_ladder.c` `st_ladder_play_bands[]`). |

---

## 20. Cross-reference index (feature → primary sources)

| Feature | Primary source |
|---|---|
| Button ladder decode | `st_ladder.h/.c`, `st_vol_ladder.h` |
| One control pass | `st_ctl_pass.h`, `main.c` control loop |
| PLAY / Track dispatcher | `st_ctl.h/.c` |
| Loop | `st_loop.h/.c`; `main.c` `stem_ctl_apply()`, `stem_audio_block()` |
| Volume routing | `st_vol_route.h`; `main.c` `g_vol_table[]` |
| Pitch / half speed | `st_pitch.h/.c`, `st_fnplay.h/.c`; `main.c` `stem_snap_home()`, `stem_slow_toggle()` |
| Inertia | `st_inertia.h/.c` |
| Reverse | `st_ctl.c`; `main.c` `stem_audio_block()`; `st_transport.h` |
| FX control / DSP | `st_fx_ctl.h/.c`, `st_fx.h/.c`, `st_fx_insert.h` |
| Master scratch / scrub | `st_scratch.h`, `st_transport.h` |
| Stem scratch | `st_stem_scr.h`; `main.c` |
| Power | `st_pwr_hold.h/.c`, `st_pwr_idle.h/.c`; `main.c` `power_hold_service()`, `power_off()` |
| Lights | `st_led_mvp.h/.c`, `st_stem_meter.h`; `main.c` `led_service()` |
| Transfer | `main.c` `xfer_service()`; `st_transfer*.c`, `st_bulk_xfer.c` |
| Song library (st78) | `st_lib.h/.c` (catalog, playlist, allocation, migration), `st_lib_proto.h/.c` (the `L` verb); `main.c` `lib_meta_write()`, `xfer_lib_command()`, boot mount |
| Song navigation (st78) | `st_songnav.h`; `main.c` `song_nav_press()`, `song_nav_housekeeping()`, `lib_nav_service()`, `lib_stage_song()`; `st_led_mvp.c` `layer_nav()` |
| Recovery | UF2 bootloader (separate image); `main.c` removal note |

---

## 21. Stem-based song transitions (st83; changed st84) — st83 hardware session: audible but crackling, see §21.6; st84 NOT hardware-tested

Full description, limitations and the hardware acceptance checklist:
[`stem-tape-transitions-st83.md`](stem-tape-transitions-st83.md). This section
is the control-reference summary.

### 21.1 What it is

With a transition **armed**, the four stems can be moved from the playing
(outgoing) song to the next (incoming) song one at a time, in the order
**drums (T2) → bass (T3) → instruments (T4) → vocals (T1)**, and left at any
point in between. Each stem crosses in silence: its own transition filter
closes, its gain falls to zero, its source is switched, and it opens again.
The incoming song is tempo-matched from `bpm_q8` (matched, double or half
time) and its first downbeat is laid on the outgoing song's current bar line.

### 21.2 Gestures

| Gesture | Condition | Result |
|---|---|---|
| FUNCTION + hold VOL+ 500 ms | Playing; no loop; FX mode closed; a next song with usable tempo and downbeat, matchable inside 0.5×–1.155× | Arm. T1+T4 then T2+T3. |
| — as above, condition not met | | Refused: all four Track LEDs flash three times in 250 ms; nothing changes |
| Rocker ▲ held | Armed, FUNCTION up | After 300 ms, moves toward the incoming song, 2 s per stem, for as long as held |
| Rocker ▼ held | Armed, FUNCTION up | Moves back toward the outgoing song |
| Rocker released | Armed | **st84:** the stem in flight finishes its crossing at the same pace and the transition rests there — always on a whole number of stems. A stem under 375 ms into its crossing goes back instead. (st83: it stayed exactly where it was, leaving that stem filtered.) |
| Rocker click / double-click | Armed or not | Pitch ±½ / ±1 semitone as §6.1 — **st84:** of the *song's* tempo; see §21.6 |
| FUNCTION + hold VOL− 500 ms | Armed; no loop; FX mode closed | Cancel: walks back to the outgoing song, then T2+T3, T1+T4 |
| All four stems across and open | Armed; no loop running | Completes: "next song" chase; the incoming song is the song |
| FUNCTION + tap VOL+ / VOL− | Armed | An ordinary song change (§3.2); the transition is abandoned |

### 21.3 Priority (adds to §17)

- FUNCTION + Volume is the **loop's** while a loop is active and the **FX
  overlay's** while it is open, as before; arm and cancel exist only when the
  pair belongs to song navigation.
- FUNCTION + rocker is master scratch, as before; only the **bare** rocker,
  **held**, moves a transition.
- The power-off hold is decided before any of this and is not delayed by it.

### 21.4 Lights (adds to §14)

While armed, the Track LED of a stem that is on the incoming song is inverted
for 60 ms once every 960 ms; that of a stem part way across, every 240 ms.
Arm / cancel / refuse / complete are shown on the Track row by the navigation
layer (§14.6) and last 240–250 ms.

### 21.5 What is unchanged

Every control in §§2–13 works during an armed transition and a sustained
mashup. Loops apply to all four stems (the same bars of each song); reverse,
scratch, shuttle, pitch, half speed, volume, solo and FX act as they do on one
song. Snap home (§6.3) additionally returns a song to its own tempo if a
completed transition left it matched to another's.

### 21.6 st84: what the first hardware session changed

st83 on hardware (first session): both songs audible; the incoming stems not
clear; crackling during transitions and in a sustained mashup; playback
stopped once in an intermediate mashup; after a completed transition the song
could be pitched down but not back up. Causes found, the changes, and the
capture that confirms or refutes each: `docs/stem-tape-transitions-st84.md`.
At the front panel, st84 differs from st83 in four ways:

| | st84 |
|---|---|
| Rocker released mid-stem | The stem finishes crossing (table above) |
| The outgoing song ends during a transition | The incoming song plays on; the stems not yet sent are silent until they are. If both run out, playback ends on one song |
| Pitch after a completed transition | The matched tempo is where the pitch *starts*. Clicks move the song's own pitch: from an off-grid start the first click lands on the next half semitone, and it goes up through the song's own tempo (exactly) to +2.5 above it, down to −12 below |
| Pitch during a transition | The clicks are the outgoing song's; the top is where the *faster* of the two songs reaches +2.5 of its own tempo |

Stem scratch (§12) takes the stem's **own** song: a hand on a stem that is
already the incoming song's scratches the incoming song. If the transition is
moved past a stem while that stem is held, the stem goes quiet, changes song,
and comes back under the fader on the new song where that song is.
