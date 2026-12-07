#!/usr/bin/env python3
"""
stemtape_player_scratch_mutations.py -- prove tests/test_scratch_gate.c goes
red when master scratch (st72) stops being one tape moved by one hand.

Each mutation edits PRODUCTION SOURCE -- st_scratch.h, st_transport.h,
st_stem_stream.c, st_ctl_pass.h, st_rs_cursor.h -- or, for the handful of
decisions that live in main.c's own glue, switches the gate's transcription
of that glue (a -D flag; the wiring check pins the real text). Every mutant
must COMPILE and fail for a behavioural reason; one that does not build
proves nothing and is a hole.

The list is the st72 request's own (section 18, G), plus the failures the
st55 postmortem names: independent integration, wrong signed movement,
fractional loss, double rate scaling, playback hidden under a resting hand,
a release that seeks, a wrong loop wrap, a ring given away on a turn,
asymmetric underrun displacement, unbounded work at an edge, gesture
leakage, a lost release, a wrong scrub.

Usage: stemtape_player_scratch_mutations.py [report.md]
"""

import concurrent.futures
import os
import shutil
import subprocess
import sys
import tempfile

SRC = "firmware/stemtape_player/src"
TESTS = "firmware/stemtape_player/tests"
GATE = f"{TESTS}/test_scratch_gate.c"
DEPS = [f"{SRC}/st_stem_stream.c", f"{SRC}/st_stem_bufmbox.c", f"{SRC}/st_pitch.c",
        f"{SRC}/st_planar.c", f"{SRC}/st_sector_v11.c", f"{SRC}/st_crc32.c",
        f"{SRC}/st_checksum32.c", f"{SRC}/st_fx_ctl.c", f"{SRC}/st_ctl.c",
        f"{SRC}/st_loop.c", f"{SRC}/st_ladder.c", f"{SRC}/st_pwr_hold.c",
        f"{SRC}/st_beat_phase.c"]
SCR = f"{SRC}/st_scratch.h"
XPORT = f"{SRC}/st_transport.h"
STREAM = f"{SRC}/st_stem_stream.c"
PASS = f"{SRC}/st_ctl_pass.h"
CUR = f"{SRC}/st_rs_cursor.h"

MUTATIONS = [
    # ---- one position ------------------------------------------------------
    ("SM-1 going backward, a stem moves only if its sector is resident", XPORT,
     "\t\t\ttk = (xdir < 0) ? st_stream_retreat_position(&s[k], g_used)\n",
     "\t\t\ttk = (xdir < 0) ? (resident[k] ? st_stream_retreat_position(&s[k], g_used)\n"
     "\t\t\t\t\t\t\t  : ST_STREAM_TICK_UNDERRUN)\n", [],
     "ASYMMETRIC UNDERRUN DISPLACEMENT, and st55's 2.7(b) exactly: forward a "
     "starved stem keeps its place, backward it is left behind -- four "
     "positions integrated independently the moment storage is late."),

    ("SM-2 the tape is read backward but the position still advances", XPORT,
     "\t\t\ttk = (xdir < 0) ? st_stream_retreat_position(&s[k], g_used)\n",
     "\t\t\ttk = (xdir < 0) ? st_stream_advance_position(&s[k], g_used)\n", [],
     "WRONG SIGNED MOVEMENT: a reversed sound over a transport that is still "
     "going forward -- an effect, not a hand on the tape."),

    ("SM-3 the direction of travel changes but the cursor is not re-spelled", None,
     "", "", ["-DTG_SCR_NO_TURN"],
     "The walk reverses around the same cursor: the audible point jumps by up "
     "to two frames on every turn, always the same way."),

    ("SM-4 a turn drops the fraction", XPORT,
     "\tnf = (f != 0u) ? (ST_RS_ONE - f) : 0u;\n",
     "\tnf = 0u;\n", [],
     "FRACTIONAL LOSS ON A DIRECTION CHANGE: up to a frame per turn, and off "
     "unity the tape never comes back to where it was."),

    ("SM-5 a cursor standing ON a frame is turned to the wrong interval", XPORT,
     "\tconst uint32_t step = (f != 0u) ? 1u : 2u;\n",
     "\tconst uint32_t step = 1u;\n", [],
     "At nominal speed the fraction is 0 and every turn moves the tape a "
     "whole frame."),

    ("SM-6 a turn moves an independently reversed stem as well", XPORT,
     "\tfor (k = 0u; k < ST_XPORT_STEMS; k++) {\n\t\tif (!st_xport_ordinary(&s[k])) {\n"
     "\t\t\tcontinue;\n\t\t}\n\t\tst_stream_nudge(&s[k], npos);\n",
     "\tfor (k = 0u; k < ST_XPORT_STEMS; k++) {\n\t\tst_stream_nudge(&s[k], npos);\n", [],
     "The reversed stem is dragged onto the master's position by every turn: "
     "its reverse is silently discarded as a place."),

    # ---- the velocity ------------------------------------------------------
    ("SM-7 forward under the hand is the song's own speed (st72's forward defect)", SCR,
     "\t\twant = scrub ? ST_SCR_SUSTAIN_Q16 : x->stroke_q16;\n",
     "\t\twant = scrub ? ST_SCR_SUSTAIN_Q16\n"
     "\t\t\t     : ((dir > 0) ? normal_q16 : x->stroke_q16);\n", [],
     "THE st72 HARDWARE DEFECT: FUNCTION + rocker forward commands the speed the "
     "tape already has. Nothing changes, sample for sample, and it sounds like "
     "nothing happened."),

    ("SM-8 with the rocker at rest the tape plays on under the hand", SCR,
     "\t\ttarget = free_target = 0;\n",
     "\t\ttarget = free_target = (int32_t)normal_q16;\n", [],
     "HIDDEN NORMAL PLAYBACK: FUNCTION held with the rocker at rest is "
     "supposed to be a stationary tape."),

    ("SM-9 letting go puts the tape back where the hand found it", None,
     "", "", ["-DTG_SCR_RELEASE_SEEKS"],
     "A RELEASE THAT SEEKS TO THE ENGAGEMENT POSITION: the scratch becomes a "
     "sound laid over a transport that never moved."),

    ("SM-10 the velocity steps instead of slewing", SCR,
     "\tint32_t slew = (int32_t)ST_SCR_SLEW_Q16;\n",
     "\tint32_t slew = (int32_t)(8u * ST_RS_ONE);\n", [],
     "Every push is an instantaneous change of speed -- and of direction: a "
     "click, and no time for storage to turn round."),

    ("SM-11 engaging starts the velocity from rest", SCR,
     "\t\tx->active     = true;\n\t\tx->v_q16      = (int32_t)normal_q16;\n",
     "\t\tx->active     = true;\n\t\tx->v_q16      = 0;\n", [],
     "The first block under the hand is a dead stop whatever the tape was "
     "doing."),

    ("SM-12 the scrub runs at a stroke's peak", SCR,
     # st79: what a scrub asks for is the ceiling (st_scr_ceiling()), which
     # is the sustained limit or less; `want` is now only what the HAND asked
     # for. The mutation is the same one, on the line that decides it.
     "\t\tmag = scrub ? ceil : want;\n",
     "\t\tmag = scrub ? ST_SCR_PEAK_Q16 : want;\n\t\t(void)ceil;\n", [],
     "CONTINUOUS 2x: the speed the analysis says four stems cannot be read at. "
     "The peak is a transient out of memory; the scrub is not."),

    ("SM-13 the hand never lets go of the rate", SCR,
     "\tif (!on && x->v_q16 == target) {\n\t\tx->active = false;\n\t\treturn false;\n\t}\n",
     "\tif (!on && x->v_q16 == target && x->v_q16 == 12345) {\n\t\tx->active = false;\n"
     "\t\treturn false;\n\t}\n", [],
     "A LOST RELEASE on the audio side: the transport is never handed back."),

    # ---- loops and edges ---------------------------------------------------
    ("SM-14 going backward the wrap lands on loop start again", XPORT,
     "\t\t*jump_to   = lp_hi - 1u;\n",
     "\t\t*jump_to   = lp_lo;\n", [],
     "WRONG LOOP WRAP: the tape reaches loop start and stays there."),

    ("SM-15 going backward the wrap is never due at loop start", XPORT,
     "\treturn (armed_dir < 0) ? (tr->song_frame <= seam_lo)\n",
     "\treturn (armed_dir < 0) ? (tr->song_frame == UINT32_MAX && seam_lo == 0u)\n", [],
     "Only the fade's countdown ends a backward lap: slowed or stopped inside "
     "it, the tape sits on loop start until the count runs out."),

    ("SM-16 going backward a loop has no floor", XPORT,
     "\t\t\tconst uint32_t floor = in_loop ? lp_lo : 0u;\n",
     "\t\t\tconst uint32_t floor = 0u;\n\t\t\t(void)in_loop;\n", [],
     "The tape runs out of the front of the loop into the song before it."),

    ("SM-17 a turn on the edge of a loop steps out of it", XPORT,
     "\tif (lp_on && pos >= lp_lo && pos < lp_end) {\n\t\tlo = lp_lo;\n",
     "\tif (lp_on && pos >= lp_lo && pos < lp_end && pos == UINT32_MAX) {\n\t\tlo = lp_lo;\n", [],
     "Turned backward on loop start the tape is one frame below the window, "
     "and nothing brings it back."),

    ("SM-18 a run at a song edge is not held", XPORT,
     "\t\tif (g_rk == 0u && live && (hand || xdir < 0)) {\n\t\t\t*at_edge = true;\n",
     "\t\tif (g_rk == 0u && live && (hand || xdir < 0)) {\n", [],
     "UNBOUNDED RENDER WORK AT A BOUNDARY: one frame per run, 256 runs a "
     "block, with the tape standing on frame 0 -- st64's starved streamer."),

    ("SM-19 the hand runs the tape off its end", XPORT,
     "\t\t\tif (hand && !in_loop && left > 0u) {\n\t\t\t\tleft--;\n\t\t\t}\n",
     "\t\t\tif (hand && !in_loop && left > 0u && left == UINT32_MAX) {\n\t\t\t\tleft--;\n\t\t\t}\n", [],
     "A scrub into the end of the song ends the song under the hand."),

    # ---- storage -----------------------------------------------------------
    ("SM-20 an ordinary stem going backward still asks for what lies ahead", XPORT,
     "\tif (st->reverse || xdir < 0) {\n",
     "\tif (st->reverse) {\n\t\t(void)xdir;\n\t\t(void)back_req;\n", [],
     "Nothing is read behind the head: every sector the tape backs into is a "
     "miss and a stall."),

    ("SM-21 the backward request leaves the batch being played out of its window", XPORT,
     "\t\tif (!st->reverse && from_pin && back_req != ST_XPORT_NO_REQ) {\n"
     "\t\t\treturn back_req;\n\t\t}\n"
     "\t\treturn (b > 0u) ? (b - 1u) * refill : 0u;\n",
     "\t\tif (!st->reverse && from_pin && back_req != ST_XPORT_NO_REQ) {\n"
     "\t\t\treturn back_req;\n\t\t}\n"
     "\t\treturn (b > 1u) ? (b - 2u) * refill : 0u;\n", [],
     "THE RING IS GIVEN AWAY ON A CHANGE OF DIRECTION: the producer overwrites "
     "the batch under the head with one two batches below it."),

    ("SM-22 the far side of a backward wrap is not fetched ahead of it", XPORT,
     "\t\tif (!st->reverse && from_pin && back_req != ST_XPORT_NO_REQ) {\n",
     "\t\tif (!st->reverse && from_pin && back_req != ST_XPORT_NO_REQ && refill == 0u) {\n", [],
     "Every backward lap of a loop stalls three to six blocks while the top of "
     "the window is read."),

    ("SM-23 storage is asked only once the velocity has changed sign", None,
     "", "", ["-DTG_SCR_WANT_FOLLOWS_VELOCITY"],
     "The two blocks the tape spends slowing down are not used: the read for "
     "the far side of a turn starts late, and (modelled) stalled blocks go up "
     "roughly tenfold."),

    ("SM-24 a stopping tape keeps asking in the direction it was going", XPORT,
     "\tif (cmd_dir == 0) {\n\t\t/* THE HAND IS STOPPING THE TAPE, OR HOLDING IT STILL.",
     "\tif (cmd_dir == 0 && batch == 0u) {\n\t\t/* THE HAND IS STOPPING THE TAPE, OR HOLDING IT STILL.", [],
     "A push the other way from rest finds the neighbouring batch absent "
     "however near it the head was resting."),

    ("SM-25 four stems going backward are walked as four cursors", CUR,
     "\tif (dirs[0] == 0) {\n\t\treturn false;\n\t}\n\tfor (sp = 1; sp < ST_PL_STEMS; sp++) {\n"
     "\t\tif (dirs[sp] != dirs[0] ||\n",
     "\tif (dirs[0] <= 0) {\n\t\treturn false;\n\t}\n\tfor (sp = 1; sp < ST_PL_STEMS; sp++) {\n"
     "\t\tif (dirs[sp] != dirs[0] ||\n", [],
     "The whole of backward travel takes the slowest render path -- the one "
     "st65 removed from pitched playback for cost."),

    # ---- the gesture -------------------------------------------------------
    ("SM-26 FUNCTION alone is a session", SCR,
     "\t\t\t} else if (deb != 0) {\n\t\t\t\tif (can) {\n",
     "\t\t\t} else if (deb != 0 || in->function_down) {\n\t\t\t\tif (can) {\n", [],
     "Holding FUNCTION stops the tape: FUNCTION alone must not alter playback."),

    ("SM-27 a rocker already down when FUNCTION arrives is a scratch", SCR,
     "\t\tc->fresh = !rocker_any;\n",
     "\t\tc->fresh = true;\n", [],
     "A pitch click in progress turns into a scratch when FUNCTION lands."),

    ("SM-28 a stopped song can be scratched", SCR,
     "\t\t\t\tif (can) {\n\t\t\t\t\tc->session  = true;\n",
     "\t\t\t\tif (can || !can) {\n\t\t\t\t\tc->session  = true;\n", [],
     "A session over a transport that is not running."),

    ("SM-29 FUNCTION coming up does not end the session", SCR,
     "\tif (c->session && (!in->function_down || !can)) {\n",
     "\tif (c->session && !can) {\n", [],
     "A LOST RELEASE on the control side: the hand stays on the tape after "
     "FUNCTION is let go."),

    ("SM-30 the rest of the rocker press is handed back with FUNCTION", SCR,
     "\tif (!in->function_down && c->prev_fn && in->stem_song && rocker_any) {\n"
     "\t\tc->tail = true;\n\t}\n",
     "\tif (!in->function_down && c->prev_fn && in->stem_song && rocker_any) {\n"
     "\t\tc->tail = false;\n\t}\n", [],
     "GESTURE LEAKAGE: FUNCTION lifted over a rocker that is still down is a "
     "pitch step."),

    ("SM-31 a rocker reading the tape took still reaches the pitch control", PASS,
     "\tif (p->so->rocker_consumed &&\n",
     "\tif (p->so->rocker_consumed && st_vraw == VOL_BOTH &&\n", [],
     "The same leak, from the control pass's side."),

    ("SM-32 a change of direction does not restart the scrub count", SCR,
     "\t\t\t\tif (deb != c->hold_dir) {\n\t\t\t\t\tc->hold_dir = deb;\n"
     "\t\t\t\t\tc->hold_ms0 = in->now_ms;\n",
     "\t\t\t\tif (deb != c->hold_dir) {\n\t\t\t\t\tc->hold_dir = deb;\n", [],
     "WRONG SCRUB ACTIVATION: four seconds of scratching back and forth "
     "becomes a scrub."),

    ("SM-33 coming to rest does not restart the scrub count", SCR,
     "\t\t\tif (deb == 0) {\n\t\t\t\tc->hold_dir = 0;\n",
     "\t\t\tif (deb == 0) {\n", [],
     "Two pushes the same way with a rest between them add up to a scrub."),

    ("SM-34 a Volume button under FUNCTION is withheld as if it were the rocker", SCR,
     "\tout->rocker_consumed = out->rocker_owned && (raw != 0);\n",
     "\tout->rocker_consumed = out->rocker_owned && (in->vraw != VOL_NONE);\n", [],
     "The reported flag covers the buttons the loop's resize and the FX "
     "target walk are made with."),

    # ---- the stream primitive ---------------------------------------------
    ("SM-35 the backward primitive parks at the start of the song", STREAM,
     "\tif (count > st->song_frame) {\n\t\tcount = st->song_frame;\n\t}\n\tst->song_frame -= count;\n",
     "\tif (count >= st->song_frame) {\n\t\tst->song_frame = 0u;\n"
     "\t\tst->state = ST_STREAM_START_OF_SONG;\n\t\treturn ST_STREAM_TICK_START_REACHED;\n\t}\n"
     "\tst->song_frame -= count;\n", [],
     "st55's 2.9: a parking boundary under a momentary gesture. The tape "
     "reaches the start, parks, and no longer plays when the hand turns away."),

    # ---- st73: the stroke ---------------------------------------------------
    ("SM-36 a press has no peak: every stroke is the drag", SCR,
     "\t\t\tx->stroke_q16 = ST_SCR_PEAK_Q16;\n\t\t\tx->struck = true;\n",
     "\t\t\tx->stroke_q16 = ST_SCR_DRAG_Q16;\n\t\t\tx->struck = true;\n", [],
     "NOT VINYL (st72 on the device): every gesture is forward or reverse "
     "playback at one speed."),

    ("SM-37 a stroke never runs down", SCR,
     "\t\tx->stroke_q16 -= (x->stroke_q16 - ST_SCR_DRAG_Q16) >> ST_SCR_DECAY_SHIFT;\n",
     "\t\tx->stroke_q16 -= 0u;\n", [],
     "A UNIFORM RESPONSE: a long press is the peak held, a short one the same "
     "speed for less time."),

    ("SM-38 the same direction pressed again is not a new stroke", SCR,
     "\t\tif (dir != (int)x->dir || seq != x->seq) {\n",
     "\t\tif (dir != (int)x->dir) {\n", [],
     "Two presses the audio thread did not see a rest between are one stroke: "
     "the second stab is lost."),

    ("SM-39 backward strokes are half the speed of forward ones", SCR,
     "\t\ttarget = (dir > 0) ? (int32_t)mag : -(int32_t)mag;\n",
     "\t\ttarget = (dir > 0) ? (int32_t)mag : -(int32_t)(mag / 2u);\n", [],
     "The two directions are no longer the same gesture."),

    ("SM-40 the storage cap is ignored", SCR,
     # st79: the same clamp, now written after the scrub's ceiling.
     "\t\tif (mag > cap) {\n\t\t\tmag = cap;\n\t\t}\n\t\ttarget = (dir > 0)",
     "\t\t(void)cap;\n\t\ttarget = (dir > 0)", [],
     "A stroke runs off the edge of memory at full speed and stalls: st72's "
     "hard gap at a turn, at twice the speed."),

    ("SM-41 the governor can hold a pushed tape at a dead stop", SCR,
     "\t\tconst uint32_t cap = (cap_q16 < ST_SCR_CRAWL_Q16) ? ST_SCR_CRAWL_Q16\n"
     "\t\t\t\t\t\t\t\t    : cap_q16;\n",
     "\t\tconst uint32_t cap = cap_q16;\n", [],
     "With tape that never arrives the transport's own starvation policy is "
     "never reached: the hand pushes and nothing ever happens."),

    ("SM-42 the governor can only pull a scrub down at the scrub's own gentle slew", SCR,
     "\t\tif ((t > 0 && v >= g && v < t) || (t < 0 && v <= -g && v > t)) {\n",
     "\t\tif ((t > 0 && v >= g) || (t < 0 && v <= -g)) {\n", [],
     "A scrub that storage cannot follow is slowed 1/32 a block: far too late."),

    ("SM-43 the scrub steps in", SCR,
     "\t\t\tslew = (int32_t)ST_SCR_SCRUB_SLEW_Q16;\n",
     "\t\t\tslew = (int32_t)ST_SCR_SLEW_Q16;\n", [],
     "The transition into the scrub is a jump in speed, not an acceleration."),

    ("SM-44 a stroke runs down before the tape has reached it", SCR,
     "\tif (on && dir != 0 && !scrub && x->v_q16 == target) {\n",
     "\tif (on && dir != 0 && !scrub) {\n", [],
     "The peak is never the peak: by the time the slew has brought the tape up, "
     "the throw has already lost a quarter of itself."),

    ("SM-45 the scrub hold is four seconds again", SCR,
     "#define ST_SCR_SCRUB_HOLD_MS 750u\n",
     "#define ST_SCR_SCRUB_HOLD_MS 4000u\n", [],
     "st72 on the device: much too long."),

    ("SM-46 the gesture reads the rail before the debounce", SCR,
     "\tconst int8_t deb = st_scr_rocker_dir(in->vdeb);\n",
     "\tconst int8_t deb = st_scr_rocker_dir(in->vraw);\n", [],
     "A FORWARD PRESS BEGINS WITH A BACKWARD STROKE: the rocker-up plateau is "
     "above the rocker-down band, and one sample caught on the sweep is a "
     "direction."),

    ("SM-47 holding the rocker is a new stroke every pass", SCR,
     "\t\t\tif (deb != 0 && (out->engaged || deb != deb_was)) {\n",
     "\t\t\tif (deb != 0 && (out->engaged || deb != deb_was || deb == deb_was)) {\n", [],
     "The stroke is re-thrown 125 times a second and never runs down."),

    ("SM-48 the stroke's number is not sent to the audio thread", SCR,
     "\tw |= ((uint32_t)o->stroke_seq << ST_SCR_CMD_SEQ_SHIFT) & ST_SCR_CMD_SEQ_MASK;\n",
     "\t(void)ST_SCR_CMD_SEQ_MASK;\n", [],
     "Two presses of one direction are distinguishable only if the audio "
     "thread happens to sample the rest between them."),

    # ---- st73: the governor -------------------------------------------------
    ("SM-50 the runway is one stem's, not the least of the four", XPORT,
     "\t\tif (run < least) {\n\t\t\tleast = run;\n\t\t\t*edge = e;\n",
     "\t\tif (k == 0u) {\n\t\t\tleast = run;\n\t\t\t*edge = e;\n", [],
     "INDIVIDUAL STEM RESIDENCY: a late stem does not slow the tape, and the "
     "other three run into its missing batch."),

    ("SM-51 the runway does not know a loop is a ring", XPORT,
     "\t\tif (lp_on && lp_end > lp_lo && pos >= lp_lo && pos < lp_end) {\n",
     "\t\tif (lp_on && lp_end > lp_lo && pos >= lp_lo && pos < lp_end && pos == 0xFFFFFFFFu) {\n", [],
     "A hand in a loop is slowed into every wrap as if it were the edge of "
     "memory, and the far side arrives late."),

    ("SM-53 the governor's wait never runs down", XPORT,
     "\t} else if (runway <= batch && g->age < 255u) {\n\t\tg->age++;\n",
     "\t} else if (runway <= batch && g->age < 255u) {\n\t\tg->age += 0u;\n", [],
     "Every block is treated as if the fetch were starting now: the scrub is "
     "throttled on healthy storage."),

    ("SM-54 the governor lets the tape take the whole runway in one block", XPORT,
     "#define ST_XPORT_GOV_MIN_Q8   384u    /* 1.5 blocks */\n",
     "#define ST_XPORT_GOV_MIN_Q8   128u    /* 1.5 blocks */\n", [],
     "The tape reaches the edge of memory instead of easing into it."),

    ("SM-55 there is no governor", None, "", "", ["-DTG_SCR_NO_GOVERNOR"],
     "st72's behaviour at st73's speeds: a turn near a batch that was given up "
     "runs into it and stalls."),

    ("SM-56 a new edge does not restart the governor's wait", XPORT,
     "\tif (dir != (int)g->dir || edge != g->edge) {\n",
     "\tif (dir != (int)g->dir) {\n", [],
     "The batch beyond the NEW edge is taken to have been on request as long as "
     "the last one was."),

    ("SM-57 the governor does not watch the edge during ordinary playback", None, "", "",
     ["-DTG_SCR_GOV_COLD"],
     "THE FIRST FORWARD STROKE IS SLOWER THAN THE SONG: the fetch that has "
     "nearly finished is taken to be starting on the block the rocker goes "
     "down."),
]


def build_and_run(root, cflags):
    binp = os.path.join(root, "sg")
    cc = subprocess.run(
        ["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", f"-I{SRC}", f"-I{TESTS}",
         *cflags, *DEPS, GATE, "-o", binp, "-lm"],
        capture_output=True, text=True, cwd=root)
    if cc.returncode != 0:
        err = [ln for ln in cc.stderr.strip().split("\n") if "error" in ln]
        return "nobuild", (err[0] if err else cc.stderr.strip().split("\n")[0])
    try:
        run = subprocess.run([binp], capture_output=True, text=True, cwd=root, timeout=600)
    except subprocess.TimeoutExpired:
        return "red", "did not terminate within 600 s"
    fails = [ln.strip() for ln in run.stdout.split("\n") if ln.strip().startswith("FAIL")]
    tail = run.stdout.strip().split("\n")[-1] if run.stdout.strip() else ""
    if run.returncode == 0:
        passed = [ln for ln in run.stdout.split("\n") if "PASSED" in ln]
        return "green", (passed[0] if passed else tail)
    if run.returncode < 0 and not fails:
        return "red", f"crashed (signal {-run.returncode})"
    first = fails[0].split(": ", 1)[1] if fails else tail
    return "red", f"{len(fails)}+ failures; first: {first}"


def build_and_run_in_copy(root, path, old, new, cflags):
    with tempfile.TemporaryDirectory() as work:
        os.makedirs(os.path.join(work, "firmware/stemtape_player"))
        for sub in ("src", "tests"):
            shutil.copytree(os.path.join(root, "firmware/stemtape_player", sub),
                            os.path.join(work, "firmware/stemtape_player", sub))
        if path is not None:
            full = os.path.join(work, path)
            text = open(full, encoding="utf-8").read()
            n = text.count(old)
            if n != 1:
                return "anchor", f"{path}: {n} occurrences"
            open(full, "w", encoding="utf-8").write(text.replace(old, new))
        return build_and_run(work, cflags)


def main():
    root = os.getcwd()
    for path in (SCR, XPORT, STREAM, PASS, CUR, GATE):
        if not os.path.exists(os.path.join(root, path)):
            print(f"FATAL: {path} not found (run from the repository root)", file=sys.stderr)
            return 1
    base, detail = build_and_run_in_copy(root, None, "", "", [])
    if base != "green":
        print(f"FATAL: the unmutated gate is not green: {detail}", file=sys.stderr)
        return 1
    print(f"baseline: {detail}")
    report = ["# Master scratch (st72): mutation results", "",
              f"Baseline (unmutated): `{detail}`", "",
              "| # | Mutation | Result | What it re-introduces |", "|---|---|---|---|"]
    holes = 0
    # ST_MUT_ONLY=SM-5,SM-21 runs a subset while a gate is being worked on.
    # The count line below then says so, and CI's grep for it fails -- which
    # is the point: a subset proves nothing about the rest.
    only = [t for t in os.environ.get("ST_MUT_ONLY", "").split(",") if t]
    muts = [m for m in MUTATIONS if not only or m[0].split(" ", 1)[0] in only]
    # Each mutant is built and run in its own copy of the tree, so they are
    # independent: run them side by side, report them in list order.
    with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 2) as pool:
        results = list(pool.map(
            lambda m: build_and_run_in_copy(root, m[1], m[2], m[3], m[4]), muts))
    for (name, path, old, new, cflags, why), (status, detail) in zip(muts, results):
        if status == "red":
            verdict = f"red -- {detail}"
        elif status == "nobuild":
            holes += 1
            verdict = f"**DID NOT COMPILE -- proves nothing** ({detail})"
        elif status == "anchor":
            holes += 1
            verdict = f"**ANCHOR NOT FOUND EXACTLY ONCE** ({detail})"
        else:
            holes += 1
            verdict = "**STILL PASSES -- HOLE**"
        print(f"{'ok  ' if status == 'red' else 'HOLE'}  {name}: {verdict}")
        tag, rest = name.split(" ", 1)
        report.append(f"| {tag} | {rest} | {verdict.replace('|', '/')} | {why} |")
    report.append("")
    if only:
        report.append(f"SUBSET ({len(muts)} of {len(MUTATIONS)}): {holes} hole(s). Not a result.")
    else:
        report.append(f"All {len(MUTATIONS)} mutations compile and turn the gate red."
                      if holes == 0 else f"**{holes} HOLE(S).**")
    report.append("")
    report.append("What this does not prove: that a scratch sounds or feels right on "
                  "the device, or that the real eMMC keeps up. It proves the gate can "
                  "tell one tape moved by one hand from each of the ways that stops "
                  "being true.")
    if len(sys.argv) > 1:
        with open(sys.argv[1], "w", encoding="utf-8") as fh:
            fh.write("\n".join(report) + "\n")
    print()
    print("\n".join(report[-3:-2]))
    return 1 if holes else 0


if __name__ == "__main__":
    sys.exit(main())
