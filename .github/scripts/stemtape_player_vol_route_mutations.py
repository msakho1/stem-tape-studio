#!/usr/bin/env python3
"""
stemtape_player_vol_route_mutations.py -- prove tests/test_vol_route_gate.c goes
red when the volume routing is broken, one way at a time (st68).

Each mutation edits PRODUCTION SOURCE (src/st_vol_route.h or src/st_ctl.c) --
including VR-1, which since st70 mutates the shared control pass (st_ctl_pass.h), which
the wiring check (J-6) pins -- and re-introduces one part of what made master
volume drop on hardware in st67. Every mutant must COMPILE and fail for a
behavioural reason; one that does not build proves nothing and is a hole.

Usage: stemtape_player_vol_route_mutations.py [report.md]
"""

import os
import shutil
import subprocess
import sys
import tempfile

SRC = "firmware/stemtape_player/src"
GATE = "firmware/stemtape_player/tests/test_vol_route_gate.c"
DEPS = [f"{SRC}/st_fx_ctl.c", f"{SRC}/st_ctl.c", f"{SRC}/st_loop.c", f"{SRC}/st_ladder.c"]
VR = f"{SRC}/st_vol_route.h"
PASS = f"{SRC}/st_ctl_pass.h"
CTL = f"{SRC}/st_ctl.c"

MUTATIONS = [
    ("VR-1 the FX overlay is fed the raw rail again (st67)", PASS,
     "\tconst enum vol_btn st_vdeb = st_vol_route_overlay_in(p->vol, st_vraw, loop_owns);\n",
     "\t(void)st_vol_route_overlay_in(p->vol, st_vraw, loop_owns);\n"
     "\tconst enum vol_btn st_vdeb = st_vraw;\n", [],
     "One reading of the rail sweeping through the Vol- band on a rocker-up or "
     "Vol+ edge is a Vol- tap to the overlay, and a master-volume step down."),

    ("VR-2 the debounce is a single pass", VR,
     "#define ST_VOL_ROUTE_SETTLE 3\n", "#define ST_VOL_ROUTE_SETTLE 1\n", [],
     "The same transit, let through by the route's own debounce. (The master "
     "path shares the constant; a 1-pass master commit is the pre-st45 "
     "spurious-step defect.)"),

    ("VR-3 an overlay fire is master volume even when the loop owns Volume (st67)", VR,
     "\t\tif (fdir != 0 && !owned) {\n", "\t\tif (fdir != 0) {\n", [],
     "A tap under PLAY or FUNCTION in a loop steps master volume."),

    ("VR-4 a withheld tap is not handed to the loop", VR,
     "\treturn fire_minus ? -1 : 1;\n}", "\treturn 0;\n}", [],
     "A quick resize tap does nothing at all."),

    ("VR-5 the loop's claim lapses with the modifier", VR,
     "\tconst bool owned = ctl_consumed || r->loop_claim;\n",
     "\tconst bool owned = ctl_consumed;\n", [],
     "Let FUNCTION go before the Volume button and hold-to-repeat steps "
     "master volume."),

    ("VR-6 the level path ignores ownership", VR,
     "\tif (owned) {\n\t\tvdir = 0;\n\t}\n", "\t(void)owned;\n", [],
     "A held loop press reaches master volume through the debounced level."),

    ("VR-7 the dispatcher ignores a handed-over tap", CTL,
     "\t\tve = in->vol_tap_dir;\n", "\t\tve = 0;\n", [],
     "The route claims the tap and the loop never resizes."),
]


def build_and_run(root: str, cflags: list[str]) -> tuple[str, str]:
    binp = os.path.join(root, "tg")
    cc = subprocess.run(
        ["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", f"-I{SRC}", *cflags,
         *DEPS, GATE, "-o", binp, "-lm"],
        capture_output=True, text=True, cwd=root)
    if cc.returncode != 0:
        err = [ln for ln in cc.stderr.strip().split("\n") if "error" in ln]
        return "nobuild", (err[0] if err else cc.stderr.strip().split("\n")[0])
    try:
        run = subprocess.run([binp], capture_output=True, text=True, cwd=root, timeout=900)
    except subprocess.TimeoutExpired:
        return "red", "did not terminate within 900 s (a transport that never recovers)"
    fails = [ln.strip() for ln in run.stdout.split("\n") if ln.strip().startswith("FAIL")]
    tail = run.stdout.strip().split("\n")[-1] if run.stdout.strip() else ""
    if run.returncode == 0:
        return "green", tail
    first = fails[0].split(": ", 1)[1] if fails else tail
    return "red", f"{len(fails)}+ failures; first: {first}"


def main() -> int:
    root = os.getcwd()
    for path in (VR, CTL, GATE):
        if not os.path.exists(os.path.join(root, path)):
            print(f"FATAL: {path} not found (run from the repository root)", file=sys.stderr)
            return 1

    base, detail = build_and_run_in_copy(root, None, "", "", [])
    if base != "green":
        print(f"FATAL: the unmutated gate is not green: {detail}", file=sys.stderr)
        return 1
    print(f"baseline: {detail}")

    report = ["# Volume routing: mutation results", "",
              f"Baseline (unmutated): `{detail}`", "",
              "| # | Mutation | Result | What it re-introduces |",
              "|---|---|---|---|"]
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
    if holes:
        report.append(f"**{holes} mutation(s) did not turn the gate red.**")
    else:
        report.append(f"All {len(MUTATIONS)} mutations compile and turn the gate red.")
        report.append("")
        report.append("What this does not prove: that the device sounds right. It "
                      "proves the gate can tell the fixed routing from each of "
                      "the broken ones, in the code the firmware links.")
    if len(sys.argv) > 1:
        with open(sys.argv[1], "w", encoding="utf-8") as fh:
            fh.write("\n".join(report) + "\n")
    print()
    print("\n".join(report))
    return 1 if holes else 0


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


if __name__ == "__main__":
    sys.exit(main())
