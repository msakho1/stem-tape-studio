#!/usr/bin/env python3
"""
stemtape_player_stem_scratch_mutations.py -- prove tests/test_stem_scratch_gate.c
goes red when independent stem scratch (st77) stops being ONE stem moved by
ITS fader over its own audio, beside three stems that are exactly ordinary
playback's.

Each mutation edits PRODUCTION SOURCE -- st_stem_scr.h -- or, for the
decisions that live in main.c's own glue, switches the gates' transcription
of that glue (a -D flag; the wiring check pins the real text). Every mutant
must COMPILE and fail for a behavioural reason; one that does not build
proves nothing and is a hole.

The list is the st77 request's own -- fader movement and direction,
stationary behaviour, volume preservation and takeover, independent
displacement, unaffected master playback, release resynchronisation,
ownership switching, loop / reverse / master-scratch composition, storage
starvation protection, control safety -- and the st55 failures the feature
was built not to repeat: jitter taken for a hand, a stem left behind, a
boundary rule that moves a stream, storage starved for the other three.

Usage: stemtape_player_stem_scratch_mutations.py [report.md]
"""

import concurrent.futures
import os
import shutil
import subprocess
import sys
import tempfile

SRC = "firmware/stemtape_player/src"
TESTS = "firmware/stemtape_player/tests"
GATE = f"{TESTS}/test_stem_scratch_gate.c"
DEPS = [f"{SRC}/st_stem_stream.c", f"{SRC}/st_stem_bufmbox.c", f"{SRC}/st_pitch.c",
        f"{SRC}/st_planar.c", f"{SRC}/st_sector_v11.c", f"{SRC}/st_crc32.c",
        f"{SRC}/st_checksum32.c", f"{SRC}/st_fx_ctl.c", f"{SRC}/st_ctl.c",
        f"{SRC}/st_loop.c", f"{SRC}/st_ladder.c", f"{SRC}/st_pwr_hold.c"]
SSCR = f"{SRC}/st_stem_scr.h"

MUTATIONS = [
    # ---- the gesture -------------------------------------------------------
    ("QM-1 one reading past the gate takes a stem", SSCR,
     "\t\t\t} else if (c->cand != (int8_t)idx) {\n",
     "\t\t\t} else if (false) {\n", [],
     "st55's 2.7(a): a single noisy conversion arms a stem. Two consecutive "
     "readings of the same fader are the debounce."),

    ("QM-2 the gate is the size of the rail's jitter", SSCR,
     "#define ST_SSCR_ARM_COUNTS     48\n",
     "#define ST_SSCR_ARM_COUNTS     8\n", [],
     "Jitter is a hand: FUNCTION held with no fader touched detaches a stem."),

    ("QM-3 the owner's reading has no backlash", SSCR,
     "#define ST_SSCR_HYST_COUNTS    8\n",
     "#define ST_SSCR_HYST_COUNTS    0\n", [],
     "A still fader's jitter moves the record: 'stationary fader, stationary "
     "playhead' is lost."),

    ("QM-4 up is backward", SSCR,
     "\t\tconst int32_t d = (int32_t)c->filt - (int32_t)c->filt0;\n",
     "\t\tconst int32_t d = (int32_t)c->filt0 - (int32_t)c->filt;\n", [],
     "WRONG DIRECTION."),

    ("QM-5 FUNCTION coming up does not end the session", SSCR,
     "\tconst bool can = in->function_down && in->stem_song && in->playing && !in->blocked;\n",
     "\tconst bool can = in->stem_song && in->playing && !in->blocked;\n", [],
     "A fader goes on being a record after FUNCTION is released -- and takes "
     "stems with FUNCTION up."),

    ("QM-6 a stopped song's stems can be taken", SSCR,
     "\tconst bool can = in->function_down && in->stem_song && in->playing && !in->blocked;\n",
     "\tconst bool can = in->function_down && in->stem_song && !in->blocked;\n", [],
     "A gesture on a transport that is not turning."),

    ("QM-7 a reversed stem is taken by its fader", SSCR,
     "\t\t\tif (mag < ST_SSCR_ARM_COUNTS || rev) {\n",
     "\t\t\tif (mag < ST_SSCR_ARM_COUNTS) {\n", [],
     "Two transport owners for one stem: independent reverse and the hand."),

    ("QM-8 a FUNCTION press measures from where an earlier press left a fader", SSCR,
     "\tif (in->function_down && !c->prev_fn) {\n",
     "\tif (false) {\n", [],
     "The power hold's own old defect (a baseline surviving across holds), in "
     "this gesture: a volume change made with FUNCTION up takes a stem at the "
     "next FUNCTION press."),

    ("QM-9 a second fader takes the hand from one still moving", SSCR,
     "#define ST_SSCR_SWITCH_STILL_MS 150u\n",
     "#define ST_SSCR_SWITCH_STILL_MS 1u\n", [],
     "COMPETING OWNERS: two faders moving and the stem under the hand changes "
     "with whichever was read last."),

    ("QM-10 the owner's fader is not read on every pass while it moves", None,
     "", "", ["-DSSG_NO_STEER"],
     "The round-robin is left alone: the record follows one reading in four."),

    ("QM-11 nothing else can have the hand", None,
     "", "", ["-DSSG_NOT_BLOCKED"],
     "A Volume button, a Track, PLAY, the rocker: none ends a stem scratch, "
     "and master scratch and the stem scratch are on together."),

    # ---- volume --------------------------------------------------------------
    ("QM-12 a stem let go by FUNCTION is not waiting for its fader", SSCR,
     "\tif (c->owner != ST_SSCR_NONE) {\n\t\tst_sscr_ctl_hold(c, c->owner);\n\t\tout->released = true;\n",
     "\tif (c->owner != ST_SSCR_NONE) {\n\t\tout->released = true;\n", [],
     "THE VOLUME JUMP: FUNCTION up and the stem's volume is wherever the "
     "scratch left its fader."),

    ("QM-13 a stem let go by a second fader is not waiting for its fader", SSCR,
     "\t\t\t\tst_sscr_ctl_hold(c, c->owner);\n\t\t\t\tst_sscr_ctl_take(c, idx, raw, in->now_ms);\n",
     "\t\t\t\tst_sscr_ctl_take(c, idx, raw, in->now_ms);\n", [],
     "The same jump, for the stem that was handed over."),

    ("QM-14 the volume poll ignores the wait", None,
     "", "", ["-DSSG_NO_TAKEOVER"],
     "main.c's side of the same: the fader sets the volume the moment the "
     "ordinary poll runs again."),

    ("QM-15 a waiting volume is never picked up", SSCR,
     "\tif (s == 0 || (c->side[idx] != 0 && s != c->side[idx])) {\n",
     "\tif (false) {\n", [],
     "The fader is dead for good after one scratch."),

    ("QM-16 a fader that crosses its stem's volume between two readings is not picked up", SSCR,
     "\tif (s == 0 || (c->side[idx] != 0 && s != c->side[idx])) {\n",
     "\tif (s == 0) {\n", [],
     "A fast hand never lands inside the window and never gets its fader back."),

    # ---- the voice: where it is and how it moves ----------------------------
    ("QM-17 the stem is taken up at the start of the song", SSCR,
     "\t\tv->pos    = (master_pos > frames - 2u) ? (frames - 2u) : master_pos;\n",
     "\t\tv->pos    = 0u;\n\t\t(void)master_pos;\n", [],
     "Not the master's position: the scratch starts somewhere else in the song."),

    ("QM-18 a count of fader is half the tape", SSCR,
     "#define ST_SSCR_FRAMES_PER_COUNT_Q8 1664\n",
     "#define ST_SSCR_FRAMES_PER_COUNT_Q8 832\n", [],
     "DISPLACEMENT does not set the distance."),

    ("QM-19 the record has no top speed", SSCR,
     "#define ST_SSCR_STEP_MAX            512\n",
     "#define ST_SSCR_STEP_MAX            4096\n", [],
     "More tape a block than one stem's ring can be fed."),

    ("QM-20 the record never runs out of tape in memory", SSCR,
     "\t\tif (v_q8 > cap) {\n\t\t\tv_q8 = cap;\n\t\t\tv->capped = true;\n\t\t} else if (v_q8 < -cap) {\n\t\t\tv_q8 = -cap;\n\t\t\tv->capped = true;\n\t\t}\n",
     "\t\t(void)cap;\n", [],
     "THE RUNWAY CAP: the head is sent past the edge of what is resident and "
     "stops dead on it, instead of easing into it."),

    ("QM-21 the servo has no damping", SSCR,
     "#define ST_SSCR_K2_Q8               164\n",
     "#define ST_SSCR_K2_Q8               0\n", [],
     "The record swings round the fader's position and never comes to rest."),

    ("QM-22 a hand that outruns the record is owed the distance", SSCR,
     "\t\tv->anchor -= err - ST_SSCR_LAG_MAX;     /* the record slips */\n",
     "", [],
     "No slip: the record goes on playing what the hand did long after the "
     "hand has stopped."),

    ("QM-23 pushing at an end of the tape is remembered", SSCR,
     "\t\tv->anchor += v->lo - target;    /* pushing at an end gathers nothing */\n",
     "", [],
     "A fader pushed past the song's or the loop's start has to come all the "
     "way back before the record moves."),

    ("QM-24 a loop does not hold the stem", SSCR,
     "\tif (lp_on && lp_hi > lp_lo + 2u && v->pos >= lp_lo && v->pos < lp_hi) {\n",
     "\tif (false && lp_on && lp_hi > lp_lo) {\n", [],
     "ACTIVE LOOP BOUNDARIES are not respected: the stem is scratched out of "
     "the loop the other three are in."),

    ("QM-25 the ring is never leaned backward", SSCR,
     "\t\tv->request = (b > 0u) ? (b - 1u) * ST_SSCR_BATCH : 0u;\n\t} else if (v->request",
     "\t\tv->request = b * ST_SSCR_BATCH;\n\t} else if (v->request", [],
     "Backward the batch below is never fetched ahead: the stem cannot be "
     "pulled out of the batch it was taken in."),

    ("QM-26 the ring is never leaned forward", SSCR,
     "\t} else if (err >= ST_SSCR_LEAN_FRAMES || v_q8 >= ST_SSCR_LEAN_V_Q8) {\n\t\tv->request = b * ST_SSCR_BATCH;\n",
     "\t} else if (err >= ST_SSCR_LEAN_FRAMES || v_q8 >= ST_SSCR_LEAN_V_Q8) {\n\t\tv->request = (b > 0u) ? (b - 1u) * ST_SSCR_BATCH : 0u;\n", [],
     "...or pushed out of it."),

    ("QM-27 the voice decodes a slot it has not acquired", SSCR,
     "\t\tif (!st_stem_mbox_try_acquire(mb, sec, &slot)) {\n\t\t\treturn false;\n\t\t}\n",
     "\t\tslot = st_stem_mbox_slot_of(sec);\n", [],
     "THE MAILBOX HANDSHAKE skipped: whatever sector is in the slot, or a "
     "buffer mid-rewrite, is played as the stem's audio."),

    # ---- the edges ------------------------------------------------------------
    ("QM-28 a stem at rest keeps sounding", SSCR,
     "\t\t} else if (v->gain > 0) {\n",
     "\t\t} else if (false) {\n", [],
     "A held sample: a DC step into the mixer for as long as the hand rests."),

    ("QM-29 a stem is taken up silent", SSCR,
     "\t\tv->primed = false;\n\t\tv->gain   = 256;\n",
     "\t\tv->primed = false;\n\t\tv->gain   = 0;\n", [],
     "A CUT on the block the stem is taken."),

    ("QM-30 a voice that is let go is cut", SSCR,
     "\t\tv->tail_gain = v->gain;\n",
     "\t\tv->tail_gain = 0;\n", [],
     "A CUT on the block FUNCTION comes up."),

    ("QM-31 a stem coming back is cut in", SSCR,
     "\t\tv->in_gain[k & 3u] = 0;\n",
     "\t\tv->in_gain[k & 3u] = 256;\n", [],
     "A CUT on the block the stem rejoins."),

    # ---- the transport's side --------------------------------------------------
    ("QM-32 the transport waits for the stem under the hand", None,
     "", "", ["-DTG_SSCR_WAITS_FOR_ABSENT"],
     "main.c hands the policy the stem's own residency: the other three stall "
     "for a stem that is not late, only elsewhere."),

    ("QM-33 a stem under a hand keeps the song running with nothing else in memory", SSCR,
     "\t\tres_pol[k] = (others == 0u) || any;\n",
     "\t\tres_pol[k] = true;\n", [],
     "An absent stem counts as resident whatever the others are: the song "
     "runs on in silence instead of waiting for its storage."),

    ("QM-34 a stem comes back the moment its sector is there", SSCR,
     "#define ST_SSCR_REJOIN_AHEAD 2u\n",
     "#define ST_SSCR_REJOIN_AHEAD 0u\n", [],
     "It rejoins on one sector, is late at the next boundary as an ORDINARY "
     "stem, and the other three stall for it."),

    ("QM-35 a stem let go never comes back", SSCR,
     "\tif ((v->rejoin_mask & bit) != 0u) {\n\t\tv->rejoin_mask &= (uint8_t)~bit;\n",
     "\tif (false) {\n\t\tv->rejoin_mask &= (uint8_t)~bit;\n", [],
     "st55's 2.7(b): the stem that was scratched is silent for good."),

    ("QM-36 an absent stem is recorded as starving", SSCR,
     "\t\t\tst_stream_sector_ready(&s[k], st_stream_required_sector(&s[k]));\n",
     "\t\t\t(void)s;\n", [],
     "An underrun episode per scratch in the counter storage health is read "
     "from."),

    ("QM-37 the commit's stand-in residency is left standing", SSCR,
     "\t\t\tst_stream_drop_sector(&s[k]);\n",
     "\t\t\t(void)s;\n", [],
     "A stream says it holds a sector nobody acquired: the next adopt decodes "
     "whatever ring slot that stem used last."),

    ("QM-38 a stem stays detached under a master scratch", None,
     "", "", ["-DTG_SSCR_UNDER_MASTER"],
     "TWO TRANSPORT OWNERS: the rocker moves four stems and the fader moves "
     "one of them somewhere else."),

    ("QM-39 a reversed stem's voice is not let go", SSCR,
     "\tconst bool want = on && allow && frames >= 4u && sector_count != 0u &&\n\t\t\t  (reversed & (1u << stem)) == 0u;\n",
     "\tconst bool want = on && allow && frames >= 4u && sector_count != 0u &&\n\t\t\t  (reversed & (1u << stem)) != 0xFFFFu;\n", [],
     "The audio thread's own half of 'a reversed stem is never detached', "
     "independent of the gesture's."),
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
    for path in (SSCR, GATE):
        if not os.path.exists(os.path.join(root, path)):
            print(f"FATAL: {path} not found (run from the repository root)", file=sys.stderr)
            return 1
    base, detail = build_and_run_in_copy(root, None, "", "", [])
    if base != "green":
        print(f"FATAL: the unmutated gate is not green: {detail}", file=sys.stderr)
        return 1
    print(f"baseline: {detail}")
    report = ["# Independent stem scratch (st77): mutation results", "",
              f"Baseline (unmutated): `{detail}`", "",
              "| # | Mutation | Result | What it re-introduces |", "|---|---|---|---|"]
    holes = 0
    # ST_MUT_ONLY=QM-5,QM-21 runs a subset while a gate is being worked on.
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
    report.append("What this does not prove: that a stem scratch sounds or feels "
                  "right on the device, that the fader rail is as quiet as the "
                  "thresholds assume, or that the real eMMC keeps up. It proves the "
                  "gate can tell one stem moved by its fader, beside three stems left "
                  "alone, from each of the ways that stops being true.")
    if len(sys.argv) > 1:
        with open(sys.argv[1], "w", encoding="utf-8") as fh:
            fh.write("\n".join(report) + "\n")
    print()
    print("\n".join(report[-3:-2]))
    return 1 if holes else 0


if __name__ == "__main__":
    sys.exit(main())
