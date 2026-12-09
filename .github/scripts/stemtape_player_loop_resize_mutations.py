#!/usr/bin/env python3
"""
stemtape_player_loop_resize_mutations.py -- prove
tests/test_loop_resize_gate.c goes red when a loop resized with the buttons
stops counting presses, moves, or stops playing (st71).

Each mutation edits PRODUCTION SOURCE. Every mutant
must COMPILE and fail for a behavioural reason; one that does not build
proves nothing and is a hole.

Usage: stemtape_player_loop_resize_mutations.py [report.md]
"""

import os
import shutil
import subprocess
import sys
import tempfile

SRC = "firmware/stemtape_player/src"
TESTS = "firmware/stemtape_player/tests"
GATE = f"{TESTS}/test_loop_resize_gate.c"
DEPS = [f"{SRC}/st_stem_stream.c", f"{SRC}/st_stem_bufmbox.c", f"{SRC}/st_pitch.c",
        f"{SRC}/st_planar.c", f"{SRC}/st_sector_v11.c", f"{SRC}/st_crc32.c",
        f"{SRC}/st_checksum32.c", f"{SRC}/st_fx_ctl.c", f"{SRC}/st_ctl.c",
        f"{SRC}/st_loop.c", f"{SRC}/st_ladder.c"]
FXC = f"{SRC}/st_fx_ctl.c"
CTL = f"{SRC}/st_ctl.c"
PASS = f"{SRC}/st_ctl_pass.h"
STREAM = f"{SRC}/st_stem_stream.c"
ROUTE = f"{SRC}/st_vol_route.h"
LOOP = f"{SRC}/st_loop.c"
XPORT = f"{SRC}/st_transport.h"

MUTATIONS = [
    ("LR-1 a press held past the chord window is left to the rail (st68..st70)", ROUTE,
     "\tr->loop_claim = true;\n\treturn fire_minus ? -1 : 1;\n",
     "\tr->loop_claim = true;\n\tif (r->deb != VOL_NONE) {\n\t\treturn 0;\n\t}\n\treturn fire_minus ? -1 : 1;\n", [],
     "THE DEAD ZONE: every press longer than the chord window resizes nothing "
     "(with st71's claim on the rail; st70 lost the 130..220 ms ones)."),

    ("LR-2 a held press is counted off the rail as well", ROUTE,
     "\tif (r->loop_claim) {\n\t\treturn 0;\n\t}\n\treturn (vraw == VOL_DOWN)",
     "\tif (r->loop_claim && r->deb == (enum vol_btn)99) {\n\t\treturn 0;\n\t}\n\treturn (vraw == VOL_DOWN)", [],
     "A hold moves two divisions: one for the fire, one for the level."),

    ("LR-3 Volume + shortens and Volume - lengthens", LOOP,
     "\t\tif (in->vol_plus_edge && l->length_index + 1u < ST_LOOP_LEN_COUNT) {\n\t\t\tl->length_index++;          /* longer */\n\t\t}\n\t\tif (in->vol_minus_edge && l->length_index > 0u) {\n\t\t\tl->length_index--;          /* shorter */\n\t\t}\n",
     "\t\tif (in->vol_minus_edge && l->length_index + 1u < ST_LOOP_LEN_COUNT) {\n\t\t\tl->length_index++;          /* longer */\n\t\t}\n\t\tif (in->vol_plus_edge && l->length_index > 0u) {\n\t\t\tl->length_index--;          /* shorter */\n\t\t}\n", [],
     "Wrong resize direction."),

    ("LR-4 the division wraps round instead of clamping", LOOP,
     "\t\tif (in->vol_minus_edge && l->length_index > 0u) {\n\t\t\tl->length_index--;          /* shorter */\n\t\t}\n",
     "\t\tif (in->vol_minus_edge) {\n\t\t\tl->length_index = (uint8_t)((l->length_index + ST_LOOP_LEN_COUNT - 1u) % ST_LOOP_LEN_COUNT);\n\t\t}\n", [],
     "Wrong subdivision state: one press too many at 1/8 bar lands on a whole "
     "bar, and three down / three up no longer returns."),

    ("LR-5 a resize re-anchors the loop at the playhead", LOOP,
     "\t\tif (l->length_index != before) {\n\t\t\t/* start_frame is deliberately NOT recomputed here. */\n",
     "\t\tif (l->length_index != before) {\n\t\t\tl->start_frame = in->song_frame;\n", [],
     "LOOP-ANCHOR DISPLACEMENT: resizing moves the loop to wherever the song "
     "has got to."),

    ("LR-6 the next loop period may lie beyond the end of the song (st67..st70)", XPORT,
     "\t\treturn (end > tr->frames && tr->frames > lp_lo) ? tr->frames : end;\n",
     "\t\treturn end;\n", [],
     "UNEXPECTED TERMINATION: the head parks at the end of the song inside an "
     "active loop; all four stems silent until PLAY."),

    ("LR-7 a reversed head that leaves the loop's start is sent back to the start", XPORT,
     "\t\t\t\twrapped = st_stream_seek(&s[k], lp_hi - 1u);\n",
     "\t\t\t\twrapped = st_stream_seek(&s[k], lp_lo);\n", [],
     "INVALID REVERSE-HEAD HANDLING: the reversed stem repeats the loop's first "
     "frame run after run -- a buzz at the run rate, and a run per frame."),

    ("LR-8 a reversed head that runs off the front of the loop is never wrapped", XPORT,
     "\t\t\tif (s[k].song_frame < lp_lo && lp_hi > lp_lo) {\n",
     "\t\t\tif (s[k].song_frame < lp_lo && lp_hi <= lp_lo) {\n", [],
     "The reversed stem leaves the loop and plays the song backwards to its "
     "start."),

    ("LR-9 the loop's exit press is also a transport tap", CTL,
     "\t\tc->play_hold_spent = true;    /* the exit press is not a tap */\n", "", [],
     "UNEXPECTED TERMINATION: releasing a latched loop with PLAY also pauses."),

    ("LR-10 the target walk takes FUNCTION + Volume from a running loop (st68)", FXC,
     "\tif (in->loop_owns_volume) {\n\t\treturn;\n\t}\n\tif (!out->vol_minus_fire && !out->vol_plus_fire) {\n\t\treturn;\n\t}\n\t/* The volume press belongs",
     "\tif (!out->vol_minus_fire && !out->vol_plus_fire) {\n\t\treturn;\n\t}\n\t/* The volume press belongs", [],
     "GESTURE LEAKAGE: with the overlay open a resize press walks the FX target "
     "and the loop does not change."),

    ("LR-11 the parameter gesture takes Volume from a running loop", FXC,
     "\tconst bool mine = held != 0u && !in->function_down && !in->loop_owns_volume;\n",
     "\tconst bool mine = held != 0u && !in->function_down;\n", [],
     "GESTURE LEAKAGE, the other way: handled by the composition gate's own "
     "cases; here it shows as lost resizes only if an effect is held."),

    ("LR-12 the dispatcher ignores the overlay's fire", CTL,
     "\tif (ve == 0 && in->vol_tap_dir != 0 && st_loop_active(&c->loop) &&\n",
     "\tif (ve == 0 && in->vol_tap_dir == 99 && st_loop_active(&c->loop) &&\n", [],
     "No press resizes."),

    # ------------------------------------------------------------ st82
    # THE LOOP ANCHOR. LR-13 and LR-16 are st81, exactly; the rest are the
    # ways the correction itself could be wrong.
    ("LR-13 a head past a shortened loop's end finishes the period it is in "
     "(st67..st81)", None, "", "", ["-DTG_NO_LOOP_ANCHOR"],
     "WHAT WAS REPORTED FROM THE DEVICE. TRANSCRIPTION (tests/test_transport_gate.c's "
     "audio block, which is main.c's): shortened behind the head, the loop goes on "
     "playing a slice of the song chosen by where the playhead was -- outside the "
     "window, for up to a whole new length -- before it goes to its start."),

    ("LR-14 the head is brought back to a frame worked out from the playhead", XPORT,
     "\t*jump_to   = lp_lo;\n\t*pend      = kind;\n\t*seam_lo   = lp_lo;\n\t*seam_hi   = at;\n",
     "\t*jump_to   = lp_lo + (pos - lp_lo) % (lp_hi - lp_lo);\n\t*pend      = kind;\n"
     "\t*seam_lo   = lp_lo;\n\t*seam_hi   = at;\n", [],
     "Inside the window, but re-anchored: where the loop is heard to begin "
     "depends on where the playhead was when the button was pressed."),

    ("LR-15 engaging a loop brings the head back as a resize does", XPORT,
     "\tif (!lp_on || entry_lap || *pend != 0u || !st_xport_ordinary(tr) ||\n",
     "\tif (!lp_on || (entry_lap && false) || *pend != 0u || !st_xport_ordinary(tr) ||\n", [],
     "The entry seek the product ruled out, back by another door: a loop "
     "engaged with a division shorter than the hold replays what was just heard."),

    ("LR-16 a reversed stem's wrap goes to the end of the period the master is in "
     "(st67..st81)", XPORT,
     "\t\t\t\twrapped = st_stream_seek(&s[k], lp_hi - 1u);\n",
     "\t\t\t\twrapped = st_stream_seek(&s[k], lp_end - 1u);\n", [],
     "With the master out past the window, a reversed stem that wraps is sent "
     "to a frame chosen by the master's playhead, outside the loop."),

    ("LR-17 a reversed stem above a shortened loop is left where it is", XPORT,
     "\t\tif (st_xport_ordinary(&s[k]) || s[k].song_frame < lp_hi) {\n\t\t\tcontinue;\n\t\t}\n",
     "\t\tif (st_xport_ordinary(&s[k]) || s[k].song_frame < lp_hi || true) {\n"
     "\t\t\tcontinue;\n\t\t}\n", [],
     "The forward stems are in the new loop and the reversed one plays the old "
     "one backwards, all the way down to its start."),

    ("LR-18 a loop made longer is still taken for one that was never resized", XPORT,
     "\t} else if (lp_hi != l->hi) {\n",
     "\t} else if (lp_hi < l->hi) {\n", [],
     "A head past the end of a window that HAS been resized is left out there, "
     "as if the loop had just been engaged."),

    ("LR-19 the wrap that brings the head back is armed for a tape going backward", XPORT,
     "\t    pos < lp_hi || pos >= lp_end || rate_q16 == 0u || xdir < 0) {\n",
     "\t    pos < lp_hi || pos >= lp_end || rate_q16 == 0u || xdir < -1) {\n", [],
     "A hand taking the tape backward into a shortened loop -- through its last "
     "frame, where a backward lap begins -- has it thrown to the loop's start."),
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
    for path in (FXC, CTL, PASS, STREAM, ROUTE, LOOP, XPORT, GATE):
        if not os.path.exists(os.path.join(root, path)):
            print(f"FATAL: {path} not found (run from the repository root)", file=sys.stderr)
            return 1
    base, detail = build_and_run_in_copy(root, None, "", "", [])
    if base != "green":
        print(f"FATAL: the unmutated gate is not green: {detail}", file=sys.stderr)
        return 1
    print(f"baseline: {detail}")
    report = ["# Loop resizing from the buttons: mutation results", "",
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
