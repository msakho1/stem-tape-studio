#!/usr/bin/env python3
"""
stemtape_player_mash_mutations.py -- prove tests/test_mash_gate.c goes red when
a stem-based transition (st83) matches the wrong tempo, lands a stem in the
wrong place, switches it where it can be heard, plays one song's audio as
another's, or stops following the clock.

Each mutation edits PRODUCTION SOURCE (st_mash.h, st_mash_gest.h,
st_stem_bufmbox.c, st_rs_cursor.h, st_transport.h), except the one that makes
the gate's storage model file a late read under the wrong generation, which is
a property of how main.c's streamer publishes and is pinned there by the
wiring check. Every mutant must COMPILE and fail for a behavioural reason; one
that does not build proves nothing and is a hole.

Usage: stemtape_player_mash_mutations.py [report.md]
"""

import os
import shutil
import subprocess
import sys
import tempfile

SRC = "firmware/stemtape_player/src"
TESTS = "firmware/stemtape_player/tests"
GATE = f"{TESTS}/test_mash_gate.c"
DEPS = [f"{SRC}/st_stem_stream.c", f"{SRC}/st_stem_bufmbox.c", f"{SRC}/st_planar.c",
        f"{SRC}/st_sector_v11.c", f"{SRC}/st_crc32.c", f"{SRC}/st_checksum32.c",
        f"{SRC}/st_pitch.c"]
PITCH = f"{SRC}/st_pitch.c"
MASH = f"{SRC}/st_mash.h"
GEST = f"{SRC}/st_mash_gest.h"
MBOX = f"{SRC}/st_stem_bufmbox.c"
CURSOR = f"{SRC}/st_rs_cursor.h"
XPORT = f"{SRC}/st_transport.h"

MUTATIONS = [
    # ---- the tempo match ---------------------------------------------------
    ("MA-1 only the matched octave is tried", MASH,
     "\tstatic const int8_t octaves[3] = { 0, 1, -1 };\n",
     "\tstatic const int8_t octaves[3] = { 0, 0, 0 };\n", [],
     "No half time, no double time: 70 -> 140 is refused, or played an octave "
     "away from its own speed."),
    ("MA-2 the ceiling is not part of the envelope", MASH,
     "\t\tif (mul < ST_MASH_MUL_MIN_Q16 || mul > ceil_q16) {\n",
     "\t\tif (mul < ST_MASH_MUL_MIN_Q16 || mul > 4u * (uint64_t)ceil_q16) {\n", [],
     "A transition is armed that asks the tape to be read faster than it can be."),
    ("MA-3 any tempo that is not zero is a tempo", MASH,
     "\treturn s->bpm_q8 >= ST_MASH_BPM_MIN_Q8 && s->bpm_q8 <= ST_MASH_BPM_MAX_Q8;\n",
     "\treturn s->bpm_q8 != 0u;\n", [],
     "A field that was filled in wrongly is matched against as if it were music."),
    ("MA-4 the faster octave wins a tie of fit", MASH,
     "\t\tif (dev < best_dev) {\n", "\t\tif (dev > 0u) {\n", [],
     "The LAST octave inside the envelope is taken rather than the one nearest "
     "the song's own speed."),
    # ---- the map -----------------------------------------------------------
    ("MA-5 the incoming song is entered at its frame 0, not its downbeat", MASH,
     "\tm->anchor[to_deck]   = (int32_t)to->downbeat_frame;\n",
     "\tm->anchor[to_deck]   = (int32_t)(to->downbeat_frame & 0u);\n", [],
     "The two songs are a pickup apart: bars do not land on bars."),
    ("MA-6 the outgoing song is anchored where it was armed, not on its bar line", MASH,
     "\tm->anchor[from_deck] = st_mash_bar_at(from, pos_from, sample_rate);\n",
     "\tm->anchor[from_deck] = (int32_t)pos_from + (int32_t)(from->bpm_q8 & 0u) + (int32_t)(sample_rate & 0u);\n", [],
     "The incoming downbeat falls wherever the finger did."),
    ("MA-7 the map is rounded to whole frames of the other song", MASH,
     "\tconst int64_t part = (lo * k) >> 28;\n",
     "\tconst int64_t part = ((lo & 0) * k) >> 28;\n", [],
     "A slaved lane is steered at a target that steps by a frame: it is never "
     "within a tenth of a frame of where the clock is."),
    # ---- the transition's shape -------------------------------------------
    ("MA-8 the stems cross in lane order", MASH,
     "#define ST_MASH_STEP_OF_INIT { 3u, 0u, 1u, 2u }\n",
     "#define ST_MASH_STEP_OF_INIT { 0u, 1u, 2u, 3u }\n", [],
     "Vocals first, instruments last: not the order that was asked for."),
    ("MA-9 a lane is switched as soon as it should be on the other song", MASH,
     "\t\tif (m->lane_deck[k] != want && now == 0u && was == 0u) {\n",
     "\t\tif (m->lane_deck[k] != want) {\n", [],
     "THE SWITCH IS HEARD: the source changes under an open stem."),
    ("MA-10 a switched lane opens without waiting for its audio", MASH,
     "\t\tif (m->lane_deck[k] != want || m->lane_wait[k] != 0u) {\n\t\t\ttarget = 0u;\n",
     "\t\tif (m->lane_deck[k] != want) {\n\t\t\ttarget = 0u;\n", [],
     "The stem opens on silence and the audio arrives part way up the fade."),
    ("MA-11 a completion does not wait for the stems to be open", MASH,
     "\t\tif (m->lane_deck[k] != deck || m->open[k] != ST_MASH_OPEN_FULL ||\n"
     "\t\t    m->lane_wait[k] != 0u) {\n",
     "\t\tif (m->lane_deck[k] != deck) {\n", [],
     "The transition ends with a stem still half closed, and nothing left to open it."),
    ("MA-12 completing puts the song back at its own tempo", MASH,
     "\tm->home   = (uint8_t)deck;\n\tm->active = false;\n",
     "\tm->home   = (uint8_t)deck;\n\tm->mul_q16[deck] = ST_RS_ONE;\n\tm->active = false;\n", [],
     "A JUMP OF TEMPO AND PITCH at the end of every transition."),
    # ---- where a switched lane lands --------------------------------------
    ("MA-13 a lane crossing to the other song starts it from the top", MASH,
     "\t\tx = st_mash_map_q16(&m->map, d, st_mash_spell(s[*tr].song_frame, frac[*tr], xdir));\n"
     "\t\tst_mash_unspell(x, xdir, &p, &f);\n",
     "\t\tx = 0;\n\t\tst_mash_unspell(x, xdir, &p, &f);\n", [],
     "The incoming stem restarts instead of joining its song where it has got to."),
    ("MA-14 a lane coming back restarts its song", MASH,
     "\t\tp = (int64_t)s[*tr].song_frame;\n\t\tf = frac[*tr];\n",
     "\t\tp = 0;\n\t\tf = 0u;\n", [],
     "TRANSITIONING BACKWARD RESTARTS the outgoing stem instead of restoring it."),
    ("MA-15 a switch leaves the ring's generation alone", MASH,
     "\tst_stem_mbox_switch_source(&mb[k], at / ST11_FRAMES_PER_SECTOR);\n",
     "\tst_stem_mbox_set_requested_sector(&mb[k], at / ST11_FRAMES_PER_SECTOR);\n", [],
     "WRONG-SONG AUDIO: what the ring holds of the old song is played as the new."),
    # ---- following the clock ----------------------------------------------
    ("MA-16 a slaved lane is never re-placed, only steered", MASH,
     "\t\tif (m->lane_off[k] != 0u || (int)m->lane_dir[k] != xdir ||\n"
     "\t\t    err > ST_MASH_TOL_Q16 || err < -ST_MASH_TOL_Q16) {\n",
     "\t\tif (m->lane_off[k] != 0u || (int)m->lane_dir[k] != xdir) {\n", [],
     "A loop wrap or a seek of the clock leaves the other song where it was."),
    ("MA-17 the servo is off", MASH,
     "\t\t\t\tconst int32_t corr = m->lane_err[k] / (1 << ST_MASH_SERVO_SHIFT);\n",
     "\t\t\t\tconst int32_t corr = 0;\n", [],
     "The two songs drift apart by rounding, a frame at a time."),
    ("MA-18 the servo steers the wrong way going backward", MASH,
     "\t\t\t\tint32_t c = (xdir < 0) ? -corr : corr;\n",
     "\t\t\t\tint32_t c = corr;\n", [],
     "Under a hand taking the tape back, the correction pushes the lane away."),
    ("MA-19 a foreign lane reads forward whichever way the tape goes", MASH,
     "\t\t\tif (xdir < 0) {\n\t\t\t\tdirs[k] = -1;\n",
     "\t\t\tif (xdir < 0) {\n\t\t\t\tdirs[k] = 1;\n", [],
     "Backward under the hand, the incoming stems play forward from a place "
     "that is moving backward."),
    ("MA-20 a starved lane stops where it starved", MASH,
     "\t\tif (m->lane_off[k] != 0u || !st_mash_live(&s[k])) {\n\t\t\tcontinue;\n\t\t}\n"
     "\t\tif (!resident[k] && !quiet[k]) {\n",
     "\t\tif (m->lane_off[k] != 0u || !st_mash_live(&s[k]) || !resident[k]) {\n\t\t\tcontinue;\n\t\t}\n"
     "\t\tif (!resident[k] && !quiet[k]) {\n", [],
     "A stem that missed its audio falls behind its song by as long as it was missing."),
    ("MA-21 the slaved lanes are each placed on their own", MASH,
     "\t\tif (lead != ST_MASH_STEMS) {\n",
     "\t\tif (lead != ST_MASH_STEMS && lead > k) {\n", [],
     "Two stems of one song a fraction of a frame apart -- and two cursor walks "
     "where one would do."),
    # ---- the clock ---------------------------------------------------------
    ("MA-22 any forward lane may be the master", MASH,
     "\t\tif (k != leaving && !s[k].reverse && m->lane_deck[k] == m->clock) {\n",
     "\t\tif (k != leaving && !s[k].reverse) {\n", [],
     "The master becomes a lane of the other song without the clock going with it."),
    ("MA-23 the performer's rate is not held to the envelope", MASH,
     "\treturn (rate_q16 > cap) ? cap : rate_q16;\n",
     "\treturn (rate_q16 > cap) ? rate_q16 : rate_q16;\n", [],
     "With the pitch at its ceiling the faster song is read above what the tape sustains."),
    ("MA-24 the loop window is not carried into the other song", MASH,
     "\tif (!m->active || deck == ctl) {\n\t\t*lo = lp_lo;\n",
     "\tif (!m->active || deck == ctl || deck != ctl) {\n\t\t*lo = lp_lo;\n", [],
     "With the clock on the other song a loop is taken as that song's frames: "
     "the wrong bars, or none."),
    # ---- the ring ----------------------------------------------------------
    ("MA-25 a switch does not move the generation", MBOX,
     "\t\t\t (int32_t)(((gen + 1u) % ST_STEM_MBOX_GENS) * ST_STEM_MBOX_GEN_SPAN));\n",
     "\t\t\t (int32_t)(gen * ST_STEM_MBOX_GEN_SPAN));\n", [],
     "Everything the ring held of the old song is still acquirable as the new."),
    ("MA-26 acquire looks at the sector number alone", MBOX,
     "\tconst int32_t key = st_stem_mbox_key(mb, needed_sector);\n",
     "\tconst int32_t key = (int32_t)needed_sector;\n", [],
     "After a switch the consumer can acquire nothing at all, or the old song."),
    ("MA-27 a late read is filed under the stem's current source", None, "", "",
     ["-DMG_WRONG_GEN"],
     "THE RACE THE GENERATION CLOSES: a read made for the old song, landing "
     "after the switch, is played as the same-numbered sector of the new one."),
    ("MA-33 with the pitch at zero the cursors are reset every block", None, "", "",
     ["-DMG_UNITY_DROP_ALWAYS"],
     "st82's 'back at exact unity' reset, left as it was: with a song at a "
     "matched tempo every lane's fraction and carried frame is thrown away every "
     "5 ms for as long as the pitch sits at zero. (The condition is main.c's; "
     "the wiring check pins it there and in the gate.)"),
    # ---- the renderer and the transport -----------------------------------
    ("MA-28 every lane walks at the master's rate", CURSOR,
     "\t\tf0 = frac[lead] + rate[lead];\n",
     "\t\tf0 = frac[lead] + rate[0];\n", [],
     "The incoming stems are not played at the matched tempo."),
    ("MA-29 the transport commits a foreign lane as one of its own", XPORT,
     "\t\tif (s[k].foreign) {\n\t\t\tcontinue;       /* st83: st_mash_lane_commit() moves this lane */\n\t\t}\n",
     "", [],
     "A lane of the other song is moved twice a run."),
    ("MA-30 the transport wraps a foreign lane with its own", XPORT,
     "\t\tif (s[k].foreign) {\n\t\t\tcontinue;       /* st83: st_mash_lane_backstop() */\n\t\t}\n",
     "", [],
     "A reversed lane of the other song is sent to a frame of the wrong song."),
    # ---- one stem under a hand (st77), in a mashup -------------------------
    ("MA-34 a stem under a hand is waited for like any other", MASH,
     "\t\tm->lane_res[k] = (resident[k] || quiet[k]) ? 1u : 0u;\n",
     "\t\tm->lane_res[k] = resident[k] ? 1u : 0u;\n", [],
     "A DEFECT THIS GATE FOUND: a stem that changes song while it is being "
     "scratched stays shut -- silent under the hand -- until it is let go, because "
     "the lane it is waiting for is silent on purpose."),
    ("MA-35 a hand on the other song's stem is given the clock's tape", None, "", "",
     ["-DMG_SCR_CLOCK_TAPE"],
     "The voice is put down at the clock's position, in a ring that holds the "
     "other song: the wrong place in the right song, or past its end. (The "
     "condition is main.c's; the wiring check pins it there and in the gate.)"),
    ("MA-36 a stem that changes song under the hand keeps the old tape", None, "", "",
     ["-DMG_SCR_KEEPS_OLD_TAPE"],
     "The voice goes on reading at the old song's position in a ring that is "
     "being refilled with the new one. (main.c's; pinned likewise.)"),
    # ---- st84: the two-cursor walk ----------------------------------------
    ("MA-37 the two cursors share one fraction", CURSOR,
     "\treturn p->frac[p->set[sp]];\n",
     "\treturn p->frac[p->set[sp] & 0u];\n", [],
     "The incoming stems are blended with the outgoing song's fraction: a "
     "buzz at the difference of the two rates."),
    ("MA-38 the second cursor reads at the first one's index", CURSOR,
     "\t\tst_pl_decode_stem_inline(grp[sp], p->ix[p->set[sp]],\n",
     "\t\tst_pl_decode_stem_inline(grp[sp], p->ix[0],\n", [],
     "The incoming song's stems are read at the outgoing song's place in the sector."),
    ("MA-39 the second cursor is walked at the first one's rate", CURSOR,
     "\t\tuint32_t f0 = p->frac[s] + p->rate[s];\n",
     "\t\tuint32_t f0 = p->frac[s] + p->rate[0];\n", [],
     "Both songs at one speed: the tempo match is gone."),
    ("MA-40 a step of two frames keeps the frame at the cursor as the one behind", CURSOR,
     "\t\t\t\tif (pidx == p->ix[s]) {\n\t\t\t\t\tfor (j = 0u; j < p->n[s]; j++) {",
     "\t\t\t\tif (pidx == p->ix[s] || pidx != p->ix[s]) {\n\t\t\t\t\tfor (j = 0u; j < p->n[s]; j++) {", [],
     "Above 1x the interpolator blends from the wrong frame on every double step."),
    ("MA-41 the walk does not publish the second cursor's source count", CURSOR,
     "\t\tused_out[sp] = (p->cur[s] > p->avail[s]) ? p->avail[s] : p->cur[s];\n",
     "\t\tused_out[sp] = (p->cur[0] > p->avail[0]) ? p->avail[0] : p->cur[0];\n", [],
     "The incoming song's heads are advanced by the outgoing song's count: drift, then a re-placement every block."),
    ("MA-42 three cursors are taken for a pair", CURSOR,
     "\t\tif (s == 2u) {\n\t\t\treturn false;\n\t\t}\n",
     "\t\tif (s == 2u) {\n\t\t\ts = 1u;\n\t\t}\n", [],
     "A reversed stem in a mashup is rendered from another lane's cursor."),
    ("MA-56 a two-cursor run is never primed", None, "", "",
     ["-DMG_PAIR_NEVER_PRIMES"],
     "After a seek, a switch or a wrap the first frames of the run are blended "
     "from a frame of somewhere else. (main.c primes once a run; pinned.)"),
    # ---- st84: a song runs out in a mashup --------------------------------
    ("MA-43 the clock's song ending ends playback (st83)", None, "", "",
     ["-DMG_CLOCK_END_IS_THE_END"],
     "THE HARDWARE DEFECT: the outgoing song's last frame stops the transport "
     "with the incoming song's stems in full flight. (The call is main.c's; "
     "the wiring check pins it there and in the gate.)"),
    ("MA-44 the end of playback leaves two songs on the lanes (st83)", None, "", "",
     ["-DMG_END_LEAVES_TWO_SONGS"],
     "After the end, PLAY rewinds four heads on two different songs with a "
     "transition still in progress."),
    ("MA-45 the stems of the song that ended are left one frame past its end", MASH,
     "\t\t(void)st_stream_seek(&s[k], s[k].frames - 1u);\n\t\tm->lane_off[k] = 1u;\n",
     "\t\tm->lane_off[k] = 1u;\n", [],
     "A head at `frames` is what 'the song has ended' means to the transport: "
     "every block after it rewinds all four heads to the start."),
    ("MA-46 a parked stem of the other song may take the clock", MASH,
     "\t\tif (s[k].foreign && !s[k].reverse && m->lane_off[k] == 0u && st_mash_live(&s[k])) {\n\t\t\tnm = k;",
     "\t\tif (s[k].foreign && !s[k].reverse && st_mash_live(&s[k])) {\n\t\t\tnm = k;", [],
     "The clock is handed to a song that has itself run out: playback 'goes "
     "on' with nothing playing and no end."),
    # ---- st84: the stem in flight finishes --------------------------------
    ("MA-47 the rocker let go leaves the stem where it is (st83)", GEST,
     "\t\tif (g->coast_dir == 0 || part == 0u) {\n",
     "\t\tif (g->coast_dir == 0 || part == 0u || part != 0u) {\n", [],
     "THE HARDWARE DEFECT: a stem let go part way across stays filtered -- "
     "muffled, or silent -- for as long as the performer waits."),
    ("MA-48 a stem only just started is sent across all the same", GEST,
     "\t\t\tif (gone < (ST_MASH_COMMIT << 8)) {\n",
     "\t\t\tif (gone == UINT32_MAX) {\n", [],
     "Letting go a moment late at the end of one stem sends the next."),
    ("MA-49 the finishing stem runs on past its own boundary", GEST,
     "\t\t\tg->pos_q16 = (one - part <= step) ? (g->pos_q16 - part + one)\n",
     "\t\t\tg->pos_q16 = (one - part <= 0u) ? (g->pos_q16 - part + one)\n", [],
     "One press sends every remaining stem."),
    # ---- st84: the pitch of a song that was matched -----------------------
    ("MA-50 the pitch ceiling is on the performer's rate (st83)", PITCH,
     "\tif (mul == ST_PITCH_ONE && mul_max == ST_PITCH_ONE && ovr_rate == 0u) {\n",
     "\tif (ovr_rate == 0u || ovr_rate != 0u) {\n", [],
     "THE HARDWARE DEFECT: a song matched 4 semitones down can be taken "
     "further down and no higher than -1.5."),
    ("MA-51 a step from an off-grid tempo is a whole half-semitone", PITCH,
     "\tj = (halves > 0 || on) ? (lo + halves) : (lo + halves + 1);\n",
     "\tj = (halves > 0) ? (lo + halves + (on ? 0 : 1)) : (lo + halves + (on ? 0 : 1));\n", [],
     "The first step up skips the grid point next to the matched tempo."),
    ("MA-52 with two songs the ceiling is on the one being pitched", PITCH,
     "\t\t       (uint64_t)k_pitch_q16[j - ST_PITCH_MIN_HALF] * mul_max >\n",
     "\t\t       (uint64_t)k_pitch_q16[j - ST_PITCH_MIN_HALF] * mul >\n", [],
     "The faster song is asked for more than the tape can be read at, and "
     "the transport slows both to hold it back."),
    ("MA-53 a step that states the song's rate does not say so", PITCH,
     "\t\tp->ovr = (((seq + 1u) & 0xFFu) << ST_PITCH_OVR_FOLD_SHIFT) | target;\n",
     "\t\tp->ovr = (seq << ST_PITCH_OVR_FOLD_SHIFT) | target;\n", [],
     "The rate is the table's and the matched multiplier is still applied "
     "under it: every step lands 3.86 semitones flat."),
    ("MA-54 the rate is stated outright and the multiplier stays", None, "", "",
     ["-DMG_FOLD_KEEPS_MUL"],
     "The same, from the audio thread's side. (main.c's; pinned.)"),
    ("MA-55 a transition is matched as if the pitch were at zero (st83)", None, "", "",
     ["-DMG_ARM_CEIL_IGNORES_PITCH"],
     "Armed with the pitch up, the incoming song would be read past the "
     "ceiling -- so the transport slows BOTH songs the moment it is armed."),
    # ---- the gestures ------------------------------------------------------
    ("MA-31 a rocker click moves the transition", GEST,
     "\tif (g->rk_moving == 0u && (uint32_t)(now_ms - g->rk_t0) >= ST_MASH_ROCKER_HOLD_MS) {\n",
     "\tif (g->rk_moving == 0u && (uint32_t)(now_ms - g->rk_t0) >= 1u) {\n", [],
     "THE PITCH CLICK IS TAKEN AWAY: every click withdraws itself and moves the transition."),
    ("MA-32 a rocker nobody is watching goes on moving it", GEST,
     "\tif (g->rk_dir != 0 && (uint32_t)(now_ms - g->rk_seen) > ST_MASH_ROCKER_STALE_MS) {\n",
     "\tif (g->rk_dir != 0 && (uint32_t)(now_ms - g->rk_seen) > 0x7FFFFFFFu) {\n", [],
     "Pressing FUNCTION in the middle of a move leaves the transition running on its own."),
]


def build_and_run(root, cflags):
    binp = os.path.join(root, "tg")
    cc = subprocess.run(
        ["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", f"-I{SRC}", f"-I{TESTS}",
         *cflags, *DEPS, GATE, "-o", binp, "-lm"],
        capture_output=True, text=True, cwd=root)
    if cc.returncode != 0:
        err = [ln for ln in cc.stderr.strip().split("\n") if "error" in ln]
        return "nobuild", (err[0] if err else cc.stderr.strip().split("\n")[0])
    try:
        run = subprocess.run([binp], capture_output=True, text=True, cwd=root, timeout=240)
    except subprocess.TimeoutExpired:
        return "red", "did not terminate within 900 s"
    fails = [ln.strip() for ln in run.stdout.split("\n") if ln.strip().startswith("FAIL")]
    tail = run.stdout.strip().split("\n")[-1] if run.stdout.strip() else ""
    if run.returncode == 0:
        passed = [ln for ln in run.stdout.split("\n") if "PASSED" in ln]
        return "green", (passed[0] if passed else tail)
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
    for path in (MASH, GEST, MBOX, CURSOR, XPORT, PITCH, GATE):
        if not os.path.exists(os.path.join(root, path)):
            print(f"FATAL: {path} not found (run from the repository root)", file=sys.stderr)
            return 1
    base, detail = build_and_run_in_copy(root, None, "", "", [])
    if base != "green":
        print(f"FATAL: the unmutated gate is not green: {detail}", file=sys.stderr)
        return 1
    print(f"baseline: {detail}")
    report = ["# Stem-based transitions: mutation results", "",
              f"Baseline (unmutated): `{detail}`", "",
              "| # | Mutation | Result | What it re-introduces |", "|---|---|---|---|"]
    holes = 0
    for name, path, old, new, cflags, why in MUTATIONS:
        status, detail = build_and_run_in_copy(root, path, old, new, cflags)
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
    report.append(f"All {len(MUTATIONS)} mutations compile and turn the gate red."
                  if holes == 0 else f"**{holes} HOLE(S).**")
    if len(sys.argv) > 1:
        with open(sys.argv[1], "w", encoding="utf-8") as fh:
            fh.write("\n".join(report) + "\n")
    print()
    print("\n".join(report[-1:]))
    return 1 if holes else 0


if __name__ == "__main__":
    sys.exit(main())
