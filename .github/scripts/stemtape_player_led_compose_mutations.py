#!/usr/bin/env python3
"""
stemtape_player_led_compose_mutations.py -- prove the two LED gates go red
when a light stops following what it is supposed to show (st70).

Two gates are built for every mutant, and a mutant counts as caught when
EITHER goes red:

  tests/test_st_led_mvp.c        the LED decision's own rules, hand-set inputs
  tests/test_led_compose_gate.c  the same decision fed by the real FX rack

Each mutation edits PRODUCTION SOURCE (src/st_led_mvp.c, src/st_fx.c), except
LM-9, a compile-time override of one constant. Every mutant must COMPILE; one
that does not build proves nothing and is a hole.

Usage: stemtape_player_led_compose_mutations.py [report.md]
"""

import os
import shutil
import subprocess
import sys
import tempfile

SRC = "firmware/stemtape_player/src"
TESTS = "firmware/stemtape_player/tests"
LED = f"{SRC}/st_led_mvp.c"
FX = f"{SRC}/st_fx.c"
GATES = [
    ("matrix", [f"{SRC}/st_led_mvp.c", f"{SRC}/st_beat_phase.c", f"{SRC}/st_ladder.c",
                f"{TESTS}/test_st_led_mvp.c"]),
    ("rack", [f"{SRC}/st_fx.c", f"{SRC}/st_led_mvp.c", f"{SRC}/st_beat_phase.c",
              f"{TESTS}/test_led_compose_gate.c"]),
]

MUTATIONS = [
    ("LM-1 FX mode erases the loop chase (st69)", LED,
     "\t\tif (!loop_chase) {\n\t\t\tfor (i = 0; i < ST_LED_TRACK_COUNT; i++) {\n\t\t\t\tout->level[i] = 0u;\n",
     "\t\tif (!loop_chase || loop_chase) {\n\t\t\tfor (i = 0; i < ST_LED_TRACK_COUNT; i++) {\n\t\t\t\tout->level[i] = 0u;\n", [],
     "THE st69 HARDWARE FINDING: the loop animation disappears inside FX mode."),

    ("LM-2 an echo's light goes out with the button", LED,
     "\tif (!on && !live) {\n\t\treturn 0u;\n\t}\n",
     "\tif (!on) {\n\t\treturn 0u;\n\t}\n", [],
     "The tail rings on and the light is dark (st69)."),

    ("LM-3 the echo's light is not the echo's level", LED,
     "\t\treturn fx_level_to_light(live ? in->fx_level_echo : 0u, floor, cap);\n",
     "\t\treturn fx_level_to_light(live ? in->fx_level_filter : 0u, floor, cap);\n", [],
     "Its flashes follow some other signal, not the repeats."),

    ("LM-4 the stutter's light ignores the retrigger phase", LED,
     "\t\treturn (in->fx_stutter_phase < 8u) ? cap : 0u;\n",
     "\t\treturn cap;\n", [],
     "Steady while repeating: no flash per retrigger."),

    ("LM-5 the rack's level hold never decays", FX,
     "\tuint8_t h = (*hold > fall) ? (uint8_t)(*hold - fall) : 0u;\n", "\tuint8_t h = (uint8_t)(*hold + (fall & 0u));\n", [],
     "A light that reached a level stays there: no flash, no decay, no dark tail."),

    ("LM-6 the echo's level is not read from the delay line", FX,
     "\t\tle = st_fx_vis_level(peak);\n",
     "\t\tle = st_fx_vis_level(fx->d_lp2[0] + (peak & 0));\n", [],
     "The echo's light shows a signal that is not the repeats."),

    ("LM-7 a reversed stem is drawn on the Track row with the overlay open", LED,
     "\tconst uint8_t first = in->fx_open ? ST_LED_SIDE_FIRST : ST_LED_TRACK_FIRST;\n",
     "\tconst uint8_t first = in->fx_open ? ST_LED_TRACK_FIRST : ST_LED_TRACK_FIRST;\n", [],
     "Reverse and an effect's latch share one LED again (st69's confusion)."),

    ("LM-8 the reverse light has no beat notch", LED,
     "\t\tif (notch) {\n\t\t\tout->level[first + i] = 0u;\n\t\t} else {\n",
     "\t\tif (notch && !notch) {\n\t\t\tout->level[first + i] = 0u;\n\t\t} else {\n", [],
     "A reversed stem is a steady light, indistinguishable from a loud meter."),

    ("LM-9 an effect's light may reach full brightness", None, "", "",
     ["-DST_LED_FX_MAX_OVERRIDE=255u"],
     "An effect at full level is as bright as the loop chase LED."),

    ("LM-10 the filter's light ignores the filtered signal", LED,
     "\t\treturn fx_level_to_light(live ? in->fx_level_filter : 0u, floor, cap);\n",
     "\t\treturn fx_level_to_light(0u, floor, cap);\n", [],
     "Engaged = one fixed brightness, whatever the filter is doing."),

    ("LM-11 the distortion's light ignores the driven signal", LED,
     "\t\treturn fx_level_to_light(live ? in->fx_level_dirt : 0u, floor, cap);\n",
     "\t\treturn fx_level_to_light(0u, floor, cap);\n", [],
     "Same, for the distortion."),

    ("LM-12 latched effects vanish when the overlay is shut", LED,
     "\t\tlift(out, ST_LED_S2, f > d ? f : d);\n\t\tlift(out, ST_LED_S3, e > t ? e : t);\n",
     "\t\t(void)f; (void)d; (void)e; (void)t;\n", [],
     "No indication that an effect is still sounding after leaving FX mode."),

    ("LM-13 the stutter's phase is not the playhead's position in the fragment", FX,
     "\t\t\tphase = ((((fx->s_repeats & ((1u << sh) - 1u)) * fx->s_play) + fx->s_pos)\n",
     "\t\t\tphase = ((((fx->s_repeats & ((1u << sh) - 1u)) * fx->s_play) + fx->s_fill)\n", [],
     "The flash is no longer in step with the retriggers."),

    ("LM-14 solo draws over the effects while the overlay is open", LED,
     "\tif (!in->fx_open && (in->solo_mask & ST_LED_TRACK_MASK_ALL) != 0u) {\n",
     "\tif ((in->solo_mask & ST_LED_TRACK_MASK_ALL) != 0u) {\n", [],
     "A solo mask would replace the effects' lights in FX mode."),

    ("LM-16 an effect on the chase's own LED is hidden by it (st70's max())", LED,
     "\t\t\tif (loop_chase && i == in->beat.beat_index && l != 0u) {\n",
     "\t\t\tif (loop_chase && i == in->beat.beat_index && l != 0u && l == 0u) {\n", [],
     "MASKED: with a quarter- or eighth-bar loop the chase never leaves one "
     "LED, and that effect's light is invisible for as long as the loop runs."),

    ("LM-17 the levels are absolute again (st70's fixed dBFS window)", FX,
     "\treturn (uint32_t)(h + ST_FX_VIS_REL_MAX - r);\n",
     "\treturn (h > 45u) ? (uint32_t)(h - 45u) : 1u;\n", [],
     "TOO SUBTLE: a quiet stem's effect light barely moves."),

    ("LM-18 the stutter flashes on every retrigger however short", FX,
     "\t\t\twhile (sh < 3u && (fx->s_play << sh) < ST_FX_VIS_FLASH_MIN) {\n",
     "\t\t\twhile (sh < 3u && (fx->s_play << sh) < 1u) {\n", [],
     "At the shortest fragment the light flickers at 32 Hz: a blur, not a flash."),

    ("LM-19 the filter's reference falls as fast as a sweep", FX,
     "\tw |= vis_rel(&v->hold[0], &v->ref[0], lf, half ? 1u : 0u, slow_f);\n",
     "\tw |= vis_rel(&v->hold[0], &v->ref[0], lf, half ? 1u : 0u, (v->tick & 7u) == 0u || slow_f);\n", [],
     "Sweeping the cutoff with the Volume button leaves the light where it was."),

    ("LM-20 silence is shown as loud as the effect recently was", FX,
     "\tif (h < ST_FX_VIS_LEVEL_FLOOR) {\n\t\treturn 0u;\n\t}\n", "", [],
     "An effect on a silent stem never returns to its floor."),

    ("LM-15 the parameter bar is not drawn", LED,
     "\t\tif (in->fx_param_show) {\n", "\t\tif (in->fx_param_show && !in->fx_open) {\n", [],
     "Moving a parameter shows nothing."),
]


def build_and_run(root, cflags):
    status, details = "green", []
    for name, files in GATES:
        binp = os.path.join(root, "tg_" + name)
        cc = subprocess.run(
            ["cc", "-std=c11", "-D_GNU_SOURCE", "-O2", "-Wall", "-Wextra", "-Werror",
             f"-I{SRC}", *cflags, *files, "-o", binp, "-lm"],
            capture_output=True, text=True, cwd=root)
        if cc.returncode != 0:
            err = [ln for ln in cc.stderr.strip().split("\n") if "error" in ln]
            return "nobuild", (err[0] if err else cc.stderr.strip().split("\n")[0])
        run = subprocess.run([binp], capture_output=True, text=True, cwd=root, timeout=900)
        fails = [ln.strip() for ln in run.stdout.split("\n") if ln.strip().startswith("FAIL")]
        if run.returncode != 0:
            status = "red"
            first = fails[0].split(": ", 1)[1] if fails else "nonzero exit"
            details.append(f"{name}: {len(fails)} failures; first: {first}")
        else:
            passed = [ln for ln in run.stdout.split("\n") if "PASSED" in ln]
            if status == "green":
                details.append(passed[0] if passed else name)
    return status, "; ".join(details)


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
    for path in (LED, FX):
        if not os.path.exists(os.path.join(root, path)):
            print(f"FATAL: {path} not found (run from the repository root)", file=sys.stderr)
            return 1
    base, detail = build_and_run_in_copy(root, None, "", "", [])
    if base != "green":
        print(f"FATAL: the unmutated gate is not green: {detail}", file=sys.stderr)
        return 1
    print(f"baseline: {detail}")
    report = ["# Effect, reverse and loop lights: mutation results", "",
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
    report.append(f"All {len(MUTATIONS)} mutations compile and turn a gate red."
                  if holes == 0 else f"**{holes} HOLE(S).**")
    if len(sys.argv) > 1:
        with open(sys.argv[1], "w", encoding="utf-8") as fh:
            fh.write("\n".join(report) + "\n")
    print()
    print("\n".join(report[-1:]))
    return 1 if holes else 0


if __name__ == "__main__":
    sys.exit(main())
