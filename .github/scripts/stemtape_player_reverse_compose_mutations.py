#!/usr/bin/env python3
"""
stemtape_player_reverse_compose_mutations.py -- prove
tests/test_reverse_compose_gate.c goes red when a reverse asked for with the
buttons in FX mode does not become reversed audio (st70).

Each mutation edits PRODUCTION SOURCE, except RC-5, a compile-time switch
test_transport_gate.c already carries for the fractional rejoin. Every mutant
must COMPILE and fail for a behavioural reason; one that does not build
proves nothing and is a hole.

Usage: stemtape_player_reverse_compose_mutations.py [report.md]
"""

import os
import shutil
import subprocess
import sys
import tempfile

SRC = "firmware/stemtape_player/src"
TESTS = "firmware/stemtape_player/tests"
GATE = f"{TESTS}/test_reverse_compose_gate.c"
DEPS = [f"{SRC}/st_stem_stream.c", f"{SRC}/st_stem_bufmbox.c", f"{SRC}/st_pitch.c",
        f"{SRC}/st_planar.c", f"{SRC}/st_sector_v11.c", f"{SRC}/st_crc32.c",
        f"{SRC}/st_checksum32.c", f"{SRC}/st_fx_ctl.c", f"{SRC}/st_ctl.c",
        f"{SRC}/st_loop.c", f"{SRC}/st_ladder.c"]
FXC = f"{SRC}/st_fx_ctl.c"
CTL = f"{SRC}/st_ctl.c"
PASS = f"{SRC}/st_ctl_pass.h"
STREAM = f"{SRC}/st_stem_stream.c"

MUTATIONS = [
    ("RC-1 reverse is detected on the mask the overlay has claimed from (st69)", CTL,
     "\t\tconst uint8_t trk = st_ladder_mask(&c->ladder);\n",
     "\t\tconst uint8_t trk = out->track_mask;\n", [],
     "THE st69 HARDWARE DEFECT. In FX mode the gesture reverses nothing."),

    ("RC-2 the latch toggles on the FUNCTION press edge (st69)", FXC,
     "\t\t\t\ts->fn_press |= bit;\n",
     "\t\t\t\ts->latch ^= bit;\n\t\t\t\ts->fn_press |= bit;\n", [],
     "The reverse gesture also toggles the effect on that button."),

    ("RC-3 a Track pressed under FUNCTION solos its stem (st68)", CTL,
     "\t\tout->track_mask &= (uint8_t)~c->fn_trk;\n", "", [],
     "With the overlay shut each tap would solo; here the overlay's claim "
     "hides it, so this one is caught only by the loop section's taps."),

    ("RC-4 the audio engine does not turn the head around", STREAM,
     "\tst->reverse = reverse;\n", "\tst->reverse = false;\n\t(void)reverse;\n", [],
     "The control path requests the reverse correctly and nothing is reversed: "
     "the case a control-flag check cannot see."),

    ("RC-5 a released stem rejoins on a zero fraction, not the master's", None, "", "",
     ["-DTG_REJOIN_FRAC_ZERO"],
     "Integer position right, fractional position wrong: off the shared lane "
     "at any pitch but unity."),

    ("RC-6 the dispatcher is not told a claimed Track is claimed", PASS,
     "\tci.track_consumed_mask = p->fxo->track_consumed;\n", "", [],
     "A held or tapped effect button also solos its stem."),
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
        run = subprocess.run([binp], capture_output=True, text=True, cwd=root, timeout=900)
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
    for path in (FXC, CTL, PASS, STREAM, GATE):
        if not os.path.exists(os.path.join(root, path)):
            print(f"FATAL: {path} not found (run from the repository root)", file=sys.stderr)
            return 1
    base, detail = build_and_run_in_copy(root, None, "", "", [])
    if base != "green":
        print(f"FATAL: the unmutated gate is not green: {detail}", file=sys.stderr)
        return 1
    print(f"baseline: {detail}")
    report = ["# Reverse from the buttons, in FX mode: mutation results", "",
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
