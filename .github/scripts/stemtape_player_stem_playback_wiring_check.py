#!/usr/bin/env python3
"""Stem Tape Player -- stored four-stem playback wiring check (fail-closed).

Phase 2 slice 3B.1: proves the real production audio-data-path call
sequence -- continuous, multi-sector streaming via st_stem_stream.h's pure
state machine, handed off between threads through st_stem_bufmbox.h's
atomic mailbox -- is genuinely present in main.c's own source, not merely
that the callee symbols exist somewhere in the link (the runtime symbol-
presence gate's own CI step already proves THAT separately). Source-level
call-site proof, not link-level: reuses index_functions() from
stemtape_player_safety_gate.py (the SAME brace-depth enclosing-function
parser this repo's own write-safety gate already depends on and self-
tests -- see stemtape_player_safety_gate_parser_selftest.py) rather than
reimplementing a second C-source scanner.

Checks (every one a REAL call expression -- `symbol(`-- found, via
index_functions()'s own brace-depth tracking, textually inside the named
enclosing function's own body, skipping comment lines the same way
find_call_sites() in stemtape_player_safety_gate.py already does):

  1. The audio path is TWO functions, and both are checked in the
     function that genuinely makes each call.

     looper_audio_block() (the real-time mixer, called every I2S block
     from audio_thread()) is the mailbox CONSUMER and the RUN DECIDER: it
     calls st_stream_required_sector()/st_stream_sector_ready()/
     st_stream_advance_frames() (the pure streaming state machine,
     exclusively audio-thread-owned) plus st_stem_mbox_try_acquire()/
     st_stem_mbox_set_requested_sector() (the mailbox's consumer-side
     API) plus st_stem_mix_prepare() (mute/solo/gain ceiling, resolved
     once per block) -- and drives stem_render_run().

     stem_render_run() is the tight -O2 renderer: it calls
     st_pl_decode_frame_shared() (the real v1.2 per-frame decoder,
     RAM-only, no I/O) and st_stem_mix_frame_prepared() (the real
     4-stem-to-stereo mixdown).

     The PLURAL st_stream_advance_frames() is required on purpose.
     Advancing one frame at a time is exactly the per-frame cost this
     structure removed -- along with the per-frame sector division,
     residency test and barriered mailbox atomic -- so requiring the run
     form is what stops a silent regression back to it. The two forms are
     proven equivalent over a whole real song (identical song_frame,
     state, underrun count and audio hash) in tests/test_stem_stream.c.

     Together this is the "stored four-stem playback path actually
     references/uses st_stem_stream/st_stem_bufmbox/st_stem_mix"
     requirement: not incidental symbol presence, real call sites inside
     the real real-time audio functions.

  2. streamer_thread() (the one thread that ever touches flash) -- the
     mailbox PRODUCER -- calls st_stream_init() (seeding the state
     machine from the real selected song's own STIX geometry, once, at
     boot) and stem_read_groups() (validating EVERY group
     read, not just the first -- read-only geometry access, safe from
     the producer thread) plus st_stem_mbox_init()/st_stem_mbox_
     producer_next_run()/st_stem_mbox_publish_ready() (the atomic
     ring's producer-side API) -- proving both the boot-time first
     sector AND the continuous per-pass prefetch that streams the rest
     of the song go through the real state machine and the real atomic
     handoff, never a shared struct touched directly by both threads.

  3. audio_thread() (the real I2S TX loop) calls looper_audio_block()
     (the decoder+mixer, check 1 above) and i2s_write() -- proving the
     final link Phase 2's own "full playback gate" slice requires: the
     mixer's real stereo output feeds the SAME I2S write call site the
     golden classic bus already used, unconditionally, every block --
     not a separate/parallel output path. This is the "prove the real
     streamer, decoder, mixer AND I2S caller chain is linked" proof, at
     the source level (main.c is not itself host-testable -- see tests/
     test_stem_playback_gate.c's own doc comment for the complementary,
     REAL two-thread algorithmic proof over the real fixture).

  4. Phase 3 control-matrix (fader + mute + solo, momentary hold
     corrected): looper_audio_block() builds its st_stem_mix_channel_t
     array from the SAME control surface the classic engine's own PASS
     A/B already read (trk[s].vol_q8, trk[s].muted, trk[s].solo -- see
     main.c's own PASS C comment for why that cross-thread read is
     safe), not from a hardcoded placeholder. This is a substring check,
     not a call-site check (an array-field read is not a call
     expression), so it is REQUIRED_SUBSTRINGS below, checked the same
     fail-closed way. Also proves main() genuinely CALLS
     st_track_hold_tick() (REQUIRED_CALLS -- the pure, host-tested
     momentary hold-timing state machine that actually drives trk[].solo
     now, not a hardcoded placeholder or the earlier, corrected release-
     time toggle) AND that main()'s own release-episode handler reads
     track_hold[ti].solo_active (REQUIRED_SUBSTRINGS) to decide whether
     to suppress its own tap-to-mute action -- both ends of the
     corrected wire proven present in source, not just one.

  5. LED slice: led_service() is the SINGLE semantic owner of all eight
     LEDs -- it gathers live state and hands it to one pure decision,
     and it must not decide anything itself. This gate requires it to
     call st_led_batt_classify(), st_led_mvp_decide() and
     led_apply_frame() (REQUIRED_CALLS), and to read
     atomic_get(&g_stem_song_selected) and trk[i].solo
     (REQUIRED_SUBSTRINGS) -- proving the live transport/mixer state
     really reaches the pure decision, and that the decision's output
     really reaches the physical renderer. The forbidden lists below are
     the other half of that proof: no second renderer, no competing
     legacy mask, and no persistent per-track mute concept (Stem Tape's
     Track button is an immediate momentary solo, never a mute).

  6. Beat/chase from real STIX timing: streamer_thread()'s boot code
     genuinely reads lib.active.bpm_q8/downbeat_frame (the selected STIX
     record's own authoritative song-level timing -- and under v1.2 the
     ONLY source of it, since a group header carries identity rather
     than tempo) before calling the real st_beat_timing_init()
     (REQUIRED_CALLS); audio_block_epilogue() genuinely calls
     atomic_set(&g_stem_song_frame_pub, ...) once per block
     (REQUIRED_SUBSTRINGS -- an atomic-write call whose OWN argument is
     what proves it is the right one, not just any atomic_set); and
     led_service() calls st_beat_pulse() (REQUIRED_CALLS) on BOTH
     &g_stem_beat_timing and atomic_get(&g_stem_song_frame_pub)
     (REQUIRED_SUBSTRINGS). Requiring both arguments by name is what
     stops a second, free-running LED clock from reappearing: the pulse
     can only be derived from the same song position the audio path
     publishes.

     WHAT USED TO BE HERE, and the correction that reversed it. This gate
     once required led_service() to call st_beat_phase_on_beat()/
     st_beat_led_decide(). That pair derived ONE boolean from the STIX
     tempo and handed the SAME value to all four Track LEDs, so they
     flashed uniformly, carrying no bar position and no dynamics. They
     are DELETED from src/st_beat_phase.c and still forbidden below.

     The gate then went the other way and FORBADE per-stem metering
     (src/st_stem_meter.c), on the reasoning that "a level meter dimmed a
     stem that was plainly audible during a quiet passage". That is
     reversed, and stated plainly because it was the wrong call: dimming
     during a quiet passage is the display WORKING. The Track row's job
     is to show what each part of the arrangement is doing, and a row
     that reads the same whether a stem is resting or driving the song
     shows nothing. The intervening design -- a shared beat envelope,
     merely SCALED per stem, dark between pulses -- was four tempo
     indicators: it told the player what the clock was doing, which they
     could already hear, instead of what each stem was doing, which they
     could not see any other way.

     The Track row now carries each stem's own enveloped level, with no
     beat gate and no chase accent, and st_stem_meter_update()/
     st_stem_meter_brightness() are REQUIRED in led_service() below.
     st_beat_timing_init() is still called and still required -- the
     tempo is still parsed, and S4 still shows it. What changed is only
     what the Track row consumes.

Fails closed: main.c missing, either function's body not found, or any
required call site/substring absent.

Usage: stemtape_player_stem_playback_wiring_check.py <main.c> <out-report.md>
"""

from __future__ import annotations

import os
import re
import sys
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR))

from stemtape_player_safety_gate import function_body_bounds, index_functions  # noqa: E402

REQUIRED_CALLS = {
    # THE AUDIO PATH IS THREE FUNCTIONS, and each call is required in the one
    # that genuinely makes it.
    #
    #   looper_audio_block()  -- DISPATCHES. Its first act is the Stem Tape
    #       decision; when a stem song is playing it renders through
    #       stem_audio_block() and RETURNS, so none of the inherited classic
    #       recorder/transport/PASS A/PASS B work below it executes at all.
    #   stem_audio_block()    -- the fast path: channel strip, mailbox, stream
    #       bookkeeping, run dispatch.
    #   stem_render_run()     -- the tight -O2 per-frame decode+mix loop.
    #
    # Splitting them this way is the fix for the physical playback failure, so
    # the split itself is what these checks pin. See also the BYPASS section
    # below, which proves the dispatch really is a bypass and not another
    # conditional downstream of the expensive passes.
    "looper_audio_block": [
        "stem_audio_block",
        "master_vol_ramp",
        "audio_block_epilogue",
        # ONE LEVEL OF INDIRECTION, AND BOTH LINKS ARE CHECKED. Per-track
        # reverse made these four streams, and PLAY/STOP are facts about the
        # SONG rather than about any one head -- so they go through helpers
        # that cannot reach three heads and miss one. Requiring the helper
        # here and its own call to the real API below is STRICTLY stronger
        # than the old single check: it proves the caller reaches the helper
        # AND that the helper still does the thing.
        "stem_streams_play",
        "stem_streams_stop",
    ],
    "stem_streams_play": [
        "st_stream_play",
    ],
    "stem_streams_stop": [
        "st_stream_stop",
    ],
    "stem_streams_init": [
        "st_stream_init",
    ],
    "stem_audio_block": [
        # THE LOOP'S WRAP AND EXIT BOTH GO THROUGH THE REAL SEEK. Requiring
        # the call here is what stops either one regressing to a bare
        # song_frame assignment that would leave residency claiming a sector
        # this frame does not live in -- the stale-data failure.
        "st_stream_seek",
        "st_stem_mix_prepare",
        "stem_render_run",
        "st_stream_required_sector",
        # st67: adopting a sector (pin, then ring: st_stream_sector_ready() +
        # st_stem_mbox_try_acquire()) and advancing the heads (the RUN form,
        # st_stream_advance_position()/_frames()) are st_transport.h's, and
        # section J forbids stem_audio_block() doing either on its own. The
        # run form's equivalence to the per-frame form is still proven over a
        # whole real song in tests/test_stem_stream.c.
        "st_xport_adopt",
        "st_xport_commit",
        "st_stem_mbox_set_requested_sector",
    ],
    "stem_render_run": [
        # v1.2: the decode is now four per-stem GROUPS rather than one
        # interleaved sector, which is the change that makes a stem's read
        # address independent of the others'. The _shared form is the one the
        # hot loop uses while all four heads are together; per-track reverse
        # is what starts passing different indices, through the array form.
        "st_pl_decode_frame_shared",
        # THE INLINE FORM, and requiring it by name is deliberate.
        #
        # st50 moved the mixdown arithmetic into st_stem_mix.h as
        # st_stem_mix_frame_prepared_inline(); the out-of-line
        # st_stem_mix_frame_prepared() now calls that, so there is still
        # exactly one implementation and the host tests and the FX gate
        # still exercise the code this loop runs. What changed is which
        # entry point the 48 kHz path uses: a pointer to an
        # st11_audio_frame_t crossing a translation unit obliged the
        # compiler to spill eight int32_t to the stack and the callee to
        # load them back, 48,000 times a second, computing nothing.
        #
        # The name checked here has to be the one the render loop actually
        # calls or this gate stops proving anything -- and it must be the
        # _inline suffix specifically, because the bare name is a prefix of
        # it: accepting the short form would let a regression back to the
        # out-of-line call pass unnoticed.
        "st_stem_mix_frame_prepared_inline",
    ],
    "streamer_thread": [
        # Same indirection, same reasoning as PLAY/STOP above: a song load is
        # a fact about the song, and stem_streams_init() is checked separately
        # to still call the real st_stream_init().
        "stem_streams_init",
        # v1.2 REPLACES THE SECTOR-HEADER CHECK WITH A GROUP-HEADER ONE, and
        # it is a stronger check, not a weaker one. A v1.1 STSC header could
        # say "I am sector 7"; it could not say which stem it was, because a
        # sector held all four. A group header names the stem AND the span, so
        # stem_read_groups() rejects a read that landed in another stem's
        # region -- the failure mode song-planar newly makes possible, caught
        # by construction rather than heard.
        "stem_read_groups",
        "stem_prime_group0",
        "st_stem_mbox_init",
        # The BATCHED producer, not the single fill: four per-stem rings cost
        # four fills per span, and requiring the run form is what stops a
        # regression to one-group-per-read (5147 us against a 7083 us span).
        "st_stem_mbox_producer_next_run",
        # st83: published UNDER THE GENERATION IT WAS READ FOR. A stem can be
        # pointed at another song while a read for the old one is in flight;
        # the plain publish would file that read under the new song.
        "st_stem_mbox_publish_ready_gen",
        "st_beat_timing_init",
    ],
    "audio_thread": [
        "looper_audio_block",
        "i2s_write",
    ],
    "main": [
        "st_track_hold_tick",
        # THE ONE DISPATCHER. Every Stem Tape control decision -- the ladder
        # classification, the Track mask, the PLAY gesture, the loop grammar
        # -- runs through st_ctl_service(), called once per control pass.
        # Requiring the CALL is what stops any of it regressing to an inline
        # re-implementation, or to decode_tracks()' single identity, which
        # cannot express "two pressed" at all.
        #
        # st70: the call is made by st_ctl_pass_route() (src/st_ctl_pass.h),
        # the one control pass main.c and the composition gates share.
        # Sections J-6 and K-1 check that header makes it, and in what order.
        "st_ctl_pass_route",
        # ...and its result must actually be applied to the device.
        "stem_ctl_apply",
        # COLD BOOT. The one-bar default and every gesture edge are reset
        # exactly once, at startup.
        "st_ctl_reset",
    ],
    "led_service": [
        # THE SINGLE SEMANTIC LED OWNER. led_service() must gather live state
        # and hand it to the pure decision -- it must not decide anything
        # itself.
        "st_led_batt_classify",
        "st_led_mvp_decide",
        "led_apply_frame",
        # BEAT/CHASE FROM STIX TIMING. led_service() must derive the pulse
        # from the real tempo snapshot and the live song position -- not
        # from a clock of its own. This still drives S4; it no longer
        # reaches the Track row.
        "st_beat_pulse",
        # THE AUDIO-REACTIVE TRACK ROW. Both halves are required, and
        # requiring them HERE is what makes "the lights follow the audio" a
        # property of the source rather than a promise: the envelope must be
        # advanced from live per-stem peaks, and its brightness must be what
        # reaches st_led_inputs_t. A build that linked the meter but never
        # called it would show a beat-driven or dead row and still pass a
        # symbol-presence check.
        "st_stem_meter_update",
        "st_stem_meter_brightness",
    ],
}

# ---------------------------------------------------------------------------
# BYPASS PROOF (the reason this whole restructure exists).
#
# Requirement 1 of the physical-playback fix: when a validated Stem Tape song
# is selected, the inherited classic-loop transport, resampling, recording,
# classic mixing and classic play-ring processing must be BYPASSED -- not run
# first and then ignored. Two independent, fail-closed checks:
#
#   A. stem_audio_block() may not NAME any classic-engine symbol. It cannot
#      accidentally depend on classic work if it cannot refer to it.
#   B. looper_audio_block() must reach its stem `return;` BEFORE the first
#      classic-engine statement in its own body. This is what makes the
#      dispatch a bypass: a version that ran PASS A/PASS B first and then
#      branched would fail here even though every call-site check above still
#      passed.
CLASSIC_SYMBOLS = ["mix32", "posb", "fracb", "vol_s", "pring", "soft_limit",
                   "g_loop_active", "g_pphase", "g_consume_pos", "g_cur_speed_q16"]
# First classic statement markers, searched in looper_audio_block()'s body.
CLASSIC_MARKERS = ["mix32[", "posb[", "fracb[", "vol_s[", "g_rec_track", "g_pphase"]

# ---------------------------------------------------------------------------
# LED OWNERSHIP PROOF.
#
# The whole point of the LED repair is that exactly ONE thing decides what the
# eight LEDs show. Two fail-closed checks make that structural rather than a
# convention someone has to remember:
#
#   A. These names must not exist ANYWHERE in main.c -- not as a definition,
#      not as a call. show_song_leds() painted the side row as a 16-song
#      bank/position display, which on a one-song device blinked a side LED
#      forever to announce "song 1 of 16"; that is the physical symptom this
#      work exists to remove. Requiring its ABSENCE, rather than requiring
#      that the Stem Tape path avoids calling it, is what makes "it cannot
#      control the side LEDs in Stem Tape mode" a property of the source
#      instead of a promise.
#
#   B. led_service() must not write the physical LED masks directly. Every
#      pin write belongs to led_apply_frame(), which renders a frame the
#      pure decision produced. If led_service() could still call
#      track_led_on()/led_on()/etc. it would be a second owner again, which
#      is exactly the state this replaced.
LED_FORBIDDEN_ANYWHERE = [
    "show_song_leds",     # the inherited 16-song bank/position side display
    "g_trk_level_active",       # the meter's renderer gate
    "led_apply_mode",           # the superseded three-state applier
    # The retired tempo boolean and the on/off/ghost track decision it fed.
    # Deleted outright from src/st_beat_phase.c (see this file's own docstring,
    # check 6): one boolean handed to all four Track LEDs makes them flash
    # uniformly with no bar position, which is the exact display this firmware
    # was corrected away from. st_beat_pulse() is the replacement. Naming them
    # here means re-wiring either one fails with this explanation rather than
    # an unexplained link error.
    "st_beat_phase_on_beat",
    "st_beat_led_decide",
]

# ======================================================================
# THE LOOP MAY NOT MOVE THE PLAYHEAD EXCEPT AT A BOUNDARY.
# ======================================================================
# Engaging or releasing the loop changes the transport's RULES, never its
# POSITION. Only the playhead crossing loopEnd may move it.
#
# The firmware used to seek BACK to the captured frame on engage --
# loop_start is captured at PLAY-DOWN, so that replayed the whole hold --
# and forward to loop_end on release. On a vocal reading "for me no",
# engaging during "me" gave "for me - me no", with the syllable audibly
# restarting. Reported from hardware.
#
# Each name below is a load-bearing part of one of those two seeks. Naming
# them here means reintroducing either one fails with THIS explanation
# rather than as a silent behaviour change that only a listener would
# catch. Comments may still discuss them; code may not use them.
LOOP_FORBIDDEN_ANYWHERE = [
    "ST_SEAM_JUMP_ENTER",     # the entry seek's jump kind
    "ST_SEAM_JUMP_EXIT",      # the release seek's jump kind
    "g_stem_loop_enter_fr",   # the frame the entry seek landed on
    "g_stem_loop_resume_fr",  # the frame the release seek landed on
]

# led_service() must not read trk[].muted at all: Stem Tape has no persistent
# mute, and a display that consulted one would be showing state no gesture in
# this firmware can produce.
LED_FORBIDDEN_IN_LED_SERVICE_EXTRA = ["trk[i].muted"]
LED_FORBIDDEN_IN_LED_SERVICE = [
    "track_led_on(", "track_led_off(", "track_led_ghost(",
    "led_on(", "led_off(", "track_all_off(",
    "g_led_level[", "g_led_p0_on", "g_led_p1_on",
] + LED_FORBIDDEN_IN_LED_SERVICE_EXTRA

# Substring checks (see REQUIRED_CALLS's doc comment, check 4): these are
# array-field reads/assignments, not call expressions, so they cannot be
# found by calls_in_function()'s `name(` regex -- a plain per-line substring
# search within the function's own body (skipping comment-only lines, same
# as calls_in_function()) is enough, since each string here is specific
# enough not to appear incidentally in unrelated code or in a real (non-
# comment) statement other than the one it is meant to prove.
REQUIRED_SUBSTRINGS = {
    "stem_audio_block": [
        # The window bounds the run, so the wrap lands on a frame boundary
        # instead of inside a rendered run. Both gesture edges are ONE-SHOTS
        # consumed with an atomic CAS, so one gesture is seen exactly once.
        "atomic_cas(&g_stem_loop_enter_req, 1, 0)",
        "atomic_cas(&g_stem_loop_exit_req, 1, 0)",
        # THE PERIODIC BOUNDARY. With no entry seek the playhead can begin
        # OUTSIDE the window -- loop_start is captured at PLAY-DOWN and the
        # hold can outlast a short division -- so the boundary approached is
        # the first loop_start + n*len above it. Without this a short loop
        # would silently never wrap, which is worse than a click because it
        # looks like nothing happened.
        # st67: the formula lives in st_transport.h (st_xport_loop_end()),
        # is called before the arm AND again after the jump, and is exercised
        # by tests/test_transport_gate.c's late-engage loop cases.
        "st_xport_loop_end(lp_on, tr, lp_lo, lp_hi)",
        # THE LOOP WINDOW BOUNDS THE RUN, now once per HEAD and in the
        # direction that head is travelling: forward it stops at loop_end,
        # backward at loop_start. Both spellings are required, because
        # dropping either one is a head that runs out of the window --
        # silently unrolling the loop into the following material forward, or
        # off the front of it backward.
        # st67: both clamps are st_xport_bounds()'s, which this must call with
        # the window.
        "st_xport_bounds(g_stem_stream, s_stem_transport, resident,",
        # st72: ...and in the direction the TRANSPORT is travelling (`xdir`),
        # with the hand's edge clamp (`scr_on`, `&at_edge`).
        "needed, lp_on, lp_lo, lp_end, xdir, scr_on,",
        "&at_edge, fis, dirs, run_k);",
        "trk[s].vol_q8",
        "trk[s].muted",
        "trk[s].solo",
    ],
    "audio_block_epilogue": [
        "atomic_set(&g_stem_song_frame_pub",
    ],
    "main": [
        "track_hold[ti].solo_active",
        # ONE SAMPLE PER PASS, fed to the ONE classifier. The dispatcher must
        # be given the pass's own ladder reading, and the inherited decode
        # must be given that same reading -- never a second conversion.
        "pi.trk_raw        = st_trk_raw",
        "int trk_raw = st_trk_raw",
        # THE INHERITED DECODE IS BLIND IN STEM MODE. With a stem song
        # selected it is handed TRK_NONE, so no classic gesture -- including
        # the 400 ms hold-to-restart -- can fire underneath the dispatcher.
        "if (stem_ctl) {",
        # ...and the restart is additionally gated by name.
        "if (!stem_ctl && committed == TRK_PLAY) {",
        # FUNCTION ARBITRATION HAPPENS FIRST. The dispatcher runs above the
        # FUNCTION branch, and a press it consumed never reaches that branch
        # -- which is what makes the loop latch reachable at all.
        #
        # THIS LINE USED TO BE PINNED AS REQUIRED SOURCE TEXT, and that was a
        # mistake worth recording rather than quietly deleting. The gate was
        # written to protect the loop latch; nobody wrote the complementary
        # gate proving power-off stays reachable. So when st55 made the
        # shutdown unreachable through exactly this construct, CI stayed
        # green -- and would have gone RED had the bug been fixed. A gate that
        # pins an `if` condition is pinning BOTH branches, and both need a
        # stated owner. See docs/postmortems/2026-09-scratch-series.md 0.3.
        #
        # The branch itself still exists and is still feature-gated, which is
        # correct: what it now guards is musical (tap tempo, the grid clear,
        # the FN+PLAY toggle) and those MAY be consumed. What it no longer
        # guards is the shutdown. That is asserted below, by absence.
        "if (pwr_pressed() && !g_stem_ctl_out.function_consumed) {",
        # THE POWER TIMER IS UNCONDITIONAL, ABOVE EVERY DISPATCHER, and it is
        # handed the WHOLE physical control map -- AIN0 settled, AIN1 decoded,
        # and (inside the service) fader movement. Not a convenient subset:
        # FUNCTION + rocker is a real performance interaction, and a timer that
        # could not see the rocker would shut the device down underneath one.
        "(void)power_hold_service(st_ladder_mask(&fx_track_ladder) != 0u ||",
        # THE DECISION IS NOT MADE HERE. The glue hands physical facts to the
        # pure service and acts on its answer; every branch that decides
        # anything is in st_pwr_hold.c and host-tested.
        "st_pwr_gov_service(&s_pwr_gov, &in, &out);",
    ],
    "stem_ctl_apply": [
        # THE PUBLISHED MASK IS WHAT REACHES THE MIXER.
        "trk[k].solo = ((o->track_mask >> k) & 1u) ? 1u : 0u;",
        # THE EXIT IS A FLAG, NOT A SEEK. Clearing `active` is the entire
        # exit as far as the transport is concerned. The resume frame is
        # deliberately no longer published or consumed: a release may not
        # move the playhead, so there is nothing to seek to. Its absence is
        # asserted in FORBIDDEN_SUBSTRINGS below.
        "atomic_set(&g_stem_loop_active, 0);",
        # THE ENTRY IS A FLAG TOO -- the one-shot edge, with no frame.
        "atomic_set(&g_stem_loop_enter_req, 1);",
        # BOTH PINNED REGIONS ARE REQUESTED FROM THE ARM ONWARDS, so the
        # wrap back to loop_start lands on resident bytes from the first
        # lap onward.
        "g_stem_loop_pin_want[ST_LOOP_PIN_ENTRY]",
        "g_stem_loop_pin_want[ST_LOOP_PIN_EXIT]",
        # THE ONLY PLACE the transport toggles for a Stem Tape song.
        "if (o->play_tap) {",
    ],
    "led_service": [
        "atomic_get(&g_stem_song_selected)",
        # The LED row must build its mask FROM trk[].solo -- the value that
        # actually reached the mixer -- so what is lit is what is heard.
        "in.solo_mask |= (uint8_t)(1u << i)",
        # The pulse's two inputs, by name: the STIX-derived tempo snapshot
        # and the authoritative song-frame mirror. Requiring BOTH is what
        # stops a second, free-running LED clock reappearing.
        "&g_stem_beat_timing",
        "atomic_get(&g_stem_song_frame_pub)",
        "trk[i].solo",
    ],
    "stem_render_run": [
        # Per-stem activity published from the SAME prepared gain the mixer
        # multiplies by -- one audibility rule, not two, so a stem that is
        # silenced in the mix can never scale a lit Track LED.
        "prep->gain_q8[sp] == 0",
    ],
    "streamer_thread": [
        "lib.active.bpm_q8",
        "lib.active.downbeat_frame",
        # NO hdr.bpm_q8 / hdr.downbeat_frame ANY MORE, and nothing weakened.
        # v1.1's 32-byte STSC header repeated the tempo fields and this gate
        # required the boot code to cross-check them -- but the check only ever
        # LOGGED a disagreement: the STIX record always won and the sector copy
        # was never acted on. A v1.2 group header is eight bytes of identity
        # (magic, stem, span) and carries no timing at all, so the single
        # authority is now also the only one. What replaced the check is
        # stronger and lives in REQUIRED_CALLS: stem_read_groups() validates
        # every group against the stem AND span it was asked for, which a
        # sector header could not do because a sector held all four stems.
    ],
}


def strip_c_comments(s: str) -> str:
    """Blank comments while preserving line numbering, so a gate can never be
    satisfied -- or broken -- by its own explanatory prose. The scratch series
    shipped an extractor that matched its own comment; this is that lesson."""
    s = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), s, flags=re.S)
    s = re.sub(r"//[^\n]*", "", s)
    return s


def calls_in_function(lines: list[str], func_of_line: dict[int, str | None], func_name: str) -> set[str]:
    """Every bare-call symbol (`name(`, skipping comment-only lines) found
    textually inside `func_name`'s own body, using func_of_line's already-
    computed enclosing-function map to know which lines belong to it."""
    found: set[str] = set()
    for i, line in enumerate(lines, 1):
        if func_of_line.get(i) != func_name:
            continue
        stripped = line.strip()
        if stripped.startswith(("*", "//")):
            continue
        for m in re.finditer(r"\b([A-Za-z_][A-Za-z0-9_]*)\s*\(", line):
            found.add(m.group(1))
    return found


def substrings_in_function(lines: list[str], func_of_line: dict[int, str | None], func_name: str) -> str:
    """Every non-comment line of `func_name`'s own body, joined -- cheap
    enough at main.c's size, and simpler than tracking per-substring
    line hits when REQUIRED_SUBSTRINGS' own strings are already specific
    enough not to false-positive against unrelated code."""
    kept: list[str] = []
    for i, line in enumerate(lines, 1):
        if func_of_line.get(i) != func_name:
            continue
        stripped = line.strip()
        if stripped.startswith(("*", "//")):
            continue
        kept.append(line)
    return "\n".join(kept)


def _st84_ok(sab, full_src, render_code, main_c_path):
    """The st84 wiring, main.c against tests/test_mash_gate.c."""
    src_dir = os.path.dirname(main_c_path)
    mg = strip_c_comments(open(os.path.join(src_dir, "..", "tests", "test_mash_gate.c"),
                               errors="ignore").read())

    def order(text, *needles):
        pos, at = [], 0
        for n in needles:
            at = text.find(n, at)
            if at < 0:
                return False
            pos.append(at)
            at += len(n)
        return True

    def once(text, needle):
        return text.count(needle) == 1

    over = code_only_text(full_src, "static bool mash_song_over(")
    rig_over = mg[mg.find("static bool song_over(void)"):mg.find("static void end_of_song(void)")]
    ctx = code_only_text(full_src, "static void mash_pitch_ctx(")
    rig_ctx = mg[mg.find("static void pitch_ctx(st_pitch_ctx_t *cx)"):mg.find("static uint32_t PIT_NOW")]
    arm = code_only_text(full_src, "static st_mash_refusal_t mash_arm(")
    house = code_only_text(full_src, "static void mash_housekeeping(")
    return bool(
        # the renderer: the pair, in its contract order, and the general walk behind it
        order(render_code, "st_rs_cursor_part(frame_in_group, dirs, src_avail, frac, s_rs_prev_valid,",
              "const bool pair = multi &&",
              "st_rs_cursor_pair_begin(&pp, members, frame_in_group, dirs, src_avail,",
              "} else if (pair) {",
              "st_rs_cursor_pair_fetch(&pp, grp, &nxt);", "if (k == 0u) {",
              "st_rs_cursor_prime(&nxt, &s_rs_prev, s_rs_prev_valid, false);",
              "(int32_t)st_rs_cursor_pair_frac(&pp, sp);",
              "st_rs_cursor_pair_advance(&pp, grp, &nxt, &s_rs_prev);",
              "st_rs_cursor_index_m(", "st_rs_cursor_advance_m(",
              "if (pair) {", "st_rs_cursor_pair_finish(&pp, frac_io, used_out);",
              "} else if (group != 0u) {") and
        all(once(render_code, n) for n in ("st_rs_cursor_pair_begin(", "st_rs_cursor_pair_fetch(",
                                           "st_rs_cursor_pair_advance(",
                                           "st_rs_cursor_pair_finish(")) and
        order(mg, "st_rs_cursor_part(fig, dirs, src_avail, frac, PV, MRATE, members);",
              "const bool pair = multi && !NO_PAIR &&",
              "st_rs_cursor_pair_begin(&pp, members, fig, dirs, src_avail, frac, MRATE);",
              "} else if (pair) {",
              "st_rs_cursor_pair_fetch(&pp, grp, &nxt);", "if (k == 0u) {",
              "st_rs_cursor_prime(&nxt, &PREV, PV, false);",
              "(int32_t)st_rs_cursor_pair_frac(&pp, sp);",
              "st_rs_cursor_pair_advance(&pp, grp, &nxt, &PREV);",
              "} else if (pair) {", "st_rs_cursor_pair_finish(&pp, FRAC, used_out);") and
        # a song runs out
        order(sab, "st_xport_backstop(", "if (eof_seen && !lp_on && mash_song_over()) {",
              "} else", "if (eof_seen && !lp_on) {", "stem_streams_end_of_song();") and
        order(over, "st_mash_song_over(&s_mash, g_stem_stream, &tr, s_stem_rate_frac, s_rs_prev_valid,",
              "s_stem_transport = (uint8_t)tr;", "mash_after_flip();", "return true;",
              "if (s_mash.active) {", "st_mash_end(&s_mash, g_stem_stream, g_stem_mbox);",
              "atomic_set(&g_stem_mash_pub,", "return false;") and
        order(mg, "if (eof_seen && !lp_on && song_over()) {", "} else", "if (eof_seen && !lp_on) {",
              "end_of_song();") and
        order(rig_over, "uint32_t tr = TRANSPORT;",
              "st_mash_song_over(&M, S, &tr, FRAC, PV, &JUMP_PEND, &SEAM)",
              "TRANSPORT = (uint8_t)tr;", "after_flip();", "return true;", "if (M.active) {",
              "st_mash_end(&M, S, MB);", "return false;") and
        # the fold, before the rate
        order(sab, "const uint32_t fold = st_pitch_fold_seq(&s_stem_pitch);",
              "if (fold != s_pitch_fold_seen) {", "s_pitch_fold_seen = fold;",
              "(void)st_mash_mul_reset(&s_mash);",
              "st_pitch_effective_q16(&s_stem_pitch, s_stem_slow_q16);",
              "base_q16 = mash_base_rate(base_q16, scr_on);") and
        order(mg, "const uint32_t fold = st_pitch_fold_seq(&PIT);", "if (fold != FOLD_SEEN) {",
              "FOLD_SEEN = fold;", "(void)st_mash_mul_reset(&M);",
              "base_q16 = st_mash_rate_limit(&M, base_q16,") and
        # what a pitch step is measured against
        order(ctx, "cx->mul_q16     = mul_home;", "cx->mul_max_q16 = mul_home;", "cx->fold        = true;",
              "cx->mul_q16     = (ctl_deck == home_deck) ? mul_home : mul_in;",
              "cx->mul_max_q16 = (mul_in > mul_home) ? mul_in : mul_home;",
              "cx->fold        = false;") and
        order(rig_ctx, "cx->mul_q16 = mul_home;", "cx->mul_max_q16 = mul_home;", "cx->fold = true;",
              "cx->mul_q16 = (CTL == M.home) ? mul_home : mul_in;",
              "cx->mul_max_q16 = (mul_in > mul_home) ? mul_in : mul_home;", "cx->fold = false;") and
        order(full_src, "mash_pitch_ctx(&pcx);", "st_pitch_click_x(&s_stem_pitch,",
              "(void)st_pitch_tick_x(&s_stem_pitch, pnow, &pcx);", "mash_pitch_step_done(pfold);") and
        not re.search(r"\bst_pitch_(click|tick)\(&s_stem_pitch", full_src) and
        # the match, inside what the pitch leaves of the ceiling
        order(arm, "const uint32_t rate = st_pitch_ratio_q16(&s_stem_pitch);",
              "? (uint32_t)(((uint64_t)st_pitch_ceiling_q16() << 16) / rate)",
              ": st_pitch_ceiling_q16();",
              "st_mash_match(&home, &next, mash_ctl_mul_home(), ceil, &match);",
              "s_mash_home_song = home;") and
        order(mg, "const uint32_t rate = st_pitch_ratio_q16(&PIT);",
              "? (uint32_t)(((uint64_t)CEIL_Q16 << 16) / rate) : CEIL_Q16;",
              "r = st_mash_match(&home, &SONG[next_song].g, M.mul_q16[M.home], ceil, &match);") and
        # the control follows the song that is playing
        order(house, "mash_ctl_handover(home_now, home_now != s_mash_home_deck);",
              "if ((pub & ST_MASH_PUB_OVER) != 0u &&",
              "mash_ctl_handover((pub & ST_MASH_PUB_HOME) ? 0u : 1u, false);",
              "mash_ctl_handover(in_deck, true);",
              "atomic_set(&g_stem_mash_finish_req, ST_MASH_FIN_COMPLETE);") and
        once(full_src, "(s_mash.over ? ST_MASH_PUB_OVER : 0u);")
    )


def _st83_ok(sab, full_src, render_code, main_c_path):
    """The st83 wiring, main.c against tests/test_mash_gate.c. See the item's own
    text in main() for what each group of conditions says."""
    src_dir = os.path.dirname(main_c_path)
    mg = strip_c_comments(open(os.path.join(src_dir, "..", "tests", "test_mash_gate.c"),
                               errors="ignore").read())
    mash_h = strip_c_comments(open(os.path.join(src_dir, "st_mash.h"), errors="ignore").read())
    fx_c = "".join(open(os.path.join(src_dir, f), errors="ignore").read()
                   for f in ("st_fx.c", "st_fx.h", "st_fx_ctl.c", "st_fx_ctl.h"))

    def order(text, *needles):
        pos = [text.find(n) for n in needles]
        return all(p >= 0 for p in pos) and pos == sorted(pos)

    def once(text, needle):
        return text.count(needle) == 1

    main_calls = (
        "mash_block_begin(xdir, s_stem_pin_adopted);",
        "st_mash_lane_resize_rev(&s_mash, g_stem_stream, s_mash_ctl, lpc_lo, lpc_hi,",
        "st_mash_lane_converge(&s_mash, g_stem_stream, s_stem_transport,",
        "st_mash_lane_bounds(&s_mash, g_stem_stream, resident, needed,",
        "st_mash_lane_commit(&s_mash, g_stem_stream, stem_used, resident, quiet,",
        "st_mash_lane_backstop(&s_mash, g_stem_stream, s_mash_ctl, lpc_on, lpc_lo, lpc_hi,",
    )
    rig_calls = (
        "block_begin(xdir);",
        "st_mash_lane_resize_rev(&M, S, CTL, lpc_lo, lpc_hi, FRAC, PV);",
        "st_mash_lane_converge(&M, S, TRANSPORT, FRAC, PV, xdir);",
        "st_mash_lane_bounds(&M, S, resident, needed, CTL, lpc_on, lpc_lo,",
        "st_mash_lane_commit(&M, S, stem_used, resident, quiet, FRAC, PV, xdir);",
        "st_mash_lane_backstop(&M, S, CTL, lpc_on, lpc_lo, lpc_hi, FRAC, PV);",
    )
    begin = code_only_text(full_src, "static void mash_block_begin(")
    rig_begin = mg[mg.find("static void block_begin(int xdir)"):mg.find("static void end_of_song(void)")]
    engine = ("st_mash_mul_reset(", "st_mash_arm(", "st_mash_finish(", "st_mash_env_step(",
              "st_mash_switch_lane(")
    libsvc = code_only_text(full_src, "static void mash_lib_service(")
    persist = code_only_text(full_src, "static void mash_persist_service(")
    return bool(
        # the speeds
        once(sab, "if (s_mash.active || st_mash_mul_max(&s_mash) != ST_RS_ONE) {") and
        once(sab, "base_q16 = mash_base_rate(base_q16, scr_on);") and
        once(sab, "rate_q16 = st_mash_rate_of(base_q16, st_mash_mul_clock(&s_mash));") and
        # ...and "the pitch is at zero" no longer means "the cursors are at
        # unity": the reset that follows it is taken only with every song at
        # its own speed, in main.c and in the gate
        re.search(r"s_stem_slow_q16 == ST_PITCH_ONE && !stem_rs_all_aligned\(\) &&\s*"
                  r"!s_mash\.active && st_mash_mul_max\(&s_mash\) == ST_RS_ONE\) \{\s*"
                  r"stem_rs_drop\(\);", sab) and
        re.search(r"&& !M\.active && st_mash_mul_max\(&M\) == ST_RS_ONE\s*#endif\s*\) \{\s*"
                  r"rs_drop\(\);", mg) and
        order(sab, "st_scr_xport_block(", "uint32_t base_q16 = rate_q16;",
              "const uint32_t seam_src = st_rs_src_for_out(ST_SEAM_FRAMES, rate_q16);") and
        # the hooks, once each, in order, between the transport's own steps
        all(once(full_src, c) for c in main_calls) and
        order(sab, "st_xport_turn(", main_calls[0], "st_xport_lap_note(",
              "st_xport_resize_rev(", main_calls[1], "st_xport_wrap_jump(", main_calls[2],
              "needed[sk] = st_stream_required_sector(", "st_xport_policy(", "st_xport_bounds(",
              main_calls[3], "stem_render_run(grp", "st_xport_commit(", main_calls[4],
              "st_xport_backstop(", main_calls[5], "if (eof_seen && !lp_on) {") and
        # ...and the gate's audio block the same
        all(once(mg, c) for c in rig_calls) and
        order(mg, "st_xport_turn(S, TRANSPORT,", rig_calls[0], "st_xport_lap_note(&LAP",
              "st_xport_resize_rev(S,", rig_calls[1], "st_xport_wrap_jump(S,", rig_calls[2],
              "needed[sk] = st_stream_required_sector(", "st_xport_policy(&POL", "st_xport_bounds(S,",
              rig_calls[3], "render_run(grp,", "st_xport_commit(S,", rig_calls[4],
              "st_xport_backstop(S,", rig_calls[5], "if (eof_seen && !lp_on) {") and
        order(begin, *engine) and order(rig_begin, *engine) and
        "pin_adopted[k] = false;" in begin and "mash_after_flip();" in begin and
        # the renderer
        all(n in render_code for n in ("st_rs_cursor_part(", "st_rs_cursor_index_m(",
                                        "st_rs_cursor_advance_m(")) and
        "const bool locked = !unity && !multi &&" in render_code and
        "const uint32_t group = (!unity && !locked && !multi)" in render_code and
        order(render_code, "st_sscr_frame(&s_sscr,", "if (xf_mask != 0u) {",
              "st_mash_xf_frame(&s_mash.xf[xs], &s_mash_xf, xs, f,",
              "st_stem_mix_frame_prepared_inline(&frame, prep, &stem_l, &stem_r);") and
        # one stem under a hand (st77): its own song's tape, let go when the
        # stem changes song, never waited for -- in main.c and in the gate
        order(sab, "if (vk < ST_PL_STEMS && g_stem_stream[vk].foreign) {",
              "v_on = st_mash_window(&s_mash, s_mash.lane_deck[vk], s_mash_ctl,",
              "v_pos = g_stem_stream[vk].song_frame;", "v_frames = g_stem_stream[vk].frames;",
              "v_secs = g_stem_stream[vk].sector_count;", "mash_window_to_clock(&v_on, &v_lo, &v_hi);",
              "st_sscr_voice_block(&s_sscr, sscr_cmd,", "st_xport_turn(",
              "st_sscr_lane_waiting(&s_sscr,", "st_sscr_rejoined(&s_sscr, sk);",
              "st_sscr_residency(&s_sscr, g_stem_stream, resident, res_set, res_pol);",
              "st_xport_settle(g_stem_stream, g_stem_mbox, res_set,",
              "st_sscr_lane_active(&s_sscr, sk) ? s_sscr.request :",
              "st_sscr_commit_begin(&s_sscr, g_stem_stream);",
              "quiet[sk] = ((st_sscr_absent(&s_sscr) >> sk) & 1u) != 0u;",
              "st_sscr_commit_end(&s_sscr, g_stem_stream);") and
        order(mg, "if (vk < NS && S[vk].foreign) {",
              "v_on = st_mash_window(&M, M.lane_deck[vk], CTL, v_on, v_lo, v_hi, &fl, &fh);",
              "v_pos = S[vk].song_frame;", "v_frames = S[vk].frames;",
              "v_secs = S[vk].sector_count;", "window_to_clock(&v_on, &v_lo, &v_hi);",
              "st_sscr_voice_block(&V, sscr_cmd,", "st_xport_turn(S, TRANSPORT,",
              "st_sscr_lane_waiting(&V,", "st_sscr_rejoined(&V, sk);",
              "st_sscr_residency(&V, S, resident, res_set, res_pol);",
              "st_xport_settle(S, MB, res_set,",
              "st_sscr_lane_active(&V, sk) ? V.request :",
              "st_sscr_commit_begin(&V, S);",
              "quiet[sk] = ((st_sscr_absent(&V) >> sk) & 1u) != 0u;",
              "st_sscr_commit_end(&V, S);") and
        order(begin, "st_mash_env_step(", "if (st_sscr_lane_active(&s_sscr, k)) {",
              "st_sscr_voice_let_go(&s_sscr, g_stem_mbox);", "s_sscr.tail_gain = 0;",
              "st_mash_switch_lane(") and
        order(rig_begin, "st_mash_env_step(", "if (st_sscr_lane_active(&V, k)) {",
              "st_sscr_voice_let_go(&V, MB);", "V.tail_gain = 0;", "st_mash_switch_lane(") and
        once(mash_h, "m->lane_res[k] = (resident[k] || quiet[k]) ? 1u : 0u;") and
        "st_sscr_frame(&V, MB, (const uint8_t *)RING, sizeof(RING[0])," in mg and
        # the filter and the rack do not know each other
        "st_fx" not in mash_h and "s_fx" not in mash_h and "mash" not in fx_c and
        not re.search(r"\b(?:g_stem_fx|s_fx_[a-z_]+)\b", begin) and
        # a loaded song is simply the song
        "st_mash_set_home(&s_mash, &home);" in code_only_text(full_src, "static bool stem_streams_init(") and
        # the streamer reads each stem's own song, and the selection is not written while playing
        once(full_src, "st_stem_mbox_publish_ready_gen(") and
        "st_stem_mbox_publish_ready_gen(&MB[k], in->first + i," in mg and
        "const uint32_t src_gen = st_stem_mbox_generation(&MB[k]);" in mg and
        "st_lib_select(&g_lib, &g_lib_io, xfer_scratch(), (uint32_t)(sel - 1), false);" in libsvc and
        ", true)" not in libsvc and "emmc_write" not in libsvc and
        order(persist, "g_playing", "atomic_set(&g_nav_hold, 1);",
              "if (atomic_get(&g_nav_quiet) != 0 && !g_playing) {", "stem_loop_pins_drop();",
              "st_lib_select(&g_lib, &g_lib_io, xfer_scratch(), g_lib.sel_pos, true);",
              "atomic_set(&g_nav_hold, 0);") and
        len(re.findall(r"st_lib_select\([^;]*true\);", full_src)) == 2
    )


def code_only_text(full_src, signature):
    """The comment-stripped body of the function whose definition starts with
    `signature`, by brace matching."""
    src = strip_c_comments(full_src)
    i = src.find(signature)
    if i < 0:
        return ""
    j = src.find("{", i)
    depth = 0
    for k in range(j, len(src)):
        if src[k] == "{":
            depth += 1
        elif src[k] == "}":
            depth -= 1
            if depth == 0:
                return src[i:k + 1]
    return ""


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    main_c_path, out_path = sys.argv[1], sys.argv[2]

    try:
        text = open(main_c_path, errors="ignore").read()
    except OSError as e:
        print(f"FATAL: could not read {main_c_path}: {e}", file=sys.stderr)
        return 1
    lines = text.splitlines()

    func_of_line = index_functions(lines)
    defined_functions = set(v for v in func_of_line.values() if v is not None)

    report: list[str] = ["# Stem Tape Player -- stored four-stem playback wiring check", ""]
    fail = False

    for func_name, required_symbols in REQUIRED_CALLS.items():
        if func_name not in defined_functions:
            report.append(f"**MISSING** `{func_name}` is not defined in {main_c_path} at all")
            fail = True
            continue
        found = calls_in_function(lines, func_of_line, func_name)
        report.append(f"### `{func_name}()`")
        for sym in required_symbols:
            if sym in found:
                report.append(f"- present: real call site to `{sym}(` inside `{func_name}()`'s own body")
            else:
                report.append(f"- **MISSING**: no call site to `{sym}(` found inside `{func_name}()`'s own body")
                fail = True
        report.append("")

    for func_name, required_strings in REQUIRED_SUBSTRINGS.items():
        if func_name not in defined_functions:
            report.append(f"**MISSING** `{func_name}` is not defined in {main_c_path} at all")
            fail = True
            continue
        body_text = substrings_in_function(lines, func_of_line, func_name)
        report.append(f"### `{func_name}()` (substring checks)")
        for s in required_strings:
            if s in body_text:
                report.append(f"- present: `{s}` found inside `{func_name}()`'s own body")
            else:
                report.append(f"- **MISSING**: `{s}` not found inside `{func_name}()`'s own body")
                fail = True
        report.append("")

    # ---- BYPASS PROOF (see CLASSIC_SYMBOLS/CLASSIC_MARKERS above) ----
    report.append("### Stem Tape bypasses the classic engine (not merely ordered around it)")

    # A. the fast path cannot even name the classic engine
    fast_body = substrings_in_function(lines, func_of_line, "stem_audio_block")
    if not fast_body:
        report.append("- **MISSING**: stem_audio_block() not found -- the Stem Tape fast path "
                       "must be its own function")
        fail = True
    else:
        leaked = [n for n in CLASSIC_SYMBOLS if re.search(r"\b" + re.escape(n) + r"\b", fast_body)]
        if leaked:
            report.append("- **MISSING/BAD**: stem_audio_block() names classic-engine state: "
                           + ", ".join("`" + n + "`" for n in leaked))
            fail = True
        else:
            report.append("- present: stem_audio_block() names none of "
                           + ", ".join("`" + n + "`" for n in CLASSIC_SYMBOLS)
                           + " -- it cannot depend on classic work it cannot refer to")

    # B. the dispatch RETURNS before the first classic statement
    disp_lines = [i for i, l in enumerate(lines, 1)
                  if func_of_line.get(i) == "looper_audio_block"]
    if not disp_lines:
        report.append("- **MISSING**: looper_audio_block() body not found")
        fail = True
    else:
        ret_line = None
        first_classic = None
        for i in disp_lines:
            stripped = lines[i - 1].strip()
            if stripped.startswith(("*", "//", "/*")):
                continue
            if ret_line is None and stripped == "return;":
                ret_line = i
            if first_classic is None and any(m in stripped for m in CLASSIC_MARKERS):
                first_classic = i
        if ret_line is None:
            report.append("- **MISSING**: looper_audio_block() has no early `return;` -- the stem "
                           "dispatch must return, not fall through into the classic engine")
            fail = True
        elif first_classic is not None and ret_line > first_classic:
            report.append(f"- **MISSING/BAD**: classic-engine work at line {first_classic} runs "
                           f"BEFORE the stem dispatch returns at line {ret_line} -- that is an "
                           "ordering, not a bypass")
            fail = True
        else:
            where = f"line {first_classic}" if first_classic else "none present"
            report.append(f"- present: the stem dispatch returns at line {ret_line}, before the "
                           f"first classic-engine statement ({where}) -- classic transport, "
                           "recording, resampling, PASS A and PASS B never execute for a "
                           "stem-rendered block")
    report.append("")

    # ---- LED OWNERSHIP PROOF (see LED_FORBIDDEN_* above) ----
    report.append("### Exactly one semantic owner of the eight LEDs")

    # A. the legacy displays must not exist in the source at all
    code_lines = []
    for i, l in enumerate(lines, 1):
        stripped = l.strip()
        if stripped.startswith(("*", "//", "/*")):
            continue          # comments may DISCUSS them; code may not use them
        code_lines.append((i, l))
    for name in LED_FORBIDDEN_ANYWHERE:
        hits = [i for i, l in code_lines if re.search(r"\b" + re.escape(name) + r"\b", l)]
        if hits:
            report.append(f"- **MISSING/BAD**: `{name}` still present in main.c at line(s) "
                           + ", ".join(str(h) for h in hits[:5])
                           + " -- every superseded LED mechanism (the legacy song-bank display, "
                             "the ad-hoc peak meter, the retired tempo boolean and its on/off/"
                             "ghost decision) must be GONE, not merely unreferenced from the "
                             "Stem Tape path")
            fail = True
        else:
            report.append(f"- present: `{name}` does not exist anywhere in main.c's code -- it "
                           "cannot drive any LED in any state")

    report.append("")
    report.append("### The loop never moves the playhead except at a boundary")
    for name in LOOP_FORBIDDEN_ANYWHERE:
        hits = [i for i, l in code_lines if re.search(r"\b" + re.escape(name) + r"\b", l)]
        if hits:
            report.append(f"- **MISSING/BAD**: `{name}` is back in main.c at line(s) "
                           + ", ".join(str(h) for h in hits[:5])
                           + " -- an entry or release SEEK has returned. Engaging or releasing "
                             "the loop may change the transport's rules but never its position; "
                             "only crossing loopEnd may move the playhead. This is the defect "
                             "that made a looped syllable restart audibly on hardware.")
            fail = True
        else:
            report.append(f"- present: `{name}` does not exist anywhere in main.c's code -- "
                          "that seek cannot happen")

    # A2. the standby chase must be gone with it
    chase_hits = [i for i, l in code_lines if "STANDBY" in l or "standby chase" in l]
    if chase_hits:
        report.append("- **MISSING/BAD**: a standby chase remains at line(s) "
                       + ", ".join(str(h) for h in chase_hits[:5])
                       + " -- it must not be able to run while a valid Stem Tape song is selected")
        fail = True
    else:
        report.append("- present: no standby chase remains in main.c's code -- the track row "
                       "cannot animate an empty-device pattern over a selected song")

    # B. led_service() must not touch pins directly
    led_body = substrings_in_function(lines, func_of_line, "led_service")
    if not led_body:
        report.append("- **MISSING**: led_service() not found")
        fail = True
    else:
        direct = [n for n in LED_FORBIDDEN_IN_LED_SERVICE if n in led_body]
        if direct:
            report.append("- **MISSING/BAD**: led_service() writes LED state directly: "
                           + ", ".join("`" + n + "`" for n in direct)
                           + " -- every pin write belongs to led_apply_frame(), rendering a frame "
                             "st_led_mvp_decide() produced")
            fail = True
        else:
            report.append("- present: led_service() writes no LED mask directly -- it gathers "
                           "state, calls st_led_mvp_decide(), and renders through "
                           "led_apply_frame() alone")
    report.append("")

    # ---- THE ESCAPE HATCH ----
    #
    # THE GATE THAT USED TO BE HERE PROTECTED THE BUG. It required the literal
    # text `if (pwr_pressed() && !g_stem_ctl_out.function_consumed) {` to
    # exist, to keep the loop latch reachable, and nobody ever wrote the
    # complementary check. st55 made shutdown unreachable through exactly that
    # construct and CI stayed green -- and would have gone red on the fix.
    # See docs/postmortems/2026-09-scratch-series.md, section 0.3.
    #
    # These three checks are that complement. They are stated as ABSENCE and
    # STRUCTURE rather than as a pinned line, because what must be true is not
    # "this text exists" but "the shutdown is not reachable-only-when a feature
    # flag is clear".
    report.append("### The escape hatch: power-off cannot be taken hostage")

    main_body = substrings_in_function(lines, func_of_line, "main")

    # E-1. The shutdown does not live inside the feature-gated FUNCTION branch.
    #      That branch opens on the pinned condition above and closes at the
    #      "just released" test; power_off() must not appear anywhere between.
    gate_open = "if (pwr_pressed() && !g_stem_ctl_out.function_consumed) {"
    gate_close = "if (press_start >= 0) {"
    if gate_open in main_body and gate_close in main_body:
        a = main_body.index(gate_open)
        b = main_body.index(gate_close, a)
        if "power_off()" in main_body[a:b]:
            report.append("- **MISSING/BAD**: power_off() is called from inside the "
                           "feature-gated FUNCTION branch. A feature flag can then "
                           "make the device impossible to switch off, which is "
                           "exactly what st55 did (postmortem 2.1)")
            fail = True
        else:
            report.append("- present: the feature-gated FUNCTION branch contains no "
                           "power_off() -- what it still guards is musical (tap tempo, "
                           "grid clear, the FN+PLAY toggle) and those MAY be consumed")
    else:
        report.append("- **MISSING**: could not locate the FUNCTION branch to check "
                       "it for a shutdown call")
        fail = True

    # E-2 / E-8. THE ESCAPE HATCH IS REACHED ON EVERY ITERATION, PROVEN BY
    #            CONTROL FLOW rather than by position relative to three
    #            named callees.
    #
    # THE PREVIOUS VERSION OF THIS CHECK WAS WRONG, and wrong in the way that
    # matters: it compared the call's index against st_ctl_service(),
    # stem_ctl_apply() and the FUNCTION branch, then printed "runs above ...
    # UNCONDITIONALLY, once per pass". It never looked for early exits. For
    # months `if (g_xfer_mode) { ...; continue; }` sat a hundred lines above
    # the call, so throughout every USB upload neither the manual hold nor the
    # idle timer ran at all -- and this gate reported the opposite.
    #
    # A checker whose success message asserts more than the checker establishes
    # is worse than no checker. So the rule is now mechanical and total:
    #
    #   between the main control loop's opening brace and the
    #   power_hold_service() call there may be NO continue, break, return or
    #   goto at any nesting depth -- no exceptions, no allowlist.
    #
    # Anything a future feature adds above the hatch therefore fails the build,
    # whatever shape it takes.
    code = strip_c_comments(text)
    clines = code.split("\n")
    svc_i = None
    for i, ln in enumerate(clines):
        if "power_hold_service(st_ladder_mask" in ln:
            svc_i = i
            break

    # THE ENCLOSING LOOP, FOUND BY BRACE DEPTH, not by picking the nearest
    # `while (1)` textually above. main() contains several loops -- the
    # charge-standby gate has its own, with its own legitimate `break` on the
    # wake transition -- and scanning the wrong one produced a false failure
    # the first time this gate was written. Walk backwards from the call until
    # the brace depth rises above the call's own level and the line opens a
    # loop: that is the loop the call actually lives in.
    loop_i = None
    if svc_i is not None:
        depth = 0
        for i in range(svc_i - 1, -1, -1):
            depth += clines[i].count("}") - clines[i].count("{")
            if depth < 0:
                s = clines[i].strip()
                if s.endswith("{") and re.match(r"^(while\s*\(\s*1\s*\)|for\s*\(\s*;\s*;\s*\))", s):
                    loop_i = i
                    break
                depth = 0   # some other enclosing block; keep going outward

    if loop_i is None or svc_i is None or svc_i <= loop_i:
        report.append("- **MISSING/BAD**: could not locate the main control loop and "
                       "its power_hold_service() call. This gate fails closed: if the "
                       "structure it proves cannot be found, it is not proven")
        fail = True
    else:
        offenders = []
        for i in range(loop_i + 1, svc_i):
            for kw in ("continue", "break", "return", "goto"):
                if re.search(r"\b" + kw + r"\b\s*[;a-zA-Z_]", clines[i]):
                    offenders.append((i + 1, kw, clines[i].strip()[:60]))
        if offenders:
            report.append("- **MISSING/BAD**: " + str(len(offenders)) + " early exit(s) "
                           "can skip power_hold_service(). A feature branch that "
                           "`continue`s above the escape hatch is exactly the st55 "
                           "failure. Offenders:")
            for ln, kw, txt_ in offenders:
                report.append("    - line " + str(ln) + ": `" + kw + "` -- " + txt_)
            fail = True
        else:
            report.append("- present: between the control loop's opening brace (line " +
                           str(loop_i + 1) + ") and power_hold_service() (line " +
                           str(svc_i + 1) + ") there is NO continue, break, return or "
                           "goto at any depth. The hatch is reached on every iteration "
                           "that executes application code -- proven by control flow, "
                           "not by ordering against named callees")

        # And it must still precede every dispatcher, which the old check did
        # get right and which remains necessary but not sufficient.
        after = "\n".join(clines[svc_i:])
        before = "\n".join(clines[loop_i:svc_i])
        for later in ("st_ctl_pass_route(&stem_pass", "stem_ctl_apply()"):
            if later in before:
                report.append("- **MISSING/BAD**: `" + later + "` runs BEFORE the "
                               "escape hatch")
                fail = True
        if "g_xfer_mode" in before:
            report.append("- **MISSING/BAD**: the transfer branch is above the escape "
                           "hatch again")
            fail = True

    # E-3. NOTHING FEATURE-SHAPED REACHES IT. The decision function takes two
    #      physical facts and a clock; if a g_stem_ctl_out field ever appears
    #      in the service or in its call, the type separation has been undone.
    svc_body = substrings_in_function(lines, func_of_line, "power_hold_service")
    if not svc_body:
        report.append("- **MISSING**: power_hold_service() is not defined")
        fail = True
    elif ("g_stem_ctl_out" in svc_body or "function_consumed" in svc_body or
          "combo_seen" in svc_body):
        report.append("- **MISSING/BAD**: power_hold_service() reads dispatcher state. "
                       "Musical consumption and safety suppression must stay different "
                       "things (postmortem P2/P5)")
        fail = True
    else:
        report.append("- present: power_hold_service() reads no dispatcher state -- "
                       "only pwr_pressed(), debounced ladder facts, the transport "
                       "fact and the clock")
    # E-4. RELEASE-TO-REARM IS UNFAKEABLE, asserted in the module's own source.
    #
    #      The rule is that ONE uninterrupted FUNCTION press causes at most one
    #      power transition, and the way that is enforced is that shutdown is
    #      armed by exactly one thing: st_pwr_service() observing FUNCTION
    #      physically up. If a second `off_armed = true` ever appears -- in an
    #      initialiser, a helper, a recovery path -- the guard becomes
    #      grantable by software and the press that woke the device could
    #      switch it off again. So the count is pinned at one, and its
    #      position is pinned inside the `!in->fn_down` branch.
    mod_path = str(Path(main_c_path).with_name("st_pwr_hold.c"))
    try:
        with open(mod_path, "r", encoding="utf-8") as fh:
            mod_src = fh.read()
    except OSError:
        report.append("- **MISSING**: st_pwr_hold.c not readable beside main.c")
        mod_src = ""
        fail = True
    if mod_src:
        # Comments must not satisfy or break these checks -- the scratch
        # series shipped an extractor that matched its own explanation.
        mod_code = re.sub(r"/\*.*?\*/", "", mod_src, flags=re.S)
        mod_code = re.sub(r"//[^\n]*", "", mod_code)
    mod_idle_code = ""
    try:
        with open(str(Path(main_c_path).with_name("st_pwr_idle.c")), "r",
                  encoding="utf-8") as fh:
            mod_idle_code = re.sub(r"//[^\n]*", "",
                                    re.sub(r"/\*.*?\*/", "", fh.read(), flags=re.S))
    except OSError:
        report.append("- **MISSING**: st_pwr_idle.c not readable beside main.c")
        fail = True
        arms = [m.start() for m in re.finditer(r"off_armed\s*=\s*true", mod_code)]
        guard = mod_code.find("if (!in->fn_down) {")
        if len(arms) != 1:
            report.append("- **MISSING/BAD**: st_pwr_hold.c assigns `off_armed = true` "
                           + str(len(arms)) + " times. Exactly one is allowed: a "
                           "physical FUNCTION release. Any other grant lets software "
                           "fake the release and hand one press two power transitions")
            fail = True
        elif guard < 0 or not (guard < arms[0] < guard + 120):
            report.append("- **MISSING/BAD**: the single `off_armed = true` is not "
                           "inside the `if (!in->fn_down)` branch -- shutdown would be "
                           "armed by something other than a physical release")
            fail = True
        else:
            report.append("- present: shutdown is armed in exactly ONE place, inside "
                           "`if (!in->fn_down)` -- no initialiser, reset, feature flag "
                           "or dispatcher state can fake a FUNCTION release")

        # And the transition must disarm. Without this a tap before the wake
        # leaves an arm standing and the waking press can power off (A11).
        if "p->off_armed = false;" not in mod_code.split("out->on_due  = true;")[0][-200:]:
            report.append("- **MISSING/BAD**: the OFF->ON transition does not disarm "
                           "shutdown -- an earlier tap's arm would survive into the "
                           "press that woke the device")
            fail = True
        else:
            report.append("- present: the OFF->ON transition disarms shutdown, so the "
                           "waking press owes its own release regardless of what "
                           "preceded it")

    # E-5. TRANSPORT FEEDS IDLE AND NOTHING ELSE.
    #
    #      g_playing IS now read in power_hold_service() -- it is the transport
    #      fact the idle timer needs, so forbidding it outright (as this gate
    #      used to) is the wrong line. The right line is that transport must
    #      never reach the MANUAL escape hatch: playback able to suppress,
    #      extend or fake the 5.000 s FUNCTION hold would be the st55 failure
    #      in new clothes. st_pwr_in_t has no transport field, and st_pwr_hold.c
    #      must not mention the transport at all.
    if mod_src:
        bad = [w for w in ("g_playing", "transport", "inertia", "st_stream")
               if w in mod_code]
        if bad:
            report.append("- **MISSING/BAD**: st_pwr_hold.c mentions " +
                           ", ".join(bad) + ". The manual FUNCTION escape hatch must "
                           "be blind to the transport")
            fail = True
        else:
            report.append("- present: st_pwr_hold.c never mentions the transport -- "
                           "the manual 5.000 s hold is structurally blind to playback, "
                           "and st_pwr_in_t has no field through which it could be told")

    # E-6. THE TRANSPORT DEFINITION IS THE REEL, PINNED.
    #
    #      "the audio callback exists" and "the streamer thread is alive" are
    #      both true forever and would disable the idle shutdown entirely. The
    #      semantic test is whether the reel is TURNING, which every playback
    #      mode drives -- normal, loop, reverse, slow, pitch, FX over playback,
    #      and every future scratch or scrub. st_inertia_moving() is what keeps
    #      the audible spin-down after a STOP counted as playback rather than
    #      starting the idle clock several hundred ms early.
    if "st_inertia_moving(&s_stem_inertia)" in svc_body and "g_playing" in svc_body:
        report.append("- present: transport_active is `g_playing || "
                       "st_inertia_moving()` -- the reel turning, including the "
                       "audible spin-down after a STOP")
    else:
        report.append("- **MISSING/BAD**: power_hold_service() does not derive "
                       "transport_active from BOTH g_playing and "
                       "st_inertia_moving(&s_stem_inertia). A definition based on a "
                       "running callback or thread is true forever and disables the "
                       "idle shutdown; one based on g_playing alone starts the idle "
                       "clock during the audible spin-down")
        fail = True

    # E-7. IDLE NEVER READS THE MANUAL GUARD.
    #
    #      If the idle route consulted off_armed, a wake press held down would
    #      leave the device unable to switch itself off by EITHER route -- the
    #      release-to-rearm guard would have silently disabled the backstop.
    if mod_idle_code:
        seg = (mod_idle_code.split("out->idle_off_due")[1][:200]
               if "out->idle_off_due" in mod_idle_code else "off_armed")
        if "off_armed" in seg or "function_consumed" in mod_idle_code:
            report.append("- **MISSING/BAD**: the idle verdict reads the manual path's "
                           "arming guard or a consumption flag. The two shutdown routes "
                           "must be independently qualified")
            fail = True
        else:
            report.append("- present: the idle verdict reads device_on and its own "
                           "clock -- never off_armed, never a feature flag")
    report.append("")

    # ---- STEM TAPE TRACK-BUTTON PROOF ----
    report.append("### Stem Tape Track button: immediate solo, never a mute")

    scan_body = substrings_in_function(lines, func_of_line, "main")

    # A. tap-to-mute must be unreachable with a stem song selected. The mute
    #    toggle still exists for the classic engine, so its ABSENCE cannot be
    #    required; what must be true is that it sits behind a stem-mode guard.
    if "trk[ti].muted = !trk[ti].muted;" not in scan_body:
        report.append("- present: no tap-to-mute toggle exists at all")
    else:
        idx = scan_body.index("trk[ti].muted = !trk[ti].muted;")
        guard = "atomic_get(&g_stem_song_selected) != 0"
        window = scan_body[max(0, idx - 1600):idx]
        if guard in window:
            report.append("- present: the tap-to-mute toggle is guarded by `" + guard +
                           "` -- a Track tap cannot mutate mute while a Stem Tape song "
                           "is selected")
        else:
            report.append("- **MISSING/BAD**: the tap-to-mute toggle is NOT behind a "
                           "stem-mode guard -- a tap could still latch mute")
            fail = True

    # B. Solo must come from the buttons being DOWN, not from a threshold, and
    #    it must come from the DISPATCHER'S PUBLISHED MASK rather than a
    #    single committed button identity. decode_tracks() names exactly one
    #    button and has no way to express "two pressed", so requiring the mask
    #    here is what keeps multi-stem solo from silently regressing to
    #    one-stem-at-a-time -- and requiring the `if (!stem_ctl)` fence is
    #    what keeps the inherited 700 ms hold path from running alongside it.
    apply_body = substrings_in_function(lines, func_of_line, "stem_ctl_apply")
    if ("trk[k].solo = ((o->track_mask >> k) & 1u) ? 1u : 0u;" in apply_body and
            "if (!stem_ctl) {" in scan_body):
        report.append("- present: in stem mode `trk[k].solo` is assigned from bit k of "
                       "the dispatcher's published Track mask -- solo begins on "
                       "button-down and ends on release, with no TRACK_HOLD_SOLO_MS "
                       "threshold in the path, several stems can be held at once, and "
                       "the inherited hold-to-solo path is fenced off behind "
                       "`if (!stem_ctl)`")
    else:
        report.append("- **MISSING**: stem-mode solo is not driven directly from the "
                       "chord mask's button-down bits -- either the 700 ms hold threshold "
                       "still gates it, or it regressed to a single committed button")
        fail = True

    # B2. The mask the LEDs show must be rebuilt from what the MIXER got.
    if "in.solo_mask |= (uint8_t)(1u << i)" in led_body and "trk[i].solo" in led_body:
        report.append("- present: `led_service()` builds its solo mask from `trk[].solo` "
                       "-- the value that actually reached the channel strip, so what is "
                       "lit cannot drift from what is heard")
    else:
        report.append("- **MISSING**: the LED solo mask is not rebuilt from `trk[].solo` "
                       "-- lights and mixer could disagree")
        fail = True

    # C. selecting a song must clear inherited mute state.
    if "trk[mi].muted = 0u;" in "\n".join(l for _, l in code_lines):
        report.append("- present: song selection clears any inherited `trk[].muted`, so a "
                       "mute latched by earlier firmware cannot survive into Stem Tape")
    else:
        report.append("- **MISSING**: song selection does not clear inherited "
                       "`trk[].muted` -- a stem could stay silent with no gesture to recover it")
        fail = True
    report.append("")

    # ==================================================================
    # F. THE END OF THE SONG, AND THE LOOP IT MUST NOT BE CONFUSED WITH
    # ==================================================================
    #
    # tests/test_song_end_gate.c proves the BEHAVIOUR against a model of this
    # wiring, and its own doc comment says plainly that a model can agree with
    # a main.c that has drifted from it. These two checks read the production
    # file, and they exist because the failure mode here is not a wrong
    # algorithm -- it is somebody deciding that `loop_enabled` is "the loop
    # flag" and turning it back on, or deleting the one handler that stops the
    # transport, and both of those are textual.
    report.append("## F. The end of the song is a transport event")
    report.append("")

    src = "\n".join(l for _, l in code_lines)

    # F-1. The whole-song wrap is OFF at every st_stream_init() call site.
    #      Counted rather than pattern-matched on one line: three call sites
    #      exist and a change that flipped only one would be exactly the
    #      "three of four" defect this file is full of.
    # BOTH spellings. The two real PLAYBACK sites call the four-head wrapper
    # stem_streams_init(); only the validation object calls st_stream_init()
    # directly. A first draft of this check matched the direct name alone and
    # cheerfully reported "all 1 call site(s)" while asserting nothing about
    # either stream the device actually plays.
    inits = re.findall(
        r"\b(?:stem_streams_init|st_stream_init)\s*\((?:[^;]*?)loop_enabled=\*/\s*(true|false)",
        text, flags=re.S)
    if len(inits) >= 3 and all(v == "false" for v in inits):
        report.append(f"- present: all {len(inits)} `st_stream_init()`/"
                       f"`stem_streams_init()` call site(s) pass "
                       f"`loop_enabled = false`. The whole-song wrap -- which silently "
                       f"restarted a finished song with nobody pressing PLAY -- cannot "
                       f"be produced")
    else:
        report.append(f"- **MISSING/BAD**: st_stream_init() call sites pass "
                       f"{inits or '<none found>'}. `loop_enabled = true` is the "
                       f"unsolicited-restart defect; it is NOT the Stem Tape loop, which "
                       f"lives in st_loop.c and wraps by seeking inside its own window")
        fail = True

    # F-2. The handler exists, is reached from the advance loop, and the
    #      control thread finishes the stop. Each of the four is separately
    #      load-bearing, so each is separately asserted.
    for needle, why in (
        ("const bool eof_seen =",
         "the end-of-song tick is observed at all (st67: st_xport_commit() "
         "returns it)"),
        ("stem_streams_end_of_song();",
         "the shared four-head park is applied"),
        ("if (eof_seen && !lp_on) {",
         "it is applied once per block, and a latched loop is exempt so the "
         "real loop feature keeps its own boundary"),
        ("stem_streams_rewind_to_start();",
         "a PLAY after the end of the song rewinds all four heads together"),
    ):
        if needle in src:
            report.append(f"- present: `{needle}` -- {why}")
        else:
            report.append(f"- **MISSING**: `{needle}` is gone. Without it, {why} "
                           f"no longer happens")
            fail = True

    # F-3. THE SEPARATION ITSELF. The user-facing loop engine must not read the
    #      whole-song wrap flag. This is what makes "turning that flag off
    #      cannot reach loop entry, wrap or release" a checkable statement
    #      rather than an assurance.
    for name in ("st_loop.c", "st_loop.h"):
        p = Path(main_c_path).with_name(name)
        try:
            body = open(str(p), errors="ignore").read()
        except OSError:
            report.append(f"- **MISSING**: could not read {name}. Fails closed")
            fail = True
            continue
        if "loop_enabled" in body:
            report.append(f"- **BAD**: {name} mentions `loop_enabled`. The Stem Tape loop "
                           f"and the streaming module's whole-song wrap are different "
                           f"mechanisms; coupling them is how a change to one silently "
                           f"becomes a change to the other")
            fail = True
        else:
            report.append(f"- present: {name} never mentions `loop_enabled` -- the user "
                           f"loop is independent of the whole-song wrap")
    report.append("")

    # ==================================================================
    # G. REVERSE IS A TEMPORARY DEPARTURE FROM THE SHARED TIMELINE
    # ==================================================================
    #
    # tests/test_reverse_resync_gate.c proves the BEHAVIOUR against a model of
    # this wiring, and its own doc comment says a model can agree with a main.c
    # that has drifted from it. These checks read the production file, and they
    # exist because the load-bearing property here is an ORDERING -- the kind of
    # thing that survives a careless edit looking perfectly reasonable.
    report.append("## G. Reverse release rejoins the shared timeline")
    report.append("")

    rev_body = substrings_in_function(lines, func_of_line, "stem_audio_block")

    # G-1. The master is captured from the transport head, and the capture
    #      textually PRECEDES the transport search. That order is the entire
    #      correctness argument: the search picks the lowest-index forward head
    #      with no idea which head was just displaced, so a capture below it
    #      would read the released head's own displaced position.
    cap = "const uint32_t master =\n\t\t\t\t\tg_stem_stream[s_stem_transport].song_frame;"
    search = "if (!g_stem_stream[j].reverse) {\n\t\t\t\t\t\ts_stem_transport = (uint8_t)j;"
    if cap in src and search in src and src.index(cap) < src.index(search):
        report.append("- present: the rejoin target is "
                       "`g_stem_stream[s_stem_transport].song_frame`, captured "
                       "BEFORE the transport search reassigns s_stem_transport. "
                       "That ordering is the whole fix: the search selects the "
                       "lowest-index FORWARD head and cannot know which head was "
                       "just displaced, so a capture below it reads the released "
                       "head's own excursion position")
    elif cap not in src:
        report.append("- **MISSING**: the master capture "
                       "`const uint32_t master = "
                       "g_stem_stream[s_stem_transport].song_frame;` is gone. "
                       "Reverse release has no shared timeline to rejoin")
        fail = True
    elif search not in src:
        report.append("- **MISSING**: the transport search is gone; the song "
                       "clock could be left pointing at a backward head")
        fail = True
    else:
        report.append("- **BAD**: the master is captured AFTER the transport "
                       "search. When the head leaving reverse has a lower index "
                       "than the transport -- stem 0, or a switch away from it "
                       "-- `master` becomes that head's own displaced position "
                       "and the rejoin is a no-op")
        fail = True

    # G-2. The rejoin exists and is a seek to that captured value.
    # Whitespace-tolerant: the call is wrapped across lines at this indent
    # depth and an exact-text anchor would fail on a reflow rather than on a
    # real change, which is the kind of brittle check that gets deleted.
    if re.search(r"st_stream_seek\s*\(\s*&g_stem_stream\[j\]\s*,\s*master\s*\)",
                 src):
        report.append("- present: a head leaving reverse is seeked to `master` "
                       "-- st_stream_seek() also invalidates that head's "
                       "residency, which is what makes stale audio from the old "
                       "position structurally impossible")
    else:
        report.append("- **MISSING**: nothing seeks a head leaving reverse to "
                       "`master`. The stem stays displaced by its excursion, "
                       "which is the pre-2B behaviour")
        fail = True

    # G-3. BOTH ways out of reverse. The Pass-1 predicate must select every
    #      head that is reversed and not wanted reversed -- an explicit release
    #      AND the implicit release of the outgoing head on a switch. A
    #      predicate written against `k` alone would silently cover only one.
    if "if (want || !g_stem_stream[j].reverse) {" in src:
        report.append("- present: the rejoin pass selects every head that is "
                       "reversed and not wanted reversed, so an explicit release "
                       "and the implicit release of the outgoing head on a "
                       "switch are the same event")
    else:
        report.append("- **MISSING/BAD**: the rejoin pass no longer selects by "
                       "\"reversed and not wanted reversed\". Switching reverse "
                       "straight to another stem would leave the outgoing lane "
                       "displaced for the rest of the song")
        fail = True

    # G-4. ONLY the outgoing head's carried state. stem_rs_drop() clears all
    #      four; using it here would quantise three stems that did not move.
    if "stem_rs_drop" in rev_body:
        # It is legitimate elsewhere in the function (the reload path, the
        # end-of-song park); what must not happen is it landing in the reverse
        # consume. Locate the block and check that span only.
        # ANCHORED ON CODE, NOT ON A COMMENT. `src` here is the
        # comment-stripped join, so a comment banner as the span's start marker
        # silently never matches and the check passes for free -- which is
        # exactly what the first draft of this did, and its mutation survived.
        # The CONSUME, not the clear. stem_streams_init() also contains a bare
        # `atomic_set(&g_stem_reverse_req, 0)` ~1700 lines earlier, and
        # anchoring on that swallowed the whole file into the span -- the check
        # then failed on legitimate stem_rs_drop() calls that are nowhere near
        # the reverse block. The assignment form appears exactly once.
        marker = "req = atomic_set(&g_stem_reverse_req, 0)"
        start = src.find(marker)
        end = src.find("while (f < BLK_FRAMES)", start if start >= 0 else 0)
        if start < 0 or src.count(marker) != 1 or end <= start:
            report.append("- **MISSING**: could not uniquely locate the "
                           "reverse-consume block (`req = "
                           "atomic_set(&g_stem_reverse_req, 0)` followed by the "
                           "run loop). Fails closed")
            fail = True
            span = ""
        else:
            span = src[start:end]
        if "stem_rs_drop" in span:
            report.append("- **BAD**: `stem_rs_drop()` appears inside the "
                           "reverse-consume block. It clears all four carried "
                           "cursors; the three stems that did not move must keep "
                           "theirs, or their fractional position is quantised at "
                           "any non-unity rate")
            fail = True
        else:
            report.append("- present: `stem_rs_drop()` is not used in the "
                           "reverse-consume block -- only the per-stem "
                           "`s_rs_prev_valid[j]`/`s_stem_rate_frac[j]` form, so "
                           "the three stems that did not move are untouched")
    else:
        report.append("- present: `stem_rs_drop()` is not used in the "
                       "reverse-consume block")
    report.append("")

    # ==================================================================
    # H. A HEAD PARKED AT THE FRONT OF THE SONG IS BORING
    # ==================================================================
    #
    # tests/test_reverse_start_gate.c proves the behaviour against a model. These
    # two read the production file, because what went wrong on hardware was a
    # MISSING CONDITION -- and a missing condition is exactly what a model can
    # be written around without noticing.
    report.append("## H. A reversed head parked at frame 0 consumes nothing")
    report.append("")

    # H-1. Residency is the one place a parked head is excluded, and all three
    #      of its consumers (the source bound, the silent-group choice, the
    #      underrun accounting) depend on it.
    if re.search(r"resident\[sk\]\s*=\s*\(g_stem_stream\[sk\]\.ready_sector\s*==\s*needed\[sk\]\)"
                 r"\s*&&\s*\n?\s*\(g_stem_stream\[sk\]\.state\s*!=\s*ST_STREAM_START_OF_SONG\)",
                 src):
        report.append("- present: a head in `ST_STREAM_START_OF_SONG` is not counted "
                       "resident. It is terminal for source consumption, so it bounds "
                       "no run (`fis = 0` would give `rk = 1` and pin the block to "
                       "ONE frame), renders the all-zero group instead of frame 0 "
                       "over and over, and is not charged an underrun for a read it "
                       "never made")
    else:
        report.append("- **MISSING/BAD**: `resident[sk]` no longer excludes "
                       "`ST_STREAM_START_OF_SONG`. A reversed head parked at frame 0 "
                       "then pins the source run to one frame -- 256 run-loop passes "
                       "per block instead of one or two -- which starves the streamer "
                       "under the priority-0 audio thread, freezes the transport "
                       "through the co-location guard, and stops MAIN decoding a PLAY "
                       "tap or a reverse double-tap. Observed on hardware")
        fail = True

    # H-2. (st67) The underrun decision is st_transport.h's policy, by ROLE.
    #      The positional co-location guard this item used to pin is gone:
    #      it could not tell "the same frame because we are synchronised" from
    #      "the same frame by accident", and after one frame of skew it
    #      stopped protecting the stem that had skewed.
    if ("st_xport_policy(" in fast_body and
            not re.search(r"\.song_frame\s*==\s*tr->song_frame", fast_body)):
        report.append("- present: the underrun decision is `st_xport_policy()` -- "
                       "by role (forward = ordinary, reversed = independent), not "
                       "by position. A parked reversed head is independent by "
                       "definition and can neither stall the mix nor be stalled "
                       "by it")
    else:
        report.append("- **MISSING/BAD**: `stem_audio_block()` does not decide "
                       "underruns through `st_xport_policy()`, or still carries a "
                       "positional `song_frame == tr->song_frame` guard. A stem "
                       "one frame off the master would then starve alone")
        fail = True
    report.append("")

    # -- I. The resampler cursors live in st_rs_cursor.h, and main.c CALLS
    #       them, in order -----------------------------------------------
    #
    # The host gate (test_rs_cursor_gate.c) proves the EXTRACTED code is
    # sample-identical to the code it replaced. It cannot prove main.c uses it:
    # a main.c that kept its own private copy, or that called the helpers in
    # the wrong order, would leave that gate perfectly green. This section is
    # the other half, and it reads the production file.
    report.append("## I. The four resampler cursors are the shared implementation")
    report.append("")

    # I-1. All five helpers are called, and in the one order the contract
    #      allows: index -> fetch -> prime -> (the caller's blend) -> advance,
    #      then finish once per run.
    order = ["st_rs_cursor_index", "st_rs_cursor_fetch", "st_rs_cursor_prime",
             "st_rs_cursor_advance", "st_rs_cursor_finish"]
    pos = [src.find(name + "(") for name in order]
    # st84: the two-cursor walk (st_rs_cursor_pair_*) sits in a branch of its
    # own AHEAD of this one and primes with the same helper, so the prime
    # that belongs to THIS contract is the first one after its index call.
    # The pair's own order is pinned by the st84 item of section O.
    if pos[0] >= 0:
        pos[2] = src.find(order[2] + "(", pos[0])
    if all(p >= 0 for p in pos) and pos == sorted(pos):
        report.append("- present: `stem_render_run()` calls all five cursor helpers "
                       "from `st_rs_cursor.h`, in the contract order "
                       "index -> fetch -> prime -> advance -> finish. The blend sits "
                       "between prime and advance, where it reads `prev`, `nxt` and "
                       "the fraction the advance has not yet moved")
    else:
        missing = [n for n, p in zip(order, pos) if p < 0]
        if missing:
            report.append("- **MISSING/BAD**: main.c does not call " +
                           ", ".join("`%s()`" % m for m in missing) +
                           ". The variable-rate cursors would then be a private copy "
                           "in main.c that no host gate links, which is exactly the "
                           "situation the extraction exists to end")
        else:
            report.append("- **MISSING/BAD**: the cursor helpers are called OUT OF "
                           "ORDER. `advance` before the blend renders every output "
                           "frame one source frame ahead of its own fraction; "
                           "`prime` after the blend leaves the first frame after a "
                           "drop interpolating from a position the head no longer "
                           "occupies")
        fail = True

    # I-2. And main.c does NOT still carry its own copy of the walk. A stale
    #      duplicate left behind is how the extracted module and the shipping
    #      code drift apart while every gate stays green.
    if re.search(r"while\s*\(\s*frac\[sp\]\s*>=\s*ST_RS_ONE\s*\)", src) or \
       re.search(r"st_pl_decode_stem_inline\s*\(\s*grp\[sp\]", src):
        report.append("- **MISSING/BAD**: main.c still contains its own cursor walk "
                       "(`while (frac[sp] >= ST_RS_ONE)` or a per-stem "
                       "`st_pl_decode_stem_inline(grp[sp], ...)`). Two copies of the "
                       "resampler cursor is the drift the extraction exists to "
                       "prevent: the host gate would keep proving the header correct "
                       "while the shipped audio came from the copy")
        fail = True
    else:
        report.append("- present: main.c retains NO second copy of the cursor walk. "
                       "The header is the only implementation, so the host gate's "
                       "sample-for-sample proof is a proof about the shipping audio")
    # I-3. The shared-lane predicate is COMPUTED IN main.c AND PASSED TO ALL
    #      FIVE helpers. A `locked` that is never computed, or computed and
    #      passed to only some of them, leaves the host gates perfectly green:
    #      they call the helpers themselves and would never notice.
    lock_call = re.search(r"const\s+bool\s+locked\s*=", src)
    if lock_call and re.search(r"st_rs_cursor_locked\s*\(", src):
        report.append("- present: `stem_render_run()` computes the shared-lane "
                       "predicate with `st_rs_cursor_locked()`, once per run")
    else:
        report.append("- **MISSING/BAD**: main.c does not compute `locked` from "
                       "`st_rs_cursor_locked()`. The shared-lane path would then "
                       "be unreachable dead code, or -- worse -- reached from "
                       "some other, weaker condition")
        fail = True

    unpassed = [n for n in ("st_rs_cursor_index", "st_rs_cursor_fetch",
                            "st_rs_cursor_prime", "st_rs_cursor_advance",
                            "st_rs_cursor_finish")
                if not re.search(re.escape(n) + r"\([^;]*\blocked\b[^;]*\);", src,
                                  re.S)]
    if not unpassed:
        report.append("- present: all five cursor helpers are passed `locked`. "
                       "Sharing the index but not the walk, or the walk but not "
                       "the writeback, would publish a cursor that disagrees "
                       "with the fraction it was computed from")
    else:
        report.append("- **MISSING/BAD**: " +
                       ", ".join("`%s()`" % m for m in unpassed) +
                       " is not passed `locked`. A partially shared cursor is "
                       "worse than an unshared one: the halves disagree, and no "
                       "host gate can see it because they pass the flag "
                       "themselves")
        fail = True

    # And the predicate must be the STRONG one. main.c's own `together` checks
    # direction and position only; three more conditions are what make sharing
    # safe, and they live in the header's predicate rather than here -- so what
    # this check can assert is that main.c does not substitute `together`.
    if re.search(r"const\s+bool\s+locked\s*=[^;]*\btogether\b", src, re.S):
        report.append("- **MISSING/BAD**: `locked` is derived from `together`. "
                       "`together` does not look at the carried fraction, the "
                       "run bound or the interpolator validity -- all three can "
                       "differ with `together` true, and the reverse-release "
                       "path (st63) produces exactly that state")
        fail = True
    else:
        report.append("- present: `locked` is not derived from `together`. The "
                       "five conditions are the header's, and its own gate "
                       "(L-1..L-4) proves each one load-bearing")
    report.append("")

    # -- J. The authoritative loop wrap selects heads by EXPLICIT STATE ----
    #
    # The host gate models the loop block; it cannot see which rule main.c
    # actually uses. This section can, and it is the half that would have
    # caught the original defect: a POSITION standing in for an INTENT.
    report.append("## J. The transport is the shared one (st_transport.h)")
    report.append("")

    # tests/test_transport_gate.c links st_transport.h and transcribes the
    # ORDER in which stem_audio_block() calls it. This section is what keeps
    # that transcription honest: if main.c stops making these calls, in this
    # order, or grows a private way of moving a head, the gate is no longer a
    # statement about the firmware and this fails.
    def code_only(body: str) -> str:
        """substrings_in_function() has already dropped the `*`-led lines of
        each block comment, which leaves the opening `/*` lines behind with
        no terminator -- so strip_c_comments() would eat code up to the next
        `*/`. Drop those opener lines and any one-line trailing comment."""
        out = []
        for ln in body.splitlines():
            if ln.strip().startswith("/*"):
                continue
            out.append(re.sub(r"/\*.*?\*/", "", ln))
        return "\n".join(out)

    blk_code = code_only(fast_body)

    # J-1. Every transport decision is made by the shared module, in order.
    # st72: the hand's velocity is decided FIRST (st_scr_xport_block), the
    # cursors are turned and a stale wrap dropped BEFORE the run loop
    # (st_xport_turn, st_xport_wrap_turned), and storage is asked through
    # st_xport_want_dir(). Each name is searched for AFTER the one before
    # it, because st_xport_loop_end() is now also called once above the
    # loop, as an argument of the turn.
    order = ["st_xport_wrap_abandon", "st_scr_xport_block", "st_xport_turn",
             "st_xport_wrap_turned", "st_xport_converge", "st_xport_loop_end",
             "st_xport_wrap_arm",
             "st_xport_wrap_due", "st_xport_wrap_jump", "st_xport_adopt",
             "st_xport_settle", "st_xport_want_dir", "st_xport_want",
             "st_xport_policy",
             "st_xport_bounds", "st_xport_arm_clamp", "stem_render_run",
             "st_xport_commit", "st_xport_backstop"]
    pos = []
    _at = 0
    for name in order:
        _q = blk_code.find(name + "(", _at)
        pos.append(_q)
        if _q >= 0:
            _at = _q + 1
    # ...and none of the per-run calls may ALSO appear above the run loop.
    _loop_at = blk_code.find("while (f < BLK_FRAMES)")
    _early = [n for n in ("st_xport_converge", "st_xport_wrap_arm", "st_xport_wrap_due",
                          "st_xport_adopt", "st_xport_settle", "st_xport_want",
                          "st_xport_policy", "st_xport_bounds", "st_xport_commit",
                          "st_xport_backstop")
              if 0 <= blk_code.find(n + "(") < _loop_at]
    if _loop_at < 0 or _early:
        pos = [-2] + pos[1:] if pos else [-2]
    if all(p >= 0 for p in pos) and pos == sorted(pos):
        report.append("- present: `stem_audio_block()` makes every transport "
                       "decision through `st_transport.h`, in the order the host "
                       "gate transcribes: " + " -> ".join(n.replace("st_xport_", "")
                                                          for n in order))
    else:
        missing = [n for n, q in zip(order, pos) if q < 0]
        report.append("- **MISSING/BAD**: `stem_audio_block()` " +
                       ("does not call " + ", ".join("`%s()`" % m for m in missing)
                        if missing else "calls the transport functions out of order") +
                       ". tests/test_transport_gate.c would then be testing a "
                       "sequence the firmware does not run")
        fail = True

    # J-2. And nothing in the block moves a head or touches a mailbox hold
    #      behind the module's back. Exactly ONE st_stream_seek() remains:
    #      the reverse release re-joining the master.
    n_seek = len(re.findall(r"\bst_stream_seek\(", blk_code))
    private = [name for name in ("st_stream_advance_frames", "st_stream_advance_frame",
                                 "st_stem_mbox_release", "st_stem_mbox_try_acquire")
               if re.search(r"\b" + name + r"\(", blk_code)]
    if n_seek == 1 and not private:
        report.append("- present: `stem_audio_block()` advances no head and "
                       "releases or acquires no mailbox on its own, and seeks in "
                       "exactly one place -- the reverse release re-joining the "
                       "master. Every other movement is the shared transport's")
    else:
        report.append("- **MISSING/BAD**: `stem_audio_block()` has %d "
                       "`st_stream_seek()` call(s) (want 1: the reverse rejoin)%s. "
                       "A head moved outside `st_transport.h` is a head the "
                       "invariant does not cover" %
                       (n_seek, (" and calls " + ", ".join("`%s()`" % q for q in private))
                        if private else ""))
        fail = True

    # J-3. The reverse release re-joins the master's FRACTION too.
    if re.search(r"s_stem_rate_frac\[j\]\s*=\s*s_stem_rate_frac\[s_stem_transport\]\s*;",
                 blk_code):
        report.append("- present: a stem released from reverse adopts the master's "
                       "resampler fraction, not 0 -- off unity a zeroed fraction "
                       "left it a sub-sample behind and kept the shared lane "
                       "disengaged until the next wrap")
    else:
        report.append("- **MISSING/BAD**: the reverse release does not give the "
                       "rejoining lane the master's fraction")
        fail = True

    # J-4. The unity path invalidates the interpolator history it stops
    #      maintaining.
    render_code = code_only(substrings_in_function(lines, func_of_line,
                                                   "stem_render_run"))
    if re.search(r"if\s*\(unity\)\s*\{\s*for\s*\([^)]*\)\s*\{[^}]*"
                 r"s_rs_prev_valid\[sp\]\s*=\s*false\s*;", render_code, re.S):
        report.append("- present: a run on the unity path marks `s_rs_prev` "
                       "invalid. It neither reads nor writes it, so the next "
                       "variable-rate run must prime rather than blend from a "
                       "frame that may be seconds old")
    else:
        report.append("- **MISSING/BAD**: the unity path leaves "
                       "`s_rs_prev_valid[]` set over history it does not maintain")
        fail = True

    # J-6. (st68) WHO A VOLUME-RAIL PRESS BELONGS TO. main.c's control pass
    #      must make st_vol_route.h's three decisions in the order
    #      tests/test_vol_route_gate.c transcribes, feed the FX overlay the
    #      DEBOUNCED reading (the raw one is what turned a rocker-up edge into
    #      a master-volume step down), and change master volume in exactly one
    #      place, from the route's verdict.
    main_code = code_only(substrings_in_function(lines, func_of_line, "main"))
    # st70: the pass itself is src/st_ctl_pass.h, which main.c and the gates
    # both include. The order is checked THERE, and main.c is checked for
    # calling it -- once, with the real readings, before master volume.
    pass_path = os.path.join(os.path.dirname(os.path.abspath(main_c_path)), "st_ctl_pass.h")
    try:
        pass_code = strip_c_comments(open(pass_path, errors="ignore").read())
    except OSError:
        pass_code = ""
    vr_order = ["st_vol_route_overlay_in(", "st_scr_ctl_service(", "st_fx_ctl_service(",
                "st_vol_route_loop_tap(", "st_ctl_service("]
    vr_pos = [pass_code.find(n) for n in vr_order]
    n_route = len(re.findall(r"\bst_ctl_pass_route\(&stem_pass, &pi\)", main_code))
    p_route = main_code.find("st_ctl_pass_route(")
    p_master = main_code.find("st_vol_route_master(")
    vr_ok = (all(q >= 0 for q in vr_pos) and vr_pos == sorted(vr_pos) and
             n_route == 1 and 0 <= p_route < p_master and
             re.search(r"st_vraw\s*=\s*st_ctl_pass_route\(", main_code) is not None and
             re.search(r"pi\.vraw\s*=\s*st_vraw", main_code) is not None)
    fed_deb = (re.search(r"fi\.vol_minus_down\s*=\s*chord\s*\|\|\s*\(st_vdeb\s*==\s*VOL_DOWN\)",
                         pass_code) and
               re.search(r"fi\.vol_plus_down\s*=\s*chord\s*\|\|\s*\(st_vdeb\s*==\s*VOL_UP\)",
                         pass_code) and
               re.search(r"bool\s+chord\s*=\s*\(st_vdeb\s*==\s*VOL_BOTH\)", pass_code) and
               re.search(r"st_vdeb\s*=\s*st_vol_route_overlay_in\(p->vol,\s*st_vraw,\s*loop_owns\)",
                         pass_code))
    n_master = len(re.findall(r"\bg_master_vol_q8\s*=", main_code))
    tap_ok = re.search(r"ci\.vol_tap_dir\s*=\s*\(int8_t\)tap", pass_code) is not None
    if vr_ok and fed_deb and n_master == 1 and tap_ok:
        report.append("- present: the control pass (`st_ctl_pass.h`, called once from "
                       "`main()` with the real readings) routes every Volume-rail press "
                       "through `st_vol_route.h` (overlay_in -> overlay -> loop_tap "
                       "-> dispatcher, then master in `main()`), feeds the overlay the "
                       "debounced reading, hands a loop-owned tap to the dispatcher, and "
                       "`main()` writes master volume in exactly one place")
    else:
        why = []
        if not vr_ok:
            why.append("the route calls are missing or out of order, or main() does "
                       "not call st_ctl_pass_route() exactly once before master volume")
        if not fed_deb:
            why.append("the FX overlay is not fed the debounced reading")
        if n_master != 1:
            why.append("master volume is written in %d places (want 1)" % n_master)
        if not tap_ok:
            why.append("a loop-owned tap is not handed to the dispatcher")
        report.append("- **MISSING/BAD**: volume routing: " + "; ".join(why))
        fail = True

    # J-7. (st68) A reversed stem does not take the forward stems off the
    #      shared cursor: stem_render_run() uses the grouped helpers.
    g_names = ["st_rs_cursor_group(", "st_rs_cursor_index_g(", "st_rs_cursor_fetch_g(",
               "st_rs_cursor_advance_g(", "st_rs_cursor_finish_g("]
    if all(n in render_code for n in g_names):
        report.append("- present: `stem_render_run()` shares the forward stems' "
                       "cursor while one stem is reversed (all five grouped "
                       "helpers)")
    else:
        report.append("- **MISSING/BAD**: `stem_render_run()` does not use "
                       + ", ".join("`%s)`" % n for n in g_names if n not in render_code))
        fail = True

    # J-5. The streamer claims a ring slot before the first byte goes into it,
    #      and leaves a pin region alone while the audio thread is reading it.
    str_code = code_only(substrings_in_function(lines, func_of_line,
                                                "streamer_thread"))
    p_claim = str_code.find("st_stem_mbox_producer_claim(")
    # st83: THE STEM'S OWN SONG, snapshotted with the ring generation on
    # either side of it -- not the transport's, which during a transition is
    # a different song from the one this stem is reading.
    p_read = str_code.find("stem_read_groups(src_start,")
    p_gen = str_code.find("const uint32_t src_gen = st_stem_mbox_generation(&g_stem_mbox[stem]);")
    if (0 <= p_gen < p_claim < p_read and "g_stem_loop_pin_busy[region]" in str_code and
            "const uint32_t src_start = g_stem_stream[stem].song_start_block;" in str_code and
            "const uint32_t src_secs = g_stem_stream[stem].sector_count;" in str_code and
            re.search(r"if \(st_stem_mbox_generation\(&g_stem_mbox\[stem\]\) != src_gen\) \{\s*continue;",
                      str_code) and
            re.search(r"st_stem_mbox_publish_ready_gen\(\s*&g_stem_mbox\[stem\], first \+ i,\s*"
                      r"st_stem_mbox_slot_of\(first \+ i\), src_gen\);", str_code)):
        report.append("- present: `streamer_thread()` claims the target slots "
                       "(`st_stem_mbox_producer_claim()`) BEFORE reading into "
                       "them, and does not drop or re-base a loop pin region the "
                       "audio thread is reading from")
    else:
        report.append("- **MISSING/BAD**: `streamer_thread()` reads into ring "
                       "slots that still advertise their old sector, or takes a "
                       "pin region away from under the reader")
        fail = True
    report.append("")

    # ------------------------------------------------------------------
    # K. (st69) THE FX RACK: fed by the overlay, run once per run, and
    #    handed nothing that belongs to the transport.
    #
    # tests/test_fx_compose_gate.c and tests/test_fx_wiring_gate.c link the
    # real modules and TRANSCRIBE the order main.c calls them in. This is
    # what holds those transcriptions to main.c.
    # ------------------------------------------------------------------
    report.append("## K. The FX rack (st_fx.c, st_fx_ctl.c, st_fx_insert.h)")
    report.append("")

    # K-1. The control pass tells the overlay the two things st69 needs it
    #      to know, boots its parameters, and publishes them.
    k1 = {
        "the overlay's own ladder is fed at the top of the loop":
            "st_ctl_pass_ladder(&stem_pass, st_trk_raw)" in main_code,
        "the overlay's own ladder feeds its Track mask":
            re.search(r"fi\.track_down\s*=\s*st_ladder_mask\(p->fx_ladder\)", pass_code),
        "an unreadable Track rail under PLAY is reported (track_hidden; st71: only "
        "when the ladder really cannot read it)":
            re.search(r"fi\.track_hidden\s*=\s*!st_ladder_mask_known\(p->fx_ladder\)", pass_code),
        "the loop's claim on Volume is reported (loop_owns_volume)":
            re.search(r"fi\.loop_owns_volume\s*=\s*loop_owns", pass_code) and
            re.search(r"loop_owns\s*=\s*p->co->vol_owned", pass_code),
        "the dispatcher's FUNCTION-tap verdict reaches the overlay as its latch (st70)":
            re.search(r"fi\.fn_tap_mask\s*=\s*fn_tap", pass_code) and
            re.search(r"fn_tap\s*=\s*p->co->fn_tap", pass_code),
        "the overlay's claim reaches the dispatcher as a mask":
            re.search(r"ci\.track_consumed_mask\s*=\s*p->fxo->track_consumed", pass_code),
        "a FUNCTION tap resolves on release while the overlay is open (st70)":
            re.search(r"ci\.fn_tap_resolves_on_release\s*=\s*p->fxo->fx_open", pass_code),
        "the overlay no longer reads the rocker at all (st72: FUNCTION + rocker is "
        "the tape's)":
            "rocker_up_down" not in pass_code and "fxo->rocker_consumed" not in pass_code,
        "the dispatcher's FUNCTION-hold verdict reaches the overlay as its target (st72)":
            re.search(r"fi\.fn_hold_mask\s*=\s*fn_hold", pass_code) and
            re.search(r"fn_hold\s*=\s*p->co->fn_hold", pass_code),
        "a FUNCTION press the overlay used is spent in main()'s FUNCTION branch (st70)":
            re.search(r"if\s*\(g_stem_fx_out\.function_consumed\)\s*\{\s*combo_seen\s*=\s*1;",
                      main_code) and
            0 <= main_code.find("!g_stem_ctl_out.function_consumed")
            < main_code.find("if (g_stem_fx_out.function_consumed)")
            < main_code.find("decode_tracks(fraw)"),
        "the audio thread publishes which stems are actually reversed (st70)":
            re.search(r"atomic_set\(&g_stem_reverse_pub,", open(main_c_path, errors="ignore").read()),
        "the parameters are published to the audio thread":
            re.search(r"s_fx_macro\[fxe\]\s*=\s*g_stem_fx_out\.macro\[fxe\]", main_code),
        "the overlay is reset at boot (its parameters are not all-zero)":
            "st_fx_ctl_reset(&g_stem_fx_ctl)" in main_code,
        "main() hands the pass its own eight instances":
            all(n in main_code for n in (".fx_ladder = &fx_track_ladder", ".vol       = &s_vol_route",
                                         ".fx        = &g_stem_fx_ctl", ".fxo       = &g_stem_fx_out",
                                         ".ctl       = &g_stem_ctl", ".co        = &g_stem_ctl_out",
                                         ".scr       = &g_stem_scr", ".so        = &g_stem_scr_out")),
    }
    k1_order = (0 <= pass_code.find("fi.loop_owns_volume") < pass_code.find("st_fx_ctl_service(")
                < pass_code.find("st_ctl_service(") and
                0 <= main_code.find("st_ctl_pass_route(") < main_code.find("s_fx_macro[fxe]")
                < main_code.find("stem_ctl_apply()"))
    if all(k1.values()) and k1_order:
        report.append("- present: the control pass feeds the overlay its own Track "
                       "ladder, `track_hidden`, `loop_owns_volume` and the dispatcher's "
                       "FUNCTION-tap and FUNCTION-hold verdicts; hands the dispatcher the "
                       "overlay's claim as a mask; `main()` resets the overlay at boot "
                       "and publishes the four parameters")
    else:
        why = [name for name, ok in k1.items() if not ok]
        if not k1_order:
            why.append("the inputs are not set before st_fx_ctl_service(), or the "
                       "parameters are not published after the pass")
        report.append("- **MISSING/BAD**: FX control wiring: " + "; ".join(why))
        fail = True

    # ------------------------------------------------------------------
    # L (st72). MASTER SCRATCH IS WIRED THE WAY THE GATES RUN IT -- and the
    #           way docs/postmortems/2026-09-scratch-series.md says it must be.
    #
    # tests/test_scratch_gate.c runs st_scratch.h, st_ctl_pass.h and
    # st_transport.h unchanged, on test_transport_gate.c's transcription of
    # stem_audio_block(). What it cannot see is main.c itself: whether the
    # gesture is published, whether the audio thread is given the real
    # ceiling, whether a session can reach the power hold or add an ADC
    # conversion. This section is that half.
    report.append("")
    report.append("## L. Master scratch (st_scratch.h, st72; reworked st73, st74, st75; st73 restored st76)")
    report.append("")
    full_all = open(main_c_path, errors="ignore").read()
    full_src = strip_c_comments(full_all)
    pwr_body = code_only(substrings_in_function(lines, func_of_line, "power_hold_service"))
    looper_code = code_only(substrings_in_function(lines, func_of_line, "looper_audio_block"))
    eos_code = code_only(substrings_in_function(lines, func_of_line, "stem_streams_end_of_song"))
    # st73: st_transport.h's runway functions and the mailbox peek, as text
    _src_dir = os.path.dirname(os.path.abspath(main_c_path))
    _xp = strip_c_comments(open(os.path.join(_src_dir, "st_transport.h")).read())
    _a = _xp.find("st_xport_runway_has(")
    _b = _xp.find("st_xport_gov_reset(")
    xport_runway_src = _xp[_a:_b] if 0 <= _a < _b else ""
    _mb = strip_c_comments(open(os.path.join(_src_dir, "st_stem_bufmbox.h")).read())
    _a = _mb.find("st_stem_mbox_peek(")
    peek_src = _mb[_a:_mb.find("}", _a)] if _a >= 0 else ""
    led_code = code_only(substrings_in_function(lines, func_of_line, "led_service"))
    p_pwr = main_code.find("power_hold_service(")
    p_pass = main_code.find("st_ctl_pass_route(")
    p_pub = main_code.find("st_scr_cmd(&g_stem_scr_out)")
    p_apply = main_code.find("stem_ctl_apply()")
    m_scr = re.search(r"if\s*\(g_stem_scr_out\.session\)\s*\{", main_code)
    scr_blk = ""
    if m_scr:
        # the block's own text: up to its `continue;`
        _end = main_code.find("continue;", m_scr.end())
        scr_blk = main_code[m_scr.end():_end + 9] if _end >= 0 else ""
    p_fnb = main_code.find("!g_stem_ctl_out.function_consumed")
    p_fnplay = main_code.find("st_fnplay_press(")
    p_bank = main_code.find("decode_tracks(fraw)")
    n_adc = len(re.findall(r"\bladder_read\(&adc_ladder", strip_c_comments(full_all)))
    pass_scr = (0 <= pass_code.find("st_vol_route_overlay_in(")
                < pass_code.find("st_scr_ctl_service(p->scr, &si, p->so)")
                < pass_code.find("st_fx_ctl_service("))
    L = {
        "the control pass services the gesture between the debounce and the overlay, "
        "from the pass's own two readings of the rail and the FUNCTION pin":
            pass_scr and
            re.search(r"si\.vraw\s*=\s*st_vraw", pass_code) and
            re.search(r"si\.vdeb\s*=\s*st_vdeb", pass_code) and
            re.search(r"si\.function_down\s*=\s*in->function_down", pass_code) and
            re.search(r"si\.playing\s*=\s*in->playing", pass_code),
        "a rocker reading the tape took is withheld from pitch and the chop surface "
        "-- and ONLY a rocker reading (FUNCTION + Volume is the loop's and the "
        "overlay's)":
            re.search(r"if\s*\(p->so->rocker_consumed\s*&&\s*\(st_vraw\s*==\s*VOL_TEMPO_UP\s*"
                      r"\|\|\s*st_vraw\s*==\s*VOL_TEMPO_DOWN\)\)\s*\{\s*st_vraw\s*=\s*VOL_NONE;",
                      pass_code),
        "main() publishes the gesture as one word, after the pass and before anything "
        "applies it":
            0 <= p_pass < p_pub < p_apply and
            re.search(r"atomic_set\(&g_stem_scr_cmd,\s*w\)", main_code),
        "THE POWER HOLD RUNS ABOVE THE PASS AND TAKES NOTHING FROM IT: "
        "power_hold_service() is called before st_ctl_pass_route(), its arguments "
        "and its body name no scratch state (postmortem 2.1, P1/P2)":
            0 <= p_pwr < p_pass and
            "scr" not in main_code[p_pwr:main_code.find(";", p_pwr)] and
            "scr" not in pwr_body and "g_stem_ctl_out" not in pwr_body,
        "a session spends the FUNCTION press in main()'s FUNCTION branch -- above "
        "FUNCTION + PLAY, the bank jump and the chop surface -- and that block reads "
        "no ladder, sleeps 8 ms and leaves by `continue`":
            m_scr is not None and
            0 <= p_fnb < m_scr.start() < p_fnplay < p_bank and
            "combo_seen = 1;" in scr_blk and "k_msleep(8);" in scr_blk and
            "ladder_read(" not in scr_blk and "adc_read" not in scr_blk and
            "power_off" not in scr_blk and "press_start" not in scr_blk,
        "NO ADC CONVERSION WAS ADDED: main.c still has exactly 10 ladder_read() call "
        "sites, the st71 count (postmortem 2.3, S1)":
            n_adc == 10,
        "st73: the audio thread takes the hand's velocity once per block from ONE "
        "read of the command word, the transport's own rate (where it starts from "
        "and returns to) and the storage governor's cap -- no pitch, no ceiling: "
        "the hand's speeds are st_scratch.h's own":
            len(re.findall(r"atomic_get\(&g_stem_scr_cmd\)", blk_code)) == 1 and
            re.search(r"const uint32_t scr_cmd\s*=\s*\(uint32_t\)atomic_get\(&g_stem_scr_cmd\);",
                      blk_code) and
            re.search(r"st_scr_xport_block\(&s_scr,\s*scr_cmd,\s*normal_q16,\s*scr_cap\)",
                      blk_code) and
            len(re.findall(r"\bst_scr_xport_block\(", blk_code)) == 1 and
            "st_pitch_ceiling_q16" not in blk_code,
        "st73: THE GOVERNOR IS FED ONE NUMBER FOR THE WHOLE TAPE: the runway is "
        "measured over all four streams and mailboxes with the loop pin's own "
        "lookup and the loop window, in the commanded direction (forward with no "
        "hand), BEFORE the velocity is taken; with a hand at rest it is reset; and "
        "its cap goes to st_scr_xport_block() and nowhere else":
            re.search(r"const int gov_dir\s*=\s*\(\(scr_cmd\s*&\s*ST_SCR_CMD_ON\)\s*!=\s*0u\)\s*\?\s*"
                      r"st_scr_cmd_dir\(scr_cmd\)\s*:\s*1;", blk_code) and
            re.search(r"scr_runway\s*=\s*st_xport_runway\(g_stem_stream,\s*g_stem_mbox,\s*gov_dir,"
                      r"\s*ST_STEM_GEOM\.sector_count,\s*stem_loop_pin_lookup,\s*g_on,\s*g_lo,",
                      blk_code) and
            re.search(r"scr_cap\s*=\s*st_xport_gov_cap\(&s_scr_gov,\s*scr_runway,\s*scr_edge,\s*"
                      r"gov_dir,\s*ST_PL_REFILL_GROUPS\);", blk_code) and
            0 <= blk_code.find("st_xport_runway(") < blk_code.find("st_xport_gov_cap(")
              < blk_code.find("st_scr_xport_block(") and
            len(re.findall(r"\bscr_cap\b", blk_code)) == 3 and
            re.search(r"\}\s*else\s*\{\s*st_xport_gov_reset\(&s_scr_gov\);", blk_code),
        "st76: st73'S RING AND st73'S SOUND, RESTORED: the ring is asked for in the "
        "direction the hand is taking the tape, in st73's three-sector batches, by "
        "st_xport_want() for every stem -- no scratch-only window, no read length "
        "that changes under the hand -- and nothing scales the output while a hand "
        "is on the record (no fader)":
            re.search(r"const int want_dir\s*=\s*st_xport_want_dir\(tr,\s*xdir,\s*cmd_dir,\s*"
                      r"ST_PL_REFILL_GROUPS\);", blk_code) and
            re.search(r"cmd_dir\s*=\s*\(s_scr\.target_q16\s*<\s*0\)\s*\?\s*-1\s*:\s*"
                      r"\(s_scr\.target_q16\s*>\s*0\)\s*\?\s*1\s*:\s*0;", blk_code) and
            # st83: each stem's request is bounded by ITS OWN song's length,
            # and the far side of a backward wrap is the top of ITS OWN window
            # -- which for a stem of the clock's song is lp_hi, as before.
            re.search(r"g_stem_stream\[sk\]\.sector_count,\s*ST_PL_REFILL_GROUPS,\s*"
                      r"g_stem_stream\[sk\]\.foreign\s*"
                      r"\? st_xport_want_dir\(&g_stem_stream\[sk\], xdir,\s*cmd_dir, ST_PL_REFILL_GROUPS\)\s*"
                      r": want_dir,", blk_code) and
            re.search(r"st_xport_back_req\(mash_lane_hi\(sk,\s*lpc_on,\s*lpc_lo,\s*lpc_hi,\s*lp_hi\),"
                      r"\s*ST_PL_REFILL_GROUPS\)", blk_code) and
            re.search(r"if \(!g_stem_stream\[k\]\.foreign\) \{\s*return clock_hi;", full_src) and
            re.search(r"st_stem_mbox_producer_next_run\([^;]*ST_PL_REFILL_GROUPS,", full_src) and
            all(t not in full_src for t in ("st_xport_want_scratch", "st_xport_scratch_keep",
                                            "g_stem_refill_run", "st_scr_fader_fold",
                                            "s_scr_fader_q8", "st_xport_scratch_anchor")),
        "st73: THE GOVERNOR LOOKS AND DOES NOT TOUCH: st_transport.h's runway reads "
        "the ring through st_stem_mbox_peek() only -- it acquires, releases and "
        "requests nothing -- and the peek is one load with no store":
            "st_stem_mbox_peek(" in xport_runway_src and
            "try_acquire" not in xport_runway_src and "mbox_release" not in xport_runway_src and
            "set_requested" not in xport_runway_src and "st_atomic_set" not in peek_src and
            "st_atomic_get(" in peek_src,
        "st73: the scrub is published to the lights from the COMMAND, not from the "
        "speed -- a stroke's peak is faster than the scrub":
            re.search(r"if\s*\(\(scr_cmd\s*&\s*ST_SCR_CMD_SCRUB\)\s*!=\s*0u\)\s*\{\s*"
                      r"pub\s*\|=\s*ST_SCR_PUB_SCRUB;", blk_code) and
            "rate_q16 > pitch_q16" not in blk_code,
        "st73: THE DIAGNOSTIC COUNTS EVERY LINK, PER DIRECTION: raw rail edges, "
        "debounced edges and strokes commanded on the control thread; strokes "
        "taken up, blocks at each sign, the peak at each sign and the source "
        "frames the master lane actually consumed on the audio thread; printed "
        "once, after the fact, as STSCR2":
            all(re.search(pat, full_src) for pat in (
                r"if\s*\(so->raw_fwd_edge\)\s*g_stem_scr_cdiag\.raw\[0\]\+\+",
                r"if\s*\(so->raw_back_edge\)\s*g_stem_scr_cdiag\.raw\[1\]\+\+",
                r"if\s*\(so->deb_fwd_edge\)\s*g_stem_scr_cdiag\.deb\[0\]\+\+",
                r"if\s*\(so->deb_back_edge\)\s*g_stem_scr_cdiag\.deb\[1\]\+\+",
                r"if\s*\(so->stroke_fwd\)\s*g_stem_scr_cdiag\.strokes\[0\]\+\+",
                r"if\s*\(so->stroke_back\)\s*g_stem_scr_cdiag\.strokes\[1\]\+\+")) and
            re.search(r"g_stem_scr_diag\.vblocks\[vi\]\+\+", blk_code) and
            re.search(r"g_stem_scr_diag\.vpeak_q16\[vi\]\s*=\s*rate_q16", blk_code) and
            re.search(r"g_stem_scr_diag\.strokes\[\(s_scr\.dir\s*<\s*0\)\s*\?\s*1\s*:\s*0\]\+\+",
                      blk_code) and
            re.search(r"g_stem_scr_diag\.travel\[\(xdir\s*<\s*0\)\s*\?\s*1\s*:\s*0\]\s*\+=\s*"
                      r"stem_used\[s_stem_transport\];", blk_code) and
            len(re.findall(r'printk\("STSCR2 ', full_src)) == 1 and
            "printk(" not in blk_code,
        "st73/st74/st75: THE FX ACKNOWLEDGEMENT is raised by the control pass's "
        "one-pass verdicts and by nothing else, NAMES WHAT THAT SAME PASS PUBLISHES "
        "AS THE TARGET (the master: all eight LEDs; else that stem) -- or, st75, "
        "that FX MODE WAS LEFT, which is always all eight -- is timed from the "
        "pass's own clock reading, and is drawn by led_service() from elapsed "
        "time -- no sleep, no ADC read, nothing on the audio thread":
            len(re.findall(r"s_fx_ack_live\s*=\s*true;", full_src)) == 1 and
            re.search(r"if\s*\(g_stem_fx_out\.target_ack\s*\|\|\s*g_stem_fx_out\.exit_ack\)\s*\{\s*"
                      r"s_fx_ack_all\s*=\s*g_stem_fx_out\.exit_ack\s*\|\|\s*"
                      r"g_stem_fx_out\.scope\s*==\s*ST_FX_SCOPE_GLOBAL;\s*s_fx_ack_stem\s*=\s*"
                      r"g_stem_fx_out\.target_stem;\s*s_fx_ack_ms0\s*=\s*pi\.now_ms;\s*"
                      r"s_fx_ack_live\s*=\s*true;", main_code) and
            re.search(r"if\s*\(el\s*<\s*ST_LED_ACK_TOTAL_MS\)\s*\{\s*in\.fx_ack_on\s*=\s*true;\s*"
                      r"in\.fx_ack_all\s*=\s*s_fx_ack_all;\s*in\.fx_ack_stem\s*=\s*s_fx_ack_stem;",
                      led_code) and
            len(re.findall(r"s_fx_ack_all\s*=", full_src)) == 1 and
            "s_fx_ack" not in blk_code and "k_msleep" not in led_code and
            n_adc == 10,
        "st74: THE LIGHTS ARE NOT TOLD WHERE THE RACK IS, ONLY WHAT IT IS DOING: "
        "led_service() hands the LED module the overlay's open flag, its two "
        "masks and the filter's position, and neither the scope nor the target -- "
        "the side row is the song's with the overlay open (st_led_mvp.h)":
            re.search(r"in\.fx_filter_pos\s*=\s*g_stem_fx_out\.macro\[ST_FX_FILTER\];", led_code) and
            "fx_global" not in led_code and "fx_target" not in led_code and
            "target_stem" not in led_code and ".scope" not in led_code,
        "st74: THE TIMING DIAGNOSTICS COST NOTHING WHILE PLAYING: the control pass "
        "stamps the cycle counter only when the command word changes, the audio "
        "thread reads it only on the block a stroke is taken up, both are printed "
        "once after the fact (STSCR3, STFX2), and there is still no print in the "
        "audio block":
            re.search(r"if\s*\(atomic_get\(&g_stem_scr_cmd\)\s*!=\s*w\)\s*\{\s*"
                      r"atomic_set\(&g_stem_scr_cmd_cyc,\s*\(atomic_val_t\)k_cycle_get_32\(\)\);\s*"
                      r"atomic_set\(&g_stem_scr_cmd,\s*w\);", main_code) and
            len(re.findall(r"\bk_cycle_get_32\(", blk_code)) == 1 and
            re.search(r"if\s*\(s_scr\.struck\)\s*\{\s*const uint32_t c2a\s*=\s*"
                      r"k_cyc_to_us_floor32\(k_cycle_get_32\(\)", blk_code) and
            len(re.findall(r'printk\("STSCR3 ', full_src)) == 1 and
            len(re.findall(r'printk\("STFX2 ', full_src)) == 1 and
            "printk(" not in blk_code,
        "the block's rate is the velocity's magnitude and its direction the "
        "velocity's sign; at rest the direction is left where it was":
            re.search(r"rate_q16\s*=\s*\(uint32_t\)\(\(v\s*<\s*0\)\s*\?\s*-v\s*:\s*v\)", blk_code) and
            re.search(r"xdir\s*=\s*\(v\s*<\s*0\)\s*\?\s*-1\s*:\s*\(v\s*>\s*0\)\s*\?\s*1\s*:\s*"
                      r"\(int\)s_stem_xdir", blk_code),
        "the cursors are turned exactly when the direction changes, and nowhere else "
        "in the block":
            re.search(r"if\s*\(xdir\s*!=\s*\(int\)s_stem_xdir\)\s*\{", blk_code) and
            len(re.findall(r"\bst_xport_turn\(", blk_code)) == 1 and
            re.search(r"s_stem_xdir\s*=\s*\(int8_t\)xdir\s*;", blk_code),
        "NO STEM IS MARKED REVERSE TO MAKE THE TAPE GO BACKWARDS: "
        "st_stream_set_reverse() is still called only by the reverse toggle (twice), "
        "and the block still seeks in one place (postmortem 2.6, T3)":
            len(re.findall(r"\bst_stream_set_reverse\(", blk_code)) == 2 and
            len(re.findall(r"\bst_stream_seek\(", blk_code)) == 1,
        "a run held at a song edge is rendered at rate 0, and a tape at rest fills "
        "the block without dividing by the rate":
            re.search(r"run_rate\s*=\s*at_edge\s*\?\s*0u\s*:\s*rate_q16", blk_code) and
            re.search(r"out_n\s*=\s*\(run_rate\s*==\s*0u\)\s*\?\s*\(BLK_FRAMES\s*-\s*f\)\s*:\s*"
                      r"st_rs_out_frames\(run,\s*frac_max,\s*run_rate\)", blk_code),
        "the FX rack is still prepared from the PITCH, not from the hand's velocity "
        "-- it is told nothing about the scratch":
            # st83: the pitch, at the speed the song itself is played at.
            re.search(r"st_fx_prepare\(&g_stem_fx,\s*g_stem_beat_timing\.frames_per_beat,\s*"
                      r"st_mash_rate_of\(pitch_q16,\s*s_mash\.mul_q16\[s_mash_ctl\]\),", blk_code) and
            "scr" not in "".join(re.findall(r"st_fx_[a-z_]+\([^;]*;", blk_code)),
        "the hand is taken off the tape wherever the transport stops existing: the "
        "reel at rest (before the heads are stopped), a song reload, and the end of "
        "the song":
            0 <= looper_code.find("stem_scratch_abort();") and
            len(re.findall(r"\bstem_scratch_abort\(\)", looper_code)) >= 2 and
            looper_code.rfind("stem_scratch_abort();") < looper_code.rfind("stem_streams_stop();") and
            "stem_scratch_abort();" in eos_code,
        "the lights are told what the TAPE is doing, from the audio thread's word":
            re.search(r"in\.scr_on\s*=\s*\(sp\s*&\s*ST_SCR_PUB_ON\)", full_src) and
            re.search(r"atomic_set\(&g_stem_scr_pub,\s*\(atomic_val_t\)pub\)", blk_code),
    }
    if all(L.values()):
        report.append("- present: " + "; ".join(L.keys()))
    else:
        for name, ok in L.items():
            if not ok:
                report.append("- **MISSING/BAD**: master scratch wiring: " + name)
        fail = True

    # ---- M. INDEPENDENT STEM SCRATCH (st77) --------------------------------
    #
    # tests/test_stem_scratch_gate.c runs the production gesture, voice and
    # transport through a transcription of main.c's glue (the control pass's
    # fader hand-off in test_reverse_compose_gate.c, stem_audio_block()'s
    # lane handling in test_transport_gate.c). This section is the half the
    # gate cannot see: that main.c really is that glue -- one fader reading,
    # no conversion added, the power service handed nothing but an order,
    # the transport given the three residency views and nothing else.
    report.append("")
    report.append("## M. Independent stem scratch (st_stem_scr.h, st77)")
    report.append("")
    _sscr = strip_c_comments(open(os.path.join(_src_dir, "st_stem_scr.h")).read())
    _tg = strip_c_comments(open(os.path.join(_src_dir, "..", "tests",
                                             "test_transport_gate.c")).read())
    _rg = strip_c_comments(open(os.path.join(_src_dir, "..", "tests",
                                             "test_reverse_compose_gate.c")).read())
    m_sscr = re.search(r"if\s*\(g_stem_sscr_out\.session\)\s*\{", main_code)
    sscr_blk = ""
    if m_sscr:
        _end = main_code.find("continue;", m_sscr.end())
        sscr_blk = main_code[m_sscr.end():_end + 9] if _end >= 0 else ""
    p_svc = main_code.find("st_sscr_ctl_service(&g_stem_sscr, &qi, &g_stem_sscr_out)")
    p_qpub = main_code.find("st_sscr_cmd(&g_stem_sscr_out)")
    p_vblk = blk_code.find("st_sscr_voice_block(&s_sscr, sscr_cmd,")
    p_revpub = blk_code.find("atomic_set(&g_stem_reverse_pub,")
    p_loop = blk_code.find("while (f < BLK_FRAMES)")
    p_resid = blk_code.find("st_sscr_residency(&s_sscr, g_stem_stream, resident, res_set, res_pol)")
    p_settle = blk_code.find("st_xport_settle(g_stem_stream, g_stem_mbox, res_set, from_pin,")
    p_policy = blk_code.find("st_xport_policy(&s_xp_policy, g_stem_stream, s_stem_transport,")
    p_cb = blk_code.find("st_sscr_commit_begin(&s_sscr, g_stem_stream)")
    p_commit = blk_code.find("st_xport_commit(g_stem_stream, s_stem_transport, stem_used,")
    p_ce = blk_code.find("st_sscr_commit_end(&s_sscr, g_stem_stream)")
    p_hook = render_code.find("st_sscr_frame(&s_sscr, g_stem_mbox,")
    p_mix = render_code.find("st_stem_mix_frame_prepared_inline(")
    abort_code = code_only(substrings_in_function(lines, func_of_line, "stem_scratch_abort"))
    _voice = _sscr[_sscr.find("st_sscr_voice_reset("):]
    M = {
        "the fader gesture is serviced once a pass, after the control pass and the "
        "master gesture's publication and before anything applies them, from the "
        "pass's own FUNCTION reading and the ONE fader reading the power service "
        "took":
            0 <= p_pass < p_pub < p_svc < p_qpub < p_apply and
            len(re.findall(r"\bst_sscr_ctl_service\(", full_src)) == 1 and
            re.search(r"qi\.function_down\s*=\s*pi\.function_down;", main_code) and
            re.search(r"qi\.fader_raw\s*=\s*s_fader_fn_raw;", main_code) and
            re.search(r"qi\.fader_idx\s*=\s*s_fader_fn_idx;", main_code) and
            re.search(r"qi\.playing\s*=\s*\(g_playing != 0\);", main_code) and
            re.search(r"qi\.stem_song\s*=\s*stem_ctl;", main_code),
        "everything else that can have the hand blocks it: a master scratch session, "
        "the Volume rail's raw reading (so the rocker's own debounce ends a stem "
        "scratch), a settled Track or PLAY, and a FUNCTION press the overlay or the "
        "loop spent -- the same expression the gate's control pass uses":
            re.search(r"qi\.blocked\s*=\s*g_stem_scr_out\.session\s*\|\|\s*"
                      r"st_vol_decode\(st_vol_raw\) != VOL_NONE\s*\|\|\s*"
                      r"st_ladder_mask\(&fx_track_ladder\) != 0u\s*\|\|\s*"
                      r"st_ladder_play\(&fx_track_ladder\)\s*\|\|\s*"
                      r"g_stem_fx_out\.function_consumed\s*\|\|\s*"
                      r"g_stem_ctl_out\.function_consumed;", main_code) and
            re.search(r"qi\.blocked\s*=\s*R\.so\.session\s*\|\|\s*"
                      r"st_vol_decode\(R\.ain1\) != VOL_NONE\s*\|\|\s*"
                      r"st_ladder_mask\(&R\.fxlad\) != 0u\s*\|\|\s*"
                      r"st_ladder_play\(&R\.fxlad\)\s*\|\|\s*"
                      r"R\.fxo\.function_consumed\s*\|\|\s*R\.co\.function_consumed;", _rg),
        "NO ADC CONVERSION WAS ADDED (postmortem 2.3, S1): main.c still has exactly "
        "10 ladder_read() call sites, st_stem_scr.h has none, and the gesture's "
        "reading is the one power_hold_service() already took under FUNCTION":
            n_adc == 10 and "ladder_read" not in _sscr and "adc_" not in _sscr and
            re.search(r"s_fader_fn_idx\s*=\s*s_fader_pub_idx;\s*"
                      r"s_fader_fn_raw\s*=\s*in\.fn_down \? s_fader_pub_raw : -1;",
                      pwr_body) and
            len(re.findall(r"\bs_fader_fn_raw\b", full_src)) == 3,
        "THE POWER SERVICE IS HANDED NOTHING BUT AN ORDER (postmortem 2.1, P1/P2): "
        "its body names no stem-scratch state and reads back neither of the two "
        "words it hands on; the only thing main() gives it is which fader its one "
        "reading a pass is taken from (s_fader_rr), written in exactly one place "
        "outside it":
            "sscr" not in pwr_body and "g_stem_s" not in pwr_body and
            len(re.findall(r"\bs_fader_fn_(?:raw|idx)\b", pwr_body)) == 2 and
            len(re.findall(r"\bs_fader_rr\s*=", full_src)) == 2 and
            re.search(r"if\s*\(g_stem_sscr_out\.next_fader != ST_SSCR_NONE\)\s*\{\s*"
                      r"s_fader_rr\s*=\s*\(uint8_t\)g_stem_sscr_out\.next_fader;", main_code),
        "a stem session spends the FUNCTION press in main()'s FUNCTION branch -- "
        "after master scratch's own block, above FUNCTION + PLAY, the bank jump and "
        "the chop surface -- and that block reads no ladder, sleeps 8 ms, leaves by "
        "`continue` (so the fader under the hand does not also reach the volume "
        "poll) and decides nothing about power":
            m_sscr is not None and m_scr is not None and
            0 <= p_fnb < m_scr.start() < m_sscr.start() < p_fnplay < p_bank and
            "combo_seen = 1;" in sscr_blk and "k_msleep(8);" in sscr_blk and
            "ladder_read(" not in sscr_blk and "adc_read" not in sscr_blk and
            "power_off" not in sscr_blk and "press_start" not in sscr_blk,
        "the ordinary volume poll asks before it writes: a stem that was scratched "
        "keeps its volume until its fader comes back to it, in the same call the "
        "gate's control pass makes":
            re.search(r"if\s*\(st_sscr_vol_allow\(&g_stem_sscr,\s*\(uint32_t\)fi,\s*"
                      r"\(int32_t\)q,\s*\(int32_t\)trk\[fi\]\.vol_q8\)\)\s*(?:#endif\s*)?"
                      r"\{\s*trk\[fi\]\.vol_q8\s*=\s*\(uint16_t\)q;", main_code) and
            len(re.findall(r"trk\[fi\]\.vol_q8\s*=", main_code)) == 1 and
            re.search(r"if\s*\(st_sscr_vol_allow\(&R\.sscr,\s*fi,\s*\(int32_t\)q,\s*"
                      r"\(int32_t\)R\.vol_q8\[fi\]\)\)", _rg),
        "the audio thread takes the fader's word once a block, after the reverse "
        "toggle and before the run loop, and lets master scratch outrank it: no stem "
        "is detached with the rocker's session open, its velocity still live, or the "
        "transport not turning":
            len(re.findall(r"atomic_get\(&g_stem_sscr_cmd\)", blk_code)) == 1 and
            len(re.findall(r"\bst_sscr_voice_block\(", blk_code)) == 1 and
            0 <= p_revpub < p_vblk < p_loop and
            re.search(r"st_sscr_voice_block\(&s_sscr,\s*sscr_cmd,\s*"
                      r"!scr_on\s*&&\s*\(scr_cmd & ST_SCR_CMD_ON\) == 0u\s*&&\s*"
                      r"\(v_tr->state == ST_STREAM_PLAYING\s*\|\|\s*"
                      r"v_tr->state == ST_STREAM_UNDERRUN\),\s*"
                      r"\(uint32_t\)atomic_get\(&g_stem_reverse_pub\),\s*"
                      r"v_pos,\s*v_frames,\s*v_on,\s*v_lo,\s*v_hi,\s*"
                      r"g_stem_mbox,\s*v_secs\);", blk_code) and
            # st83: ...which are the transport's own unless the stem under
            # the hand is playing the other song of a transition.
            re.search(r"uint32_t v_pos = v_tr->song_frame;\s*"
                      r"uint32_t v_frames = ST_STEM_GEOM\.frames;\s*"
                      r"uint32_t v_secs = ST_STEM_GEOM\.sector_count;", blk_code) and
            re.search(r"!scr_on\s*&&\s*\(C\.scr_cmd & ST_SCR_CMD_ON\) == 0u\s*&&\s*"
                      r"\(S\[TRANSPORT\]\.state == ST_STREAM_PLAYING\s*\|\|\s*"
                      r"S\[TRANSPORT\]\.state == ST_STREAM_UNDERRUN\),", _tg),
        "NO STREAM IS MOVED FOR IT (st55 2.7b, 2.9): st_stem_scr.h seeks, nudges and "
        "follows nothing, and touches a stream in exactly two places -- the "
        "stand-in residency round the commit, set and dropped":
            "st_stream_seek" not in _sscr and "st_stream_nudge" not in _sscr and
            "st_stream_follow" not in _sscr and "song_frame" not in _sscr and
            "st_stream_set_reverse" not in _sscr and
            len(re.findall(r"\bst_stream_sector_ready\(", _sscr)) == 1 and
            len(re.findall(r"\bst_stream_drop_sector\(", _sscr)) == 1 and
            "st_stream_" not in _voice[:_voice.find("st_sscr_residency(")],
        "in the run loop a stem under the hand, or let go and not yet back, is not "
        "adopted and not counted as a miss; the transport is settled on res_set, "
        "judged and committed on res_pol, and bounded and rendered on the stem's own "
        "residency -- and the gate's transcription passes the same three":
            re.search(r"if\s*\(st_sscr_lane_active\(&s_sscr, sk\)\s*\|\|\s*"
                      r"\(!g_stem_stream\[sk\]\.reverse\s*&&\s*"
                      r"st_sscr_lane_waiting\(&s_sscr, &g_stem_mbox\[sk\], sk, needed\[sk\],\s*"
                      r"g_stem_stream\[sk\]\.sector_count\)\)\)\s*\{\s*resident\[sk\] = false;\s*"
                      r"continue;", blk_code) and
            0 <= p_resid < p_settle < p_policy < p_cb < p_commit < p_ce and
            re.search(r"st_xport_policy\(&s_xp_policy, g_stem_stream, s_stem_transport,\s*"
                      r"res_pol, &s_xp_diag\)", blk_code) and
            re.search(r"st_xport_commit\(g_stem_stream, s_stem_transport, stem_used,\s*"
                      r"res_pol, s_stem_rate_frac, s_rs_prev_valid,", blk_code) and
            re.search(r"st_xport_bounds\(g_stem_stream, s_stem_transport, resident,", blk_code) and
            re.search(r"grp\[gk\] = !resident\[gk\]", blk_code) and
            "st_xport_settle(S, MB, res_set, from_pin, &D)" in _tg and
            "st_xport_policy(&POL, S, TRANSPORT, res_pol, &D)" in _tg and
            "st_xport_commit(S, TRANSPORT, stem_used, res_pol, FRAC, PV, &D, xdir)" in _tg and
            "st_xport_bounds(S, TRANSPORT, resident, needed," in _tg,
        "the stem under the hand asks its ring for where the HAND has it, every "
        "other stem for what the transport wants":
            re.search(r"st_sscr_lane_active\(&s_sscr, sk\) \? s_sscr\.request :\s*"
                      r"st_xport_want\(&g_stem_stream\[sk\], needed\[sk\], resident\[sk\],",
                      blk_code),
        "the scratched stem enters the frame between the decode and the mixer -- so "
        "its fader, mute and solo, the meters, the rack in either scope, master "
        "volume and the seam all see it -- behind one test a run":
            0 <= p_hook < p_mix and
            len(re.findall(r"\bst_sscr_frame\(", render_code)) == 1 and
            re.search(r"const bool sscr_on\s*=\s*st_sscr_busy\(&s_sscr\);", render_code) and
            re.search(r"if\s*\(sscr_on\)\s*\{\s*st_sscr_frame\(&s_sscr, g_stem_mbox,\s*"
                      r"\(const uint8_t \*\)g_stem_group_bufs,\s*"
                      r"sizeof\(g_stem_group_bufs\[0\]\),\s*frame\.stem_l, frame\.stem_r\);",
                      render_code),
        "a stop, the song's end and a reload take the hand off the stem as they take "
        "it off the tape (stem_scratch_abort())":
            "st_sscr_voice_abort(&s_sscr, g_stem_mbox);" in abort_code and
            "atomic_set(&g_stem_sscr_pub, 0);" in abort_code,
        "the lights are told what the STEM is doing, from the audio thread's word":
            re.search(r"in\.sscr_on\s*=\s*\(qp\s*&\s*ST_SSCR_PUB_ON\)", full_src) and
            re.search(r"in\.sscr_stem\s*=", full_src) and
            re.search(r"atomic_set\(&g_stem_sscr_pub,\s*\(atomic_val_t\)spub\)", blk_code),
        "the build asserts the ring, the batch and the block st_stem_scr.h is "
        "written for":
            re.search(r"BUILD_ASSERT\(ST_SSCR_STEMS == ST_PL_STEMS\s*&&\s*"
                      r"ST_SSCR_BATCH == ST_PL_REFILL_GROUPS\s*&&\s*"
                      r"ST_SSCR_BLOCK_FRAMES == BLK_FRAMES,", full_src),
    }
    if all(M.values()):
        report.append("- present: " + "; ".join(M.keys()))
    else:
        for name, ok in M.items():
            if not ok:
                report.append("- **MISSING/BAD**: independent stem scratch wiring: " + name)
        fail = True

    # ---- N. SONG LIBRARY AND NAVIGATION (st78) -----------------------------
    #
    # tests/test_song_library.c and tests/test_song_nav.c link the library,
    # the 'L' verb, the gesture and the audio thread's half of a song change,
    # and run a model of the control pass. This section is the half they
    # cannot see: that main.c calls them in that order, from those threads,
    # with those guards -- and that the power service, the ADC and the
    # write path were given nothing new.
    report.append("")
    report.append("## N. Song library and navigation (st_lib.h, st_songnav.h, st78)")
    report.append("")
    _nav = strip_c_comments(open(os.path.join(_src_dir, "st_songnav.h")).read())
    _libh = strip_c_comments(open(os.path.join(_src_dir, "st_lib.c")).read())
    _ng = strip_c_comments(open(os.path.join(_src_dir, "..", "tests",
                                             "test_song_nav.c")).read())
    lab = code_only(substrings_in_function(lines, func_of_line, "looper_audio_block"))
    navsvc = code_only(substrings_in_function(lines, func_of_line, "lib_nav_service"))
    stage = code_only(substrings_in_function(lines, func_of_line, "lib_stage_song"))
    bulkw = code_only(substrings_in_function(lines, func_of_line, "xfer_bulk_write_sector"))
    hk = code_only(substrings_in_function(lines, func_of_line, "song_nav_housekeeping"))
    npress = code_only(substrings_in_function(lines, func_of_line, "song_nav_press"))
    strm = code_only(substrings_in_function(lines, func_of_line, "streamer_thread"))
    metaw = code_only(substrings_in_function(lines, func_of_line, "lib_meta_write"))
    xsvc = code_only(substrings_in_function(lines, func_of_line, "xfer_service"))
    xlib = code_only(substrings_in_function(lines, func_of_line, "xfer_lib_command"))
    caps = code_only(substrings_in_function(lines, func_of_line, "xfer_v11_send_caps"))
    refr = code_only(substrings_in_function(lines, func_of_line, "xfer_v11_refresh_session"))
    p_hk = main_code.find("song_nav_housekeeping();")
    p_fnb2 = main_code.find("if (pwr_pressed() && !g_stem_ctl_out.function_consumed) {")
    p_site = main_code.find("song_nav_press(mg.nav_dir);")
    p_chop = main_code.find("if (vb == cp_cand) { if (cp_cnt < 1000) cp_cnt++; }")
    p_step = lab.find("st_nav_audio_step(&s_nav_audio,")
    p_rld = lab.find("atomic_set(&g_stem_reload_req, 0);")
    p_sil = lab.find("if (nav_step == ST_NAV_AUDIO_SILENT) {")
    p_quiet = lab.find("atomic_set(&g_nav_quiet, 1);")
    p_blk = lab.find("stem_audio_block(s, m0, md, mv);")
    p_fade = lab.find("st_nav_fade_out(s, BLK_FRAMES);")
    p_epi = lab.find("audio_block_epilogue();", p_blk if p_blk >= 0 else 0)
    p_xferq = lab.find("atomic_set(&g_xfer_audio_quiesced, 1);")
    sv = [navsvc.find(k) for k in (
        "atomic_set(&g_nav_hold, 1);",
        "stem_loop_pins_drop();",
        "lib_stage_song(pos, had_song && pos == old_pos) && lib_wait_reload()",
        "stem_prime_read_ahead();",
        "st_lib_select(&g_lib, &g_lib_io, xfer_scratch(), pos, true);")]
    # The three that end it: there is an early way out above (the audio
    # thread never stood down), so these are the LAST of each.
    sv += [navsvc.rfind(k) for k in (
        "lib_publish();",
        "atomic_set(&g_nav_done, (atomic_val_t)seq);",
        "atomic_set(&g_nav_quiet, 0);",
        "atomic_set(&g_nav_hold, 0);")]
    N = {
        "FUNCTION + VOL+/VOL- reaches navigation in main()'s FUNCTION branch through "
        "st_mash_gest_fnvol() (st83: VOL+ is a tap -- next song, on the release -- or "
        "a hold, which arms a transition; VOL- is the overlay's fire edge unless a "
        "transition is armed) -- and only when st_fnvol_owner() says neither a loop "
        "nor the open FX overlay owns the gesture; it spends the FUNCTION press, "
        "sits BELOW the master-scratch and stem-scratch session blocks (a hand on "
        "the tape or on a stem leaves by `continue` before it), and above the "
        "inherited window shift, which no longer sees VOL+/VOL-":
            0 <= p_fnb2 < p_site < p_chop and
            m_scr is not None and m_sscr is not None and
            m_scr.start() < m_sscr.start() < p_site and
            re.search(r"st_mash_gest_fnvol\(&s_mash_gest,\s*"
                      r"st_fnvol_owner\(g_stem_ctl_out\.loop_active,\s*"
                      r"g_stem_fx_out\.fx_open\) == ST_FNVOL_NAV,\s*"
                      r"vb == VOL_UP, vb == VOL_DOWN,\s*"
                      r"g_stem_fx_out\.vol_minus_fire,\s*"
                      r"s_mash_armed == 1u, k_uptime_get_32\(\), &mg\);", main_code) and
            re.search(r"if \(mg\.nav_dir != 0\) \{\s*combo_seen = 1;\s*"
                      r"song_nav_press\(mg\.nav_dir\);", main_code) and
            re.search(r"if \(mg\.arm\) \{\s*combo_seen = 1;\s*mash_arm_press\(\);", main_code) and
            # A press whose FUNCTION came up first is still a tap, in the
            # pass with FUNCTION up -- the third and last call site.
            re.search(r"const int fn_nav = st_mash_gest_fn_up\(&s_mash_gest\);\s*"
                      r"if \(fn_nav != 0\) \{\s*song_nav_press\(fn_nav\);", main_code) and
            re.search(r"if \(vb == VOL_UP \|\| vb == VOL_DOWN\) \{\s*"
                      r"cp_cand = VOL_NONE; cp_cnt = 0;\s*midi_service\(\);\s*"
                      r"led_service\(\);\s*k_msleep\(25\);\s*continue;", main_code) and
            len(re.findall(r"\bsong_nav_press\(", full_src)) == 3,
        "the same rule the gate's control pass applies: its navigation block makes "
        "the same call with the same owner test, the same two buttons and the same "
        "fire edge":
            re.search(r"st_mash_gest_fnvol\(&R\.mg,\s*"
                      r"st_fnvol_owner\(loop_active, R\.fxo\.fx_open\) == ST_FNVOL_NAV,\s*"
                      r"vol == 1, vol == -1,\s*R\.fxo\.vol_minus_fire,\s*"
                      r"R\.mash_armed, \(uint32_t\)R\.now, &mg\);", _ng) and
            re.search(r"const int fn_nav = st_mash_gest_fn_up\(&R\.mg\);", _ng) and
            re.search(r"if \(st_fnvol_owner\(loop_active, R\.fxo\.fx_open\) != "
                      r"ST_FNVOL_NAV\) \{\s*st_nav_cancel\(&R\.nav\);", _ng),
        "navigation's bookkeeping runs every control pass, FUNCTION down or not, "
        "before the FUNCTION branch: a loop, the open overlay or a transfer cancels "
        "a pending previous, and with nothing outstanding the target is the "
        "published selection":
            0 <= p_apply < p_hk < p_fnb2 and
            len(re.findall(r"\bsong_nav_housekeeping\(\);", full_src)) == 1 and
            re.search(r"if \(g_xfer_mode \|\|\s*st_fnvol_owner\(g_stem_ctl_out\.loop_active, "
                      r"g_stem_fx_out\.fx_open\) != ST_FNVOL_NAV\) \{\s*"
                      r"st_nav_cancel\(&s_nav\);", hk) and
            re.search(r"if \(\(uint32_t\)atomic_get\(&g_nav_seq\) == "
                      r"\(uint32_t\)atomic_get\(&g_nav_done\)\) \{\s*"
                      r"s_nav_pos = \(uint32_t\)atomic_get\(&g_lib_pos_pub\);", hk),
        "a press moves the TARGET and bumps the sequence -- target first -- and an "
        "empty library asks for nothing":
            re.search(r"st_nav_press\(&s_nav, dir, k_uptime_get_32\(\), s_nav_pos,\s*"
                      r"\(uint32_t\)atomic_get\(&g_lib_count_pub\), &np\);", npress) and
            re.search(r"case ST_NAV_EMPTY:\s*song_nav_show\(ST_LED_NAV_EMPTY\);\s*return;",
                      npress) and
            re.search(r"s_nav_pos = np;\s*atomic_set\(&g_nav_target, \(atomic_val_t\)np\);\s*"
                      r"\(void\)atomic_add\(&g_nav_seq, 1\);", npress),
        "THE POWER SERVICE KNOWS NOTHING ABOUT NAVIGATION (postmortem E1-E4, P7): "
        "its body names no navigation or library state, st_songnav.h names no power "
        "state, and no ADC conversion was added -- main.c still has exactly 10 "
        "ladder_read() call sites and st_songnav.h has none":
            "nav" not in pwr_body and "g_lib" not in pwr_body and
            "pwr" not in _nav and "power" not in _nav and
            n_adc == 10 and "ladder_read" not in _nav and "adc_" not in _nav,
        "the audio thread decides its half once a block, after the reload fence and "
        "before the transport: SILENT stops the heads and the reel as the "
        "no-song tail does, acknowledges in g_nav_quiet, emits silence and returns "
        "without touching a stem buffer; it is above the transfer acknowledgement":
            0 <= p_rld < p_step < p_sil < p_quiet < p_blk and p_quiet < p_xferq and
            len(re.findall(r"\bst_nav_audio_step\(", full_src)) == 1 and
            re.search(r"st_nav_audio_step\(&s_nav_audio, atomic_get\(&g_nav_hold\) != 0,\s*"
                      r"atomic_get\(&g_stem_song_selected\) != 0 &&\s*"
                      r"atomic_get\(&g_stem_eof_req\) == 0 &&\s*"
                      r"\(g_playing \|\| st_inertia_moving\(&s_stem_inertia\)\)\);", lab) and
            re.search(r"if \(nav_step == ST_NAV_AUDIO_SILENT\) \{\s*stem_scratch_abort\(\);\s*"
                      r"stem_streams_stop\(\);\s*st_inertia_reset\(&s_stem_inertia\);\s*"
                      r"stem_rs_drop\(\);", lab) and
            re.search(r"atomic_set\(&g_nav_quiet, 1\);\s*memset\(s, 0, BLK_BYTES\);\s*"
                      r"audio_block_epilogue\(\);\s*return;", lab),
        "FADE renders the block as usual and ramps it to zero as the last thing "
        "done to it, in the one place a stem block is emitted":
            0 <= p_blk < p_fade < p_epi and
            re.search(r"stem_audio_block\(s, m0, md, mv\);\s*"
                      r"if \(nav_step == ST_NAV_AUDIO_FADE\) \{\s*"
                      r"st_nav_fade_out\(s, BLK_FRAMES\);\s*\}\s*audio_block_epilogue\(\);", lab) and
            len(re.findall(r"\bst_nav_fade_out\(", full_src)) == 1,
        "a reload empties the FX rack (no echo or stutter of the last song in the "
        "next) and resets pitch and half-speed only for a DIFFERENT song":
            re.search(r"if \(g_stem_reload_keep == 0u\) \{\s*st_pitch_reset\(&s_stem_pitch\);\s*"
                      r"st_fnplay_reset\(&s_stem_fnplay\);\s*atomic_set\(&g_stem_slow_req, 0\);\s*"
                      r"s_stem_slow_q16 = ST_PITCH_ONE;\s*\}\s*st_fx_reset\(&g_stem_fx\);\s*"
                      r"atomic_set\(&g_stem_song_selected, reload_ok \? 1 : 0\);", lab) and
            re.search(r"g_stem_reload_pending = rec;\s*g_stem_reload_keep = same_song \? 1u : 0u;\s*"
                      r"atomic_set\(&g_stem_song_selected, 0\);\s*"
                      r"atomic_set\(&g_stem_reload_req, 1\);", stage),
        "the streamer's song change is one ordered handoff: raise the hold, wait "
        "for the audio thread, drop the pins, stage and wait for the reload, prime "
        "the read-ahead, record the selection, report, and lower the hold LAST":
            all(x >= 0 for x in sv) and sv == sorted(sv) and
            re.search(r"for \(i = 0; i < 200 && atomic_get\(&g_nav_quiet\) == 0; i\+\+\) \{\s*"
                      r"k_msleep\(1\);", navsvc) and
            re.search(r"atomic_set\(&g_nav_quiet, 0\);\s*atomic_set\(&g_nav_hold, 0\);\s*\}?\s*$",
                      navsvc),
        "a song is staged only through its re-validated record, the same geometry "
        "check boot makes, and group 0 of all four stems read and validated -- "
        "before the fence":
            re.search(r"st_lib_get_song\(&g_lib, &g_lib_io, xfer_scratch\(\), pos, &sg\) != "
                      r"ST_LIB_OK\) \{\s*return false;", stage) and
            stage.find("st_stream_init(&check,") < stage.find("stem_prime_group0(") <
            stage.find("atomic_set(&g_stem_reload_req, 1);") and
            stage.find("st_stream_init(&check,") >= 0,
        "the streamer loop services a song change before any refill, never in a "
        "transfer and never during a shutdown flush":
            re.search(r"if \(!g_emmc_quiesce && !g_cache_flush_req &&\s*"
                      r"\(uint32_t\)atomic_get\(&g_nav_seq\) != "
                      r"\(uint32_t\)atomic_get\(&g_nav_done\)\) \{\s*lib_nav_service\(\);\s*"
                      r"continue;", strm) and
            0 <= strm.find("atomic_set(&g_xfer_stream_quiesced, 1);") <
            strm.find("lib_nav_service();") and
            len(re.findall(r"\blib_nav_service\(\);", full_src)) == 1,
        "boot mounts the library before it selects anything, and selects through "
        "the library's own record":
            0 <= strm.find("st_lib_mount(&g_lib, &g_lib_io, xfer_scratch(), &g_v11_layout);") <
            strm.find("lib_boot_state(&lib);") <
            strm.find("atomic_set(&g_stem_song_selected, 1);"),
        "THE LIBRARY HAS ONE METADATA WRITE ADAPTER, bounded by "
        "st_lib_meta_write_allowed(), and the song pool is written only by the "
        "bulk sector path -- inside the open upload's extent on the library branch, "
        "through the unchanged per-block session gate on the v1.3 branch -- and "
        "(st79, section O) by the fast upload's one burst writer":
            re.search(r"if \(!g_v11_layout_ready\) \{\s*return -1;\s*\}\s*"
                      r"if \(!st_lib_meta_write_allowed\(&g_lib, block, data\)\) \{\s*"
                      r"return -1;\s*\}\s*if \(!emmc_write_blocks\(block, data, 1\)\)", metaw) and
            len(re.findall(r"\bemmc_write_blocks\(", full_src)) == 4 and
            "emmc_write_blocks" not in _libh and
            re.search(r"if \(lib_up && !st_lib_upload_allows\(&g_lib_up, hdr\.dest_block, "
                      r"ST_BULK_BLOCKS_PER_SECTOR\)\) \{", bulkw) and
            0 <= bulkw.find("st_lib_upload_allows(&g_lib_up,") <
            bulkw.find("emmc_write_blocks(hdr.dest_block,") and
            re.search(r"for \(uint32_t k = 0; !lib_up && k < ST_BULK_BLOCKS_PER_SECTOR; k\+\+\) \{\s*"
                      r"st_ab_write_check_t chk = st_ab_session_check_write\(", bulkw) and
            re.search(r"if \(!lib_up && \(!g_v11_session\.open \|\| g_v11_session\.closed\)\)",
                      bulkw),
        "a v1.3 session cannot open once a catalog exists, 'Q' says so (format "
        "1.4) and announces the 'L' verb in the flags every companion already reads":
            re.search(r"if \(g_lib\.mode != ST_LIB_MODE_LEGACY\) \{\s*"
                      r"memset\(&g_v11_session, 0, sizeof\(g_v11_session\)\);", refr) and
            refr.find("g_lib.mode != ST_LIB_MODE_LEGACY") <
            refr.find("st_ab_session_open_replace(") and
            "ST11_CAP_MULTI_SONG" in caps and
            re.search(r"if \(g_lib\.mode != ST_LIB_MODE_LEGACY\) \{\s*"
                      r"reply\[4u \+ ST11_CAPS_OFF_FORMAT_MINOR\] = "
                      r"\(uint8_t\)ST_LIBP_FORMAT_MINOR_LIBRARY;", caps),
        "the 'L' verb checks the request CRC before anything acts on it; 'X' and the "
        "idle timeout close an open upload and reload before the mode is cleared, "
        "and outside transfer mode none can be open -- which covers the quiesce "
        "gate's own escape, left exactly as the quiesce self-test pins it":
            xlib.find("st_libp_request_crc(head[0], req, len)") >= 0 and
            xlib.find("st_libp_request_crc(head[0], req, len)") <
            xlib.find("st_lib_proto_handle(&p,") and
            len(re.findall(r"lib_xfer_exit\(true\);[^\n]*\n\s*g_xfer_mode = 0;", xsvc)) == 2 and
            len(re.findall(r"\bg_xfer_mode = 0;", xsvc)) == 3 and
            re.search(r"if \(!g_xfer_mode && \(g_lib_up\.open \|\| g_lib_verify\.song_id != 0u\)\) \{\s*"
                      r"lib_xfer_exit\(false\);", xsvc) and
            0 <= xsvc.find("lib_xfer_exit(false);") < xsvc.find("ring_buf_get(&g_cdc_rx, &b, 1)"),
    }
    if all(N.values()):
        report.append("- present: " + "; ".join(N.keys()))
    else:
        for name, ok in N.items():
            if not ok:
                report.append("- **MISSING/BAD**: song library / navigation wiring: " + name)
        fail = True

    # O (st79). THE FAST UPLOAD STREAM, AND THE SCRUB'S CEILING.
    #
    # tests/test_fast_upload.c links st_fastup.c and st_lib_proto.c against a
    # model companion and a model card, and its dev_rx() / dev_service() are
    # main.c's cdc_rx_isr() stream branch and xfer_fast_burst() /
    # xfer_fast_service() written out again. That says nothing about the
    # device unless main.c really does those things in that order, under the
    # lock the module assumes, and bounds the one new write to the card the
    # way the other three are bounded. This section is that half. The scrub's
    # ceiling is st_scratch.h's and the scratch gate holds it; what is
    # checked here is only that main.c reads it out and writes nothing back.
    report.append("")
    report.append("## O. Fast upload stream (st_fastup.h, st79) and the shuttle's ceiling (st_scratch.h, st80)")
    report.append("")
    fastb = code_only(substrings_in_function(lines, func_of_line, "xfer_fast_burst"))
    fasts = code_only(substrings_in_function(lines, func_of_line, "xfer_fast_service"))
    rxisr = code_only(substrings_in_function(lines, func_of_line, "cdc_rx_isr"))
    xexit = code_only(substrings_in_function(lines, func_of_line, "lib_xfer_exit"))
    wake = code_only(substrings_in_function(lines, func_of_line, "xfer_fast_wake_rx"))
    sab = code_only(substrings_in_function(lines, func_of_line, "stem_audio_block"))
    xsvc = code_only(substrings_in_function(lines, func_of_line, "xfer_service"))
    _patch_path = os.path.join(_src_dir, "..", "patches", "zephyr-cdc-acm-rx-large-transfers.patch")
    _patch = open(_patch_path).read() if os.path.exists(_patch_path) else ""
    _fu_test = strip_c_comments(open(os.path.join(_src_dir, "..", "tests",
                                                  "test_fast_upload.c")).read())
    _xg_test = strip_c_comments(open(os.path.join(_src_dir, "..", "tests",
                                                  "test_transport_gate.c")).read())
    ob = [fastb.find(x) for x in (
        "n = st_fu_take(&g_fu, &seq, &data);",
        "st_lib_upload_allows(&g_lib_up, dest,",
        "emmc_write_blocks(dest, data, ST11_BLOCKS_PER_SECTOR * n)",
        "emmc_read_blocks(dest, data, ST11_BLOCKS_PER_SECTOR * n)",
        "st_crc32_compute(sec, ST11_SECTOR_BYTES) != st_fu_expect_crc(&g_fu, i)",
        "st_lib_upload_sector(&g_lib_up, seq + i, sec);")]
    ob.append(fastb.rfind("st_fu_release(&g_fu, ok, why, k_uptime_get_32());"))
    O = {
        "A STREAM REACHES THE CARD IN ONE PLACE: behind the layout gate, the open "
        "upload, the upload's own next sector and st_lib_upload_allows() for the "
        "whole burst, with `return -1;` before the write -- at an address the "
        "device computes, not one the host sends":
            re.search(r"dest = g_lib_up\.start \+ ST11_BLOCKS_PER_SECTOR \* seq;\s*"
                      r"if \(!g_v11_layout_ready \|\| !g_lib_up\.open \|\| "
                      r"seq != g_lib_up\.acc\.sectors \|\|\s*"
                      r"!st_lib_upload_allows\(&g_lib_up, dest, ST11_BLOCKS_PER_SECTOR \* n\)\) \{"
                      r"[^}]*return -1;\s*\}", fastb) and
            len(re.findall(r"\bemmc_write_blocks\(", fastb)) == 1 and
            len(re.findall(r"\bemmc_write_blocks\(", fasts)) == 0 and
            len(re.findall(r"\bemmc_write_blocks\(", rxisr)) == 0,
        "its order is take, bound, program, read back, CRC against what the host "
        "declared, hash, release -- a sector is hashed, and counted, only after "
        "its read-back matched":
            all(x >= 0 for x in ob) and ob == sorted(ob) and
            re.search(r"if \(st_crc32_compute\(sec, ST11_SECTOR_BYTES\) != "
                      r"st_fu_expect_crc\(&g_fu, i\)\) \{[^}]*why = ST_FU_WHY_VERIFY;\s*break;\s*\}",
                      fastb) and
            re.search(r"st_lib_upload_sector\(&g_lib_up, seq \+ i, sec\);[^}]*ok\+\+;", fastb) and
            len(re.findall(r"\bst_lib_upload_sector\(", full_src)) == 2,
        "the read-back is of the blocks just written, into the slots they came "
        "from, and a failed program is repeated on the device a bounded number of "
        "times before the host is asked":
            re.search(r"for \(tries = 0; tries < XFER_FAST_WRITE_TRIES && !wrote; tries\+\+\) \{\s*"
                      r"wrote = emmc_write_blocks\(dest, data, ST11_BLOCKS_PER_SECTOR \* n\);", fastb) and
            re.search(r"\} else if \(!emmc_read_blocks\(dest, data, ST11_BLOCKS_PER_SECTOR \* n\)\) \{\s*"
                      r"why = ST_FU_WHY_READBACK;", fastb),
        "THE STREAMER TAKES THE SCHEDULER LOCK around every call that touches the "
        "stream's shared state -- take, release and resume, poll, close, and the "
        "STREAM op that opens it -- and never across the eMMC":
            re.search(r"k_sched_lock\(\);\s*n = st_fu_take\(&g_fu, &seq, &data\);\s*"
                      r"k_sched_unlock\(\);", fastb) and
            len(re.findall(r"k_sched_lock\(\);\s*st_fu_release\(&g_fu, [^;]*;\s*"
                           r"\(void\)st_fu_rx_resume\(&g_fu\);\s*k_sched_unlock\(\);", fastb)) == 2 and
            len(re.findall(r"\bst_fu_release\(", fastb)) == 2 and
            not re.search(r"k_sched_lock\(\);(?:(?!k_sched_unlock)[\s\S])*emmc_(?:write|read)_blocks",
                          fastb) and
            re.search(r"k_sched_lock\(\);\s*st_fu_poll\(&g_fu, k_uptime_get_32\(\), &say\);"
                      r"(?:(?!k_sched_unlock)[\s\S])*k_sched_unlock\(\);", fasts) and
            re.search(r"k_sched_lock\(\);\s*st_fu_close\(&g_fu\);\s*k_sched_unlock\(\);", xexit) and
            re.search(r"if \(head\[0\] == ST_LIBP_OP_STREAM\) \{\s*k_sched_lock\(\);\s*\}\s*"
                      r"st = st_lib_proto_handle\(&p, head\[0\], req, len, "
                      r"out \+ ST_LIBP_REPLY_HEAD, &rlen\);\s*"
                      r"if \(head\[0\] == ST_LIBP_OP_STREAM\) \{\s*k_sched_unlock\(\);", xlib),
        "THE RECEIVER asks the stream where, reads there, and tells it; with no "
        "slot it reads nothing, marks itself parked and turns its own interrupt "
        "off; the stream's branch comes before the command ring; and the last "
        "thing it does is tell the class what is certain to come":
            re.search(r"if \(st_fu_rx_wants_bytes\(&g_fu\)\) \{[\s\S]*?"
                      r"size_t want = st_fu_rx_want\(&g_fu, &dst\);[\s\S]*?"
                      r"if \(want == 0u\) \{\s*atomic_set\(&g_fu_rx_parked, 1\);\s*"
                      r"uart_irq_rx_disable\(dev\);\s*break;\s*\}[\s\S]*?"
                      r"got = uart_fifo_read\(dev, dst, \(int\)want\);\s*"
                      r"if \(got <= 0\) \{\s*break;\s*\}\s*"
                      r"st_fu_rx_got\(&g_fu, dst, \(size_t\)got, k_uptime_get_32\(\)\);[\s\S]*?"
                      r"continue;\s*\}", rxisr) and
            0 <= rxisr.find("st_fu_rx_wants_bytes(&g_fu)") < rxisr.find("ring_buf_put(&g_cdc_rx,") and
            re.search(r"st_cdc_acm_rx_expect = st_fu_rx_expect\(&g_fu\);\s*\}?\s*$", rxisr) and
            len(re.findall(r"\buart_irq_rx_disable\(", full_src)) == 1,
        "A PARKED RECEIVER IS WOKEN IN ONE PLACE, only when the stream no longer "
        "wants it stopped, and that place is reached on every pass of "
        "xfer_service() -- in transfer mode or out of it -- and after every release":
            re.search(r"if \(atomic_get\(&g_fu_rx_parked\) != 0 && !st_fu_rx_blocked\(&g_fu\)\) \{\s*"
                      r"atomic_set\(&g_fu_rx_parked, 0\);\s*uart_irq_rx_enable\(cdc\);", wake) and
            len(re.findall(r"atomic_set\(&g_fu_rx_parked, 0\)", full_src)) == 1 and
            len(re.findall(r"\buart_irq_rx_enable\(cdc\)", full_src)) == 2 and
            0 <= xsvc.find("xfer_fast_wake_rx();") < xsvc.find("if (!g_xfer_mode) {") and
            len(re.findall(r"\bxfer_fast_wake_rx\(\);", fastb)) == 2 and
            "xfer_fast_wake_rx();" in fasts,
        "an open stream is serviced instead of a command being read -- after the "
        "quiesce gate, never before it -- and the session's idle clock restarts "
        "from each pass it is open":
            0 <= xsvc.find("if (!xfer_quiesced()) {") < xsvc.find("if (st_fu_active(&g_fu)) {") <
            xsvc.find("ring_buf_get(&g_cdc_rx, &cmd, 1)") and
            re.search(r"if \(st_fu_active\(&g_fu\)\) \{\s*xfer_fast_service\(\);\s*"
                      r"last = k_uptime_get\(\);\s*return;\s*\}", xsvc) and
            len(re.findall(r"\bxfer_fast_service\(\);", full_src)) == 1,
        "leaving transfer mode closes the stream before the upload it belongs to "
        "and hands the class back as shipped; so does the pass after a stream ends":
            0 <= xexit.find("st_fu_close(&g_fu);") < xexit.find("st_cdc_acm_rx_expect = 0u;") <
            xexit.find("st_cdc_acm_rx_chunk = 0u;") < xexit.find("st_lib_upload_abort(&g_lib_up);") and
            re.search(r"if \(g_fu_was_open != 0u\) \{[^}]*st_cdc_acm_rx_chunk = 0u;\s*"
                      r"st_cdc_acm_rx_expect = 0u;", xsvc),
        "the class is allowed large transfers only when a stream opened, at the "
        "size STREAM settled on; the protocol is given the stream, its window and "
        "the link's limit; and 'Q' announces it":
            re.search(r"if \(p\.stream_opened\) \{\s*st_cdc_acm_rx_chunk = p\.rx_chunk;", xlib) and
            len(re.findall(r"st_cdc_acm_rx_chunk = (?!0u;)", full_src)) == 1 and
            all(x in xlib for x in ("p.fu = &g_fu;", "p.fu_buf = xfer_fast_buf();",
                                    "p.fstats = &g_fu_stats;", "p.stream_opened = false;",
                                    "p.rx_chunk_max = (uint16_t)ST_CDC_RX_XFER_MAX;")) and
            "ST11_CAP_FAST_UPLOAD" in caps,
        "THE RECEIVE WINDOW IS THE PIN POOL'S FIRST SIX SECTORS, asserted to fit "
        "beside the transfer scratch and to end before it -- no allocation of its "
        "own":
            re.search(r"_Static_assert\(sizeof\(g_stem_loop_pin_bufs\) >= "
                      r"ST_FU_BUF_BYTES \+ ST11_SECTOR_BYTES,", full_src) and
            re.search(r"_Static_assert\(ST_XFER_SCRATCH_STEM \* ST_LOOP_PIN_SECTORS \* "
                      r"ST_PL_GROUP_BYTES \+\s*ST_XFER_SCRATCH_GROUP \* ST_PL_GROUP_BYTES >= "
                      r"ST_FU_BUF_BYTES,", full_src) and
            re.search(r"static inline uint8_t \*xfer_fast_buf\(void\)\s*\{\s*"
                      r"return &g_stem_loop_pin_bufs\[0\]\[0\]\[0\];", full_src),
        "the largest USB transfer main.c will ask for is the one the Zephyr patch "
        "can arm, and the patch is in the tree":
            re.search(r"#define ST_CDC_RX_XFER_MAX 1024u\b", open(main_c_path, errors="ignore").read()) and
            re.search(r"^\+#define ST_CDC_RX_XFER_MAX 1024U$", _patch, re.M) and
            all(("+volatile uint32_t %s;" % v) in _patch for v in (
                "st_cdc_acm_rx_expect", "st_cdc_acm_rx_chunk", "st_cdc_acm_rx_big",
                "st_cdc_acm_rx_big_bytes")),
        "tests/test_fast_upload.c's device is this one: the same calls in the same "
        "order, the same number of programs tried":
            all(x in _fu_test for x in (
                "st_fu_take(&FU, &seq, &data)", "st_lib_upload_allows(&up, up.start + 16u * seq, 16u * n)",
                "st_crc32_compute(sec, ST11_SECTOR_BYTES) !=", "st_fu_expect_crc(&FU, i)",
                "st_lib_upload_sector(&up, seq + i, sec);", "st_fu_release(&FU, ok, why, T);",
                "st_fu_rx_resume(&FU)", "st_fu_poll(&FU, T, &say);", "#define WRITE_TRIES 3u",
                "#define RX_CHUNK_MAX 1024u")) and
            re.search(r"#define XFER_FAST_WRITE_TRIES\s+3u", open(main_c_path, errors="ignore").read()),
        "THE SHUTTLE'S CEILING IS READ OUT, NEVER WRITTEN, AND NOTHING OF IT IS KEPT "
        "(st79, st80, st81): stem_audio_block() copies it to the diagnostics from the "
        "block st_scr_xport_block() just ran -- by direction too -- nothing in main.c "
        "assigns it, the scratch model has no field that outlives a hold "
        "(learned_q16 is gone from st_scratch.h and from main.c), and the one place "
        "the scratch state is dropped is st_scr_xport_rest()":
            "g_stem_scr_diag.ceil_q16 = s_scr.ceil_q16;" in sab and
            "g_stem_scr_diag.hold_ceil_min_q16[cd] = s_scr.ceil_q16;" in sab and
            "g_stem_scr_diag.scrub_dir_gov[sd]++;" in sab and
            "learned_q16" not in full_src and
            "learned_q16" not in open(os.path.join(os.path.dirname(main_c_path),
                                                   "st_scratch.h"), errors="ignore").read() and
            len(re.findall(r"\bst_scr_xport_block\(", full_src)) == 1 and
            not re.search(r"s_scr\.(?:ceil_q16|ceil_dir|win_sum|win_min|win_n|"
                          r"win_hits|v_last|arrive_n|grace_n|shorts|arrived|short_run|song_edge)"
                          r"\s*(?:=[^=]|\+=|-=|\+\+|--)", full_src) and
            not re.search(r"\bst_scr_ceiling\(", full_src) and
            len(re.findall(r"\bst_scr_xport_rest\(&s_scr\);", full_src)) == 1 and
            "st_scr_xport_rest(&s_scr);" in code_only(substrings_in_function(
                lines, func_of_line, "stem_scratch_abort")) and
            not re.search(r"\bst_scr_xport_reset\(", full_src),
        "A REQUEST THAT MOVES WAKES THE STREAMER (st81): the audio block gives "
        "g_stem_stream_wake when any stem's requested sector has changed, after the "
        "four requests are posted; streamer_thread()'s idle wait is a take of that "
        "semaphore with the old sleep's 2 ms as its timeout, and is the only take; "
        "the semaphore holds one count":
            re.search(r"static K_SEM_DEFINE\(g_stem_stream_wake,\s*0,\s*1\);", full_src) and
            len(re.findall(r"\bk_sem_give\(&g_stem_stream_wake\);", full_src)) == 1 and
            len(re.findall(r"\bk_sem_take\(&g_stem_stream_wake,\s*K_MSEC\(2\)\);", full_src)) == 1 and
            len(re.findall(r"g_stem_stream_wake", code_only(full_src))) == 3 and
            0 <= sab.find("st_stem_mbox_set_requested_sector(")
              < sab.find("if (rq != s_stem_rq_posted[sk]) {")
              < sab.find("k_sem_give(&g_stem_stream_wake);") and
            "k_sem_take(&g_stem_stream_wake, K_MSEC(2));" in code_only(substrings_in_function(
                lines, func_of_line, "streamer_thread")),
        "THE SHUTTLE IS TOLD WHEN THE EDGE IS THE SONG'S OWN (st80): the audio block "
        "asks st_xport_edge_is_song() of the same runway and edge the governor's cap "
        "was taken from, and says so to st_scr_xport_edge() on every block, before "
        "the velocity is taken -- as tests/test_transport_gate.c's audio block does":
            re.search(r"scr_song_edge\s*=\s*st_xport_edge_is_song\(scr_runway,\s*scr_edge,\s*"
                      r"ST_STEM_GEOM\.sector_count\);", sab) and
            len(re.findall(r"\bst_scr_xport_edge\(", full_src)) == 1 and
            0 <= sab.find("st_xport_gov_cap(") < sab.find("st_xport_edge_is_song(")
              < sab.find("st_scr_xport_edge(&s_scr, scr_song_edge);")
              < sab.find("st_scr_xport_block(") and
            "scr_song_edge = st_xport_edge_is_song(scr_runway, scr_edge, SONG_SECTORS);" in _xg_test and
            "st_scr_xport_edge(&SCR, scr_song_edge);" in _xg_test,
        "THE LOOP ANCHOR (st82): the audio block tells a new loop from a resized one "
        "from the window itself (st_xport_lap_note()), sends a reversed lane left "
        "above a shortened window to its last frame on that block "
        "(st_xport_resize_rev()), arms the wrap that brings the group back BEFORE the "
        "ordinary arm (st_xport_resize_arm(), with the lap's own entry flag and the "
        "real window's end), and gives the backstop the real window's end for a "
        "reversed lane's wrap -- each exactly once, and as "
        "tests/test_transport_gate.c's audio block does":
            len(re.findall(r"\bst_xport_lap_note\(&s_stem_lap, lp_on, lp_lo, lp_hi\)", sab)) == 1 and
            len(re.findall(r"\bst_xport_lap_note\(", full_src)) == 1 and
            len(re.findall(r"\bst_xport_resize_rev\(g_stem_stream, lp_lo, lp_hi, s_stem_rate_frac,",
                           full_src)) == 1 and
            len(re.findall(r"\bst_xport_resize_arm\(lp_on, s_stem_lap\.entry_lap, &s_stem_jump_pend,",
                           full_src)) == 1 and
            len(re.findall(r"\bst_xport_resize_arm\(", full_src)) == 1 and
            re.search(r"tr, lp_lo, lp_hi, lp_end, seam_src,\s*"
                      r"s_stem_rate_frac\[s_stem_transport\], rate_q16,\s*"
                      r"xdir, &s_stem_jump_dir, &s_xp_diag\);", sab) and
            0 <= sab.find("st_xport_lap_note(") < sab.find("st_xport_loop_end(lp_on, tr, lp_lo, lp_hi)")
              < sab.find("st_xport_resize_arm(") < sab.find("st_xport_wrap_arm(lp_on,")
              < sab.find("st_xport_wrap_due(") and
            re.search(r"st_xport_backstop\(g_stem_stream, s_stem_transport,\s*"
                      r"s_stem_jump_pend, lp_lo, lp_end, lp_hi,", sab) and
            not re.search(r"s_stem_lap\.(?:lo|hi|on|entry_lap)\s*(?:=[^=]|\+=|-=)", full_src) and
            "st_xport_lap_note(&LAP, lp_on, lp_lo, lp_hi)" in _xg_test and
            "st_xport_resize_rev(S, lp_lo, lp_hi, FRAC, PV, &D);" in _xg_test and
            "st_xport_resize_arm(lp_on, LAP.entry_lap, &JUMP_PEND, JUMP_WRAP, &JUMP_TO," in _xg_test and
            "st_xport_backstop(S, TRANSPORT, JUMP_PEND, lp_lo, lp_end, lp_hi," in _xg_test and
            0 <= _xg_test.find("st_xport_lap_note(&LAP") < _xg_test.find("st_xport_resize_arm(lp_on, LAP.entry_lap")
              < _xg_test.find("if (st_xport_wrap_arm(lp_on, &JUMP_PEND"),
        "STEM-BASED TRANSITIONS (st83): the audio block gives each song its own speed "
        "only when a transition is or has been in play; takes the transition's block "
        "after the turn and before the run loop; in the run loop puts the lanes of "
        "the other song on the map AFTER the clock has done its jumping, bounds them "
        "after the transport's own bounds, commits them after its commit and wraps "
        "them after its backstop -- each exactly once; the renderer walks them at "
        "their own rates and runs the transition filter after the stem scratch's "
        "voice and before the mixer; the filter knows nothing of the FX rack and the "
        "rack nothing of it; a hand on ONE stem is given that stem's own song -- its "
        "place, its length, its copy of the loop -- is taken off the tape when the "
        "stem changes song, and is never waited for; a loaded song is simply the song; the selection a "
        "transition leaves is changed in RAM and written only with the audio thread "
        "stood down and nothing playing -- and tests/test_mash_gate.c's audio block "
        "makes the same calls in the same order":
            _st83_ok(sab, full_src, render_code, main_c_path),
        "TRANSITION AUDIO, PITCH AND STABILITY (st84): two songs on the mixer are "
        "rendered by the two-cursor walk -- resolved once per run from the general "
        "partition, fetched, primed, blended with each lane's own cursor's fraction, "
        "advanced and finished, in that order -- and anything that is not a pair "
        "still takes the general walk; a song that runs out with the other still "
        "playing hands the clock over INSTEAD of ending playback, and an end with a "
        "transition in progress leaves one song; a pitch step that states the song's "
        "rate outright sets the matched multiplier back to one on the block the rate "
        "is first read, BEFORE the rate is formed; the pitch is stepped against the "
        "song's multiplier and the faster song's; a transition is matched inside "
        "what the pitch leaves of the ceiling; the control follows the song that is "
        "playing -- and tests/test_mash_gate.c makes the same calls in the same order":
            _st84_ok(sab, full_src, render_code, main_c_path),
        "THE COMMAND ALPHABET IS STILL P R W M F X Q U L. The two frames a host "
        "sends when it is not sure a stream is open (QUERY, CLOSE) are constants "
        "chosen to contain none of those bytes, and tests/test_fast_upload.c pins "
        "that against this exact list: a new command letter means choosing them "
        "again":
            sorted(set(re.findall(r"\bcmd == '(.)'", xsvc))) == sorted("PRWMFXQ") and
            len(re.findall(r"\bcmd == (ST_BULK_CMD|ST_LIBP_CMD)\b", xsvc)) == 2 and
            not re.search(r"\bcmd == (?!'|ST_BULK_CMD\b|ST_LIBP_CMD\b)", xsvc) and
            'static const char cmds[] = "PRWMFXQUL";' in _fu_test,
    }
    if all(O.values()):
        report.append("- present: " + "; ".join(O.keys()))
    else:
        for name, ok in O.items():
            if not ok:
                report.append("- **MISSING/BAD**: fast upload / scrub ceiling wiring: " + name)
        fail = True

    # K-4 (st70). THE LIGHTS ARE DRAWN FROM THE RACK AND FROM THE HEADS.
    #
    # tests/test_led_compose_gate.c feeds st_led_mvp_decide() from the real
    # rack through st_fx_visual(), and checks the lights against rendered
    # audio. That says nothing about the device unless main.c publishes that
    # same word from the audio thread and led_service() unpacks it -- and
    # unless the reverse light is fed from the heads rather than from the
    # gesture, which is the thing st69's flashing latch LED was mistaken for.
    full_src = strip_c_comments(open(main_c_path, errors="ignore").read())
    block_code = code_only(substrings_in_function(lines, func_of_line, "stem_audio_block"))
    led_code = code_only(substrings_in_function(lines, func_of_line, "led_service"))
    p_render = block_code.rfind("stem_render_run(")
    p_vis = block_code.find("st_fx_visual(&g_stem_fx, &g_stem_fx_vis)")
    p_rev_req = block_code.find("atomic_set(&g_stem_reverse_req, 0)")
    p_rev_pub = block_code.find("atomic_set(&g_stem_reverse_pub,")
    k4 = {
        "st_fx_visual() is called exactly once, in stem_audio_block(), after the last run":
            len(re.findall(r"\bst_fx_visual\(", full_src)) == 1 and 0 <= p_render < p_vis,
        "and its word is what is published (g_stem_fx_vis_pub)":
            re.search(r"const uint32_t vis_w\s*=\s*st_fx_visual\(&g_stem_fx,\s*&g_stem_fx_vis\);\s*"
                      r"atomic_set\(&g_stem_fx_vis_pub,\s*\(atomic_val_t\)vis_w\);", block_code),
        "st74: and folded, every block, into a second word whose three levels are "
        "the highest since the lights last drew (st_fx_vis_merge())":
            re.search(r"atomic_set\(&g_stem_fx_vis_peak,\s*\(atomic_val_t\)st_fx_vis_merge\(\s*"
                      r"\(uint32_t\)atomic_get\(&g_stem_fx_vis_peak\),\s*vis_w\)\);", block_code),
        "the reverse publication is built from the heads, after the toggle is applied":
            0 <= p_rev_req < p_rev_pub and
            all(("g_stem_stream[%d].reverse" % k) in block_code[p_rev_pub:p_rev_pub + 400]
                for k in range(4)),
        "led_service() unpacks that word into every FX input":
            all(re.search(r"in\.%s\s*=\s*%s\(vis\)" % (f, m), led_code) for f, m in (
                ("fx_live", "ST_FX_VIS_LIVE"), ("fx_level_filter", "ST_FX_VIS_FILTER"),
                ("fx_level_echo", "ST_FX_VIS_ECHO"), ("fx_level_dirt", "ST_FX_VIS_DIRT"),
                ("fx_stutter_state", "ST_FX_VIS_STUT_STATE"),
                ("fx_stutter_phase", "ST_FX_VIS_STUT_PHASE"))) and
            # st74: the held word, read AND CLEARED in one exchange, merged
            # with the current one -- and that exchange happens exactly once
            re.search(r"vis\s*=\s*st_fx_vis_merge\(\s*\(uint32_t\)atomic_set\(&g_stem_fx_vis_peak,"
                      r"\s*0\),\s*\(uint32_t\)atomic_get\(&g_stem_fx_vis_pub\)\)", led_code) and
            len(re.findall(r"g_stem_fx_vis_peak", full_src)) == 4,
        "led_service() takes the reverse light from the engine's publication":
            re.search(r"in\.reverse_mask\s*=\s*\(uint8_t\)atomic_get\(&g_stem_reverse_pub\)",
                      led_code),
        "led_service() reads no rack state and processes no audio":
            "g_stem_fx." not in led_code and "st_fx_process" not in led_code and
            "g_stem_fx_ins" not in led_code and "st_fx_visual" not in led_code,
        "the reverse publication is cleared with the song":
            full_src.count("atomic_set(&g_stem_reverse_pub, 0)") == 1,
    }
    if all(k4.values()):
        report.append("- present: the audio thread publishes the rack's visual word "
                       "(`st_fx_visual()`, once per block, after the last run) and which "
                       "heads are reversed; `led_service()` draws the effect and reverse "
                       "lights from those two publications and from nothing else")
    else:
        report.append("- **MISSING/BAD**: LED wiring (st70): " +
                       "; ".join(name for name, ok in k4.items() if not ok))
        fail = True

    # K-2. The rack is prepared once per block, from the song's tempo, the
    #      PITCH (not the inertia-scaled rate), the mask and the parameters.
    prep_calls = re.findall(r"st_fx_prepare\(([^;]*?)\);", blk_code, flags=re.S)
    prep_args = " ".join(prep_calls[0].split()) if len(prep_calls) == 1 else ""
    # st83: "the pitch" is the pitch times the song's own speed -- one unless
    # a transition matched this song's tempo to another's, in which case the
    # beat the rack keeps time to is that much faster or slower too.
    want_prep = ("&g_stem_fx, g_stem_beat_timing.frames_per_beat, "
                 "st_mash_rate_of(pitch_q16, s_mash.mul_q16[s_mash_ctl]), "
                 "s_fx_active_mask, s_fx_macro")
    p_pitch = blk_code.find("const uint32_t pitch_q16")
    p_prep = blk_code.find("st_fx_prepare(")
    if prep_args == want_prep and 0 <= p_pitch < p_prep:
        report.append("- present: `stem_audio_block()` prepares the rack once per "
                       "block with the song tempo, the pitch, the active mask and "
                       "the parameters, and nothing else")
    else:
        report.append("- **MISSING/BAD**: `st_fx_prepare()` in `stem_audio_block()`: "
                       "want exactly one call with `(%s)` after pitch_q16 is known; "
                       "found %d call(s): `%s`" % (want_prep, len(prep_calls), prep_args))
        fail = True

    # K-3. The render loop PUTs after the mixer, the rack runs once after
    #      the loop, GET feeds the same output stage, and the seam ticks
    #      once per frame on either path.
    k3_order = ["st_fx_ins_mode(fx_on, s_fx_stem_scope, s_fx_global_scope, n)",
                "st_stem_mix_frame_prepared_inline(",
                "st_fx_ins_put_stem(", "st_fx_ins_put_global(",
                "st_fx_ins_run(&g_stem_fx_ins, &g_stem_fx, n)",
                "st_fx_ins_get_stem(", "st_fx_ins_get_global("]
    k3_pos = [render_code.find(n) for n in k3_order]
    k3_ok = all(q >= 0 for q in k3_pos) and k3_pos == sorted(k3_pos)
    put_stem = re.search(r"st_fx_ins_put_stem\(([^;]*?)\);", render_code, flags=re.S)
    put_args = " ".join(put_stem.group(1).split()) if put_stem else ""
    put_ok = put_args == ("&g_stem_fx_ins, k, frame.stem_l[fx_target], "
                          "frame.stem_r[fx_target], prep->gain_q8[fx_target], "
                          "stem_l, stem_r")
    get_ok = re.search(r"st_fx_ins_get_stem\(&g_stem_fx_ins,\s*k,\s*"
                       r"prep->gain_q8\[fx_target\]", render_code) is not None
    p_run = render_code.find("st_fx_ins_run(")
    ticks = [m.start() for m in re.finditer(r"st_seam_tick\(seam\)", render_code)]
    outs = [m.start() for m in re.finditer(r"s\[2 \* f\]\s*=", render_code)]
    stage_ok = (len(ticks) == 2 and len(outs) == 2 and
                outs[0] < ticks[0] < p_run < outs[1] < ticks[1])
    if k3_ok and put_ok and get_ok and stage_ok:
        report.append("- present: `stem_render_run()` parks the frame for the rack "
                       "AFTER the real mixer (the target stem's own samples, its "
                       "mixer gain, and the mix), runs the rack once after the "
                       "loop, and sends every frame -- parked or not -- through "
                       "one output stage with one seam tick")
    else:
        why = []
        if not k3_ok:
            why.append("the insertion calls are missing or out of order")
        if not put_ok:
            why.append("st_fx_ins_put_stem() is not given the target stem, its gain "
                       "and the mix: `%s`" % put_args)
        if not get_ok:
            why.append("st_fx_ins_get_stem() is not given the target's mixer gain")
        if not stage_ok:
            why.append("want two output stages and two seam ticks, one each side of "
                       "the rack; found %d and %d" % (len(outs), len(ticks)))
        report.append("- **MISSING/BAD**: FX insertion: " + "; ".join(why))
        fail = True
    report.append("")

    report.append("## Result")
    report.append("")
    if fail:
        report.append("GATE FAILED -- see missing item(s) above.")
    else:
        report.append("GATE PASSED -- the stored four-stem playback path genuinely calls the real "
                      "st_stem_stream/st_stem_bufmbox/st_stem_mix functions from the real "
                      "audio_thread()/streamer_thread() call sites, not merely linking them "
                      "incidentally.")
    report.append("")

    open(out_path, "w").write("\n".join(report) + "\n")
    print("\n".join(report))
    return 1 if fail else 0


if __name__ == "__main__":
    sys.exit(main())
