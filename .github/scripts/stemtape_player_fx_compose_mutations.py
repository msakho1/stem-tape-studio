#!/usr/bin/env python3
"""
stemtape_player_fx_compose_mutations.py -- prove tests/test_fx_compose_gate.c
goes red when FX / loop / volume composition is broken, one way at a time
(st69).

Each mutation edits PRODUCTION SOURCE (src/st_fx_ctl.c, src/st_led_mvp.c) --
except FC-9 and FC-10, compile-time switches for the two inputs main.c feeds
the overlay, which the wiring check (K-1) pins. Every mutant must COMPILE and
fail for a behavioural reason; one that does not build proves nothing and is
a hole.

Usage: stemtape_player_fx_compose_mutations.py [report.md]
"""

import os
import shutil
import subprocess
import sys
import tempfile

SRC = "firmware/stemtape_player/src"
GATE = "firmware/stemtape_player/tests/test_fx_compose_gate.c"
DEPS = [f"{SRC}/st_fx_ctl.c", f"{SRC}/st_ctl.c", f"{SRC}/st_loop.c", f"{SRC}/st_ladder.c",
        f"{SRC}/st_led_mvp.c", f"{SRC}/st_beat_phase.c"]
FXC = f"{SRC}/st_fx_ctl.c"
LED = f"{SRC}/st_led_mvp.c"
PASS = f"{SRC}/st_ctl_pass.h"
CTL = f"{SRC}/st_ctl.c"

MUTATIONS = [
    ("FC-1 the target walk ignores the loop's claim on Volume (st68)", FXC,
     "\tif (in->loop_owns_volume) {\n\t\treturn;\n\t}\n\tif (!out->vol_minus_fire && !out->vol_plus_fire) {\n\t\treturn;\n\t}\n\t/* The volume press belongs",
     "\tif (!out->vol_minus_fire && !out->vol_plus_fire) {\n\t\treturn;\n\t}\n\t/* The volume press belongs", [],
     "With the overlay open, FUNCTION + Volume walks the FX target and the "
     "latched loop cannot be resized."),

    ("FC-2 a Track mask hidden by PLAY is read as a release (st68)", FXC,
     "\tconst uint8_t track_down = in->track_hidden ? s->prev_track : in->track_down;\n",
     "\tconst uint8_t track_down = in->track_down;\n", [],
     "Every PLAY press drops a held effect for as long as PLAY is down."),

    ("FC-3 a parameter press is not held", FXC,
     "\ts->param_hold = m || p;\n", "\ts->param_hold = false;\n", [],
     "After its first step the press is read as a master-volume hold."),

    ("FC-4 the parameter gesture fires under FUNCTION", FXC,
     "\tconst bool mine = held != 0u && !in->function_down && !in->loop_owns_volume;\n",
     "\tconst bool mine = held != 0u && !in->loop_owns_volume;\n", [],
     "FUNCTION + Volume with an effect held moves its parameter instead of "
     "walking the target."),

    ("FC-5 the parameter gesture ignores the loop's claim", FXC,
     "\tconst bool mine = held != 0u && !in->function_down && !in->loop_owns_volume;\n",
     "\tconst bool mine = held != 0u && !in->function_down;\n", [],
     "PLAY + Volume in a loop, with an effect held, moves the parameter and "
     "the loop is not resized."),

    ("FC-6 a parameter has no top", FXC,
     "\t\tif (dir > 0 && s->macro[e] < ST_FX_MACRO_MAX) {\n",
     "\t\tif (dir > 0 && s->macro[e] < 250u) {\n", [],
     "A held Vol+ walks the parameter past its last defined position."),

    ("FC-7 the parameter gesture works with the overlay closed", FXC,
     "\tconst uint8_t held = s->open ? (uint8_t)(s->prev_track & ~s->fn_press) : 0u;\n",
     "\tconst uint8_t held = (uint8_t)(s->prev_track & ~s->fn_press);\n", [],
     "A solo held with a Volume press, overlay closed, moves a parameter "
     "instead of master volume."),

    ("FC-8 the repeat has no hold delay", FXC,
     "\t\t    since(in->now_ms, s->param_down_ms) >= ST_FX_PARAM_HOLD_MS &&\n", "", [],
     "A press held for one second steps the parameter 8 times rather than "
     "5 to 7."),

    ("FC-9 the pass does not tell the overlay the loop owns Volume", PASS,
     "\tfi.loop_owns_volume = loop_owns;\n", "", [],
     "FC-1 and FC-5 together, from the wiring side."),

    ("FC-10 the pass does not tell the overlay PLAY hides the Track rail", PASS,
     "\tfi.track_hidden     = st_ladder_play(p->fx_ladder);\n", "", [],
     "FC-2, from the wiring side."),

    ("FC-11 an effect held does not claim its Track button", FXC,
     "\t\t} else if (now_down) {\n\t\t\t/* Held: keep claiming it so no Track solo/chord handler\n\t\t\t * sees a button the overlay owns. */\n\t\t\tout->track_consumed |= bit;\n",
     "\t\t} else if (now_down) {\n", [],
     "A held effect also solos its stem."),

    ("FC-12 the LED frame ignores the overlay", LED,
     "\tif (in->fx_open) {\n\t\tdecide_fx(in, out);\n",
     "\tif (in->fx_open && in->loop_state == ST_LED_LOOP_NONE) {\n\t\tdecide_fx(in, out);\n", [],
     "An effect engaged inside a latched loop shows the loop chase instead "
     "of its own light."),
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
        passed = [ln for ln in run.stdout.split("\n") if "PASSED" in ln]
        return "green", (passed[0] if passed else tail)
    first = fails[0].split(": ", 1)[1] if fails else tail
    return "red", f"{len(fails)}+ failures; first: {first}"


def main() -> int:
    root = os.getcwd()
    for path in (FXC, LED, GATE):
        if not os.path.exists(os.path.join(root, path)):
            print(f"FATAL: {path} not found (run from the repository root)", file=sys.stderr)
            return 1

    base, detail = build_and_run_in_copy(root, None, "", "", [])
    if base != "green":
        print(f"FATAL: the unmutated gate is not green: {detail}", file=sys.stderr)
        return 1
    print(f"baseline: {detail}")

    report = ["# FX / loop / volume composition: mutation results", "",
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
        report.append("What this does not prove: that a gesture FEELS right on the "
                      "device, or that an effect sounds right. It proves the gate "
                      "can tell the composed routing from each of "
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
