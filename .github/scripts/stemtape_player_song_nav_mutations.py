#!/usr/bin/env python3
"""
stemtape_player_song_nav_mutations.py -- prove the song navigation gates go
red when navigation is broken, one way at a time (st78).

Two gates, because navigation is two things:

  NAV   tests/test_song_nav.c      the gesture, who owns FUNCTION + Volume,
                                   the audio thread's half of a change, and
                                   the power hold above all of it
  LED   tests/test_st_led_mvp.c    the five confirmation patterns

Each mutation edits PRODUCTION SOURCE (src/st_songnav.h, src/st_fx_ctl.c,
src/st_led_mvp.c or src/st_led_mvp.h) and names the gate that must catch it.
Every mutant must COMPILE and fail for a behavioural reason; one that does
not build proves nothing and is a hole.

Usage: stemtape_player_song_nav_mutations.py [report.md]
"""

import os
import shutil
import subprocess
import sys
import tempfile

SRC = "firmware/stemtape_player/src"
TESTS = "firmware/stemtape_player/tests"
NAVH = f"{SRC}/st_songnav.h"
FXC = f"{SRC}/st_fx_ctl.c"
LEDC = f"{SRC}/st_led_mvp.c"
LEDH = f"{SRC}/st_led_mvp.h"

GATES = {
    "NAV": (f"{TESTS}/test_song_nav.c",
            [f"{SRC}/st_pwr_hold.c", f"{SRC}/st_fx_ctl.c", f"{SRC}/st_fx.c"]),
    "LED": (f"{TESTS}/test_st_led_mvp.c",
            [f"{SRC}/st_led_mvp.c", f"{SRC}/st_beat_phase.c", f"{SRC}/st_ladder.c"]),
}

MUTATIONS = [
    # ---- the gesture ----------------------------------------------------
    ("SN-1 the restart/previous window is four seconds", NAVH,
     "#define ST_NAV_BACK_WINDOW_MS  2000u\n", "#define ST_NAV_BACK_WINDOW_MS  4000u\n", "NAV",
     "A VOL- three seconds after a restart goes to the previous song."),

    ("SN-2 the window closes one millisecond early", NAVH,
     "(uint32_t)(now_ms - n->window_t0_ms) <= ST_NAV_BACK_WINDOW_MS) {\n",
     "(uint32_t)(now_ms - n->window_t0_ms) < ST_NAV_BACK_WINDOW_MS) {\n", "NAV",
     "The window is not the constant it says it is."),

    ("SN-3 a previous does not restart the window", NAVH,
     "\t\tn->window_t0_ms = now_ms;\n\t\t*new_pos = (pos + count - 1u) % count;\n",
     "\t\t*new_pos = (pos + count - 1u) % count;\n", "NAV",
     "Stepping back through several songs stops working two seconds after "
     "the first restart."),

    ("SN-4 a restart does not open the window", NAVH,
     "\tn->window_open = true;\n\tn->window_t0_ms = now_ms;\n\treturn ST_NAV_RESTART;\n",
     "\tn->window_t0_ms = now_ms;\n\treturn ST_NAV_RESTART;\n", "NAV",
     "FUNCTION + VOL- can only ever restart: there is no previous."),

    ("SN-5 a next leaves the window open", NAVH,
     "\tif (dir > 0) {\n\t\tn->window_open = false;\n", "\tif (dir > 0) {\n", "NAV",
     "Restart, next, VOL-: goes back past the song just arrived at."),

    ("SN-6 next does not wrap", NAVH,
     "\t\t*new_pos = (pos + 1u) % count;\n",
     "\t\t*new_pos = (pos + 1u < count) ? pos + 1u : pos;\n", "NAV",
     "Next on the last song does nothing."),

    ("SN-7 previous does not wrap", NAVH,
     "\t\t*new_pos = (pos + count - 1u) % count;\n",
     "\t\t*new_pos = (pos > 0u) ? pos - 1u : 0u;\n", "NAV",
     "Previous on the first song stays on it."),

    ("SN-8 an empty library restarts", NAVH,
     "\t\tn->window_open = false;\n\t\treturn ST_NAV_EMPTY;\n",
     "\t\tn->window_open = true;\n\t\treturn ST_NAV_RESTART;\n", "NAV",
     "A song change is asked for when there is no song, and a previous is "
     "left pending."),

    # ---- ownership ------------------------------------------------------
    ("SN-9 a loop does not own FUNCTION + Volume", NAVH,
     "\tif (loop_active) {\n\t\treturn ST_FNVOL_LOOP;\n\t}\n", "\t(void)loop_active;\n", "NAV",
     "Resizing a loop changes the song."),

    ("SN-10 the open FX overlay does not own it", NAVH,
     "\tif (fx_open) {\n\t\treturn ST_FNVOL_FX;\n\t}\n", "\t(void)fx_open;\n", "NAV",
     "Only the overlay's own consumption of the press stands between a "
     "target walk and a song change."),

    ("SN-11 another mode taking over leaves the previous pending", NAVH,
     "static inline void st_nav_cancel(st_nav_t *n)\n{\n\tn->window_open = false;\n}",
     "static inline void st_nav_cancel(st_nav_t *n)\n{\n\t(void)n;\n}", "NAV",
     "Restart, start a loop, drop it, VOL-: jumps to the previous song."),

    # ---- one action per press (the edge navigation is driven by) --------
    ("SN-12 a held Volume button fires on every pass", FXC,
     "\t\tif (p_edge) out->vol_plus_fire = true;\n", "\t\tif (p) out->vol_plus_fire = true;\n", "NAV",
     "Holding VOL+ under FUNCTION runs through the whole playlist."),

    ("SN-13 a tap shorter than the chord window is dropped", FXC,
     "\t\t\tif (s->first_was_minus) out->vol_minus_fire = true;\n"
     "\t\t\telse                    out->vol_plus_fire = true;\n\t\t\ts->chord = ST_FX_CHORD_IDLE;\n",
     "\t\t\ts->chord = ST_FX_CHORD_IDLE;\n", "NAV",
     "A quick tap -- the natural way to skip a song -- does nothing."),

    # ---- the audio thread's half ----------------------------------------
    ("SN-14 every held block is faded", NAVH,
     "\tif (sounding && a->faded == 0u) {\n", "\tif (sounding) {\n", "NAV",
     "The stem engine keeps rendering the old song under the streamer's "
     "refill: the handshake never reaches SILENT."),

    ("SN-15 a stopped transport is 'faded'", NAVH,
     "\tif (sounding && a->faded == 0u) {\n", "\tif ((sounding || hold) && a->faded == 0u) {\n", "NAV",
     "With nothing sounding the first held block still runs the stem "
     "engine."),

    ("SN-16 the fade is not re-armed when the hold is released", NAVH,
     "\tif (!hold) {\n\t\ta->faded = 0u;\n", "\tif (!hold) {\n", "NAV",
     "Only the first song change after power-on is faded; every later one "
     "is a cut."),

    ("SN-17 the fade stops short of zero", NAVH,
     "\t\tconst int32_t g = (int32_t)(frames - 1u - f);   /* frames-1 .. 0 */\n",
     "\t\tconst int32_t g = (int32_t)(frames - f);\n", "NAV",
     "The block ends at 1/255 of full scale and the silence after it is a "
     "step."),

    ("SN-18 only the left channel is faded", NAVH,
     "\t\ts[2u * f + 1u] = (int16_t)(((int32_t)s[2u * f + 1u] * g) / d);\n", "", "NAV",
     "The right channel is cut at full level."),

    ("SN-18b emptying the rack does not empty it", f"{SRC}/st_fx.c",
     "void st_fx_reset(st_fx_t *fx)\n{\n\tmemset(fx, 0, sizeof(*fx));\n}",
     "void st_fx_reset(st_fx_t *fx)\n{\n\tfx->glide_left = 0u;\n}", "NAV",
     "A latched echo opens the next song with the tail of the last one."),

    # ---- the lights -----------------------------------------------------
    ("SN-19 next and previous run the same way", LEDC,
     "\t\t\tconst uint32_t led = (in->nav_kind == ST_LED_NAV_NEXT) ? step : 3u - step;\n",
     "\t\t\tconst uint32_t led = step;\n", "LED",
     "The two directions cannot be told apart."),

    ("SN-20 the chase is drawn over the Track row instead of replacing it", LEDC,
     "\t\t\tnav_track_row(out, 0u, 0u, 0u, 0u);\n\t\t\tout->level[ST_LED_TRACK_FIRST + led] = on;\n",
     "\t\t\tout->level[ST_LED_TRACK_FIRST + led] = on;\n", "LED",
     "While playing, the running light is lost among the beat lights."),

    ("SN-21 the restart bar collapses toward T4", LEDC,
     "\t\t\tnav_track_row(out, on, (lit >= 2u) ? on : 0u, (lit >= 3u) ? on : 0u,\n"
     "\t\t\t\t      (lit >= 4u) ? on : 0u);\n",
     "\t\t\tnav_track_row(out, (lit >= 4u) ? on : 0u, (lit >= 3u) ? on : 0u,\n"
     "\t\t\t\t      (lit >= 2u) ? on : 0u, on);\n", "LED",
     "'Back to the start' points at the end."),

    ("SN-22 the empty pattern lights all four", LEDC,
     "\t\t\tnav_track_row(out, lv, 0u, 0u, lv);\n", "\t\t\tnav_track_row(out, lv, lv, lv, lv);\n", "LED",
     "Empty and failed look alike."),

    ("SN-23 loading interrupts the confirmation", LEDC,
     "\tcase ST_LED_NAV_NEXT:\n\tcase ST_LED_NAV_PREV:\n\t\tif (t < ST_LED_NAV_CHASE_MS) {\n",
     "\tcase ST_LED_NAV_NEXT:\n\tcase ST_LED_NAV_PREV:\n\t\tif (t < ST_LED_NAV_CHASE_MS && !in->nav_loading) {\n", "LED",
     "Which way the song went is never shown, because a load is always in "
     "progress when it would be."),

    ("SN-24 the loading light is left on once the song is in", LEDC,
     "\tif (in->nav_loading) {\n\t\tnav_track_row(out, 0u, ST_LED_NAV_LOADING, ST_LED_NAV_LOADING, 0u);\n",
     "\tif (in->nav_loading || in->nav_kind != ST_LED_NAV_NONE) {\n"
     "\t\tnav_track_row(out, 0u, ST_LED_NAV_LOADING, ST_LED_NAV_LOADING, 0u);\n", "LED",
     "The Track row never goes back to what was underneath."),

    ("SN-25 the chase is twice as slow as documented", LEDH,
     "#define ST_LED_NAV_STEP_MS     45u", "#define ST_LED_NAV_STEP_MS     90u", "LED",
     "The companion's animated guide no longer matches the device."),

    ("SN-26 failed is two flashes", LEDH,
     "#define ST_LED_NAV_FAILED_MS   (5u * ST_LED_NAV_FAIL_MS)",
     "#define ST_LED_NAV_FAILED_MS   (3u * ST_LED_NAV_FAIL_MS)", "LED",
     "Failed reads as the two-flash FX acknowledgement."),

    ("SN-27 the navigation layer writes the side row", LEDC,
     "\tout->level[ST_LED_TRACK_FIRST + 3u] = t4;\n",
     "\tout->level[ST_LED_TRACK_FIRST + 3u] = t4;\n\tout->level[ST_LED_S1] = t1;\n", "LED",
     "A song change blanks or lights a battery / beat LED."),
]


def build_and_run(root: str, gate: str) -> tuple[str, str]:
    src, deps = GATES[gate]
    binp = os.path.join(root, "tg")
    cc = subprocess.run(
        ["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", f"-I{SRC}", *deps, src,
         "-o", binp, "-lm"],
        capture_output=True, text=True, cwd=root)
    if cc.returncode != 0:
        err = [ln for ln in cc.stderr.strip().split("\n") if "error" in ln]
        return "nobuild", (err[0] if err else cc.stderr.strip().split("\n")[0])
    try:
        run = subprocess.run([binp], capture_output=True, text=True, cwd=root, timeout=900)
    except subprocess.TimeoutExpired:
        return "red", "did not terminate within 900 s"
    fails = [ln.strip() for ln in run.stdout.split("\n")
             if ln.strip().startswith("FAIL") or ln.strip().startswith("[FAIL")]
    tail = run.stdout.strip().split("\n")[-1] if run.stdout.strip() else ""
    if run.returncode == 0:
        return "green", tail
    first = fails[0].split(": ", 1)[-1] if fails else tail
    return "red", f"{len(fails)}+ failures; first: {first}"


def build_and_run_in_copy(root, path, old, new, gate):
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
        return build_and_run(work, gate)


def main() -> int:
    root = os.getcwd()
    for path in (NAVH, FXC, LEDC, LEDH, GATES["NAV"][0], GATES["LED"][0]):
        if not os.path.exists(os.path.join(root, path)):
            print(f"FATAL: {path} not found (run from the repository root)", file=sys.stderr)
            return 1

    report = ["# Song navigation (st78): mutation results", ""]
    for gate in ("NAV", "LED"):
        base, detail = build_and_run_in_copy(root, None, "", "", gate)
        if base != "green":
            print(f"FATAL: the unmutated {gate} gate is not green: {detail}", file=sys.stderr)
            return 1
        print(f"baseline {gate}: {detail}")
        report.append(f"Baseline {gate} (unmutated): `{detail}`")
    report += ["", "| # | Mutation | Gate | Result | What it re-introduces |", "|---|---|---|---|---|"]
    holes = 0
    for name, path, old, new, gate, why in MUTATIONS:
        status, detail = build_and_run_in_copy(root, path, old, new, gate)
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
        report.append(f"| {tag} | {rest} | {gate} | {verdict.replace('|', '/')} | {why} |")

    report.append("")
    if holes:
        report.append(f"**{holes} mutation(s) did not turn the gate red.**")
    else:
        report.append(f"All {len(MUTATIONS)} mutations compile and turn the gate red.")
        report.append("")
        report.append("What this does not prove: how a song change sounds, how the "
                      "lights look, or how the buttons feel. It proves the two gates "
                      "can tell the navigation that was written from each of the "
                      "broken ones, in the code the firmware links.")
    if len(sys.argv) > 1:
        with open(sys.argv[1], "w", encoding="utf-8") as fh:
            fh.write("\n".join(report) + "\n")
    print()
    print("\n".join(report))
    return 1 if holes else 0


if __name__ == "__main__":
    sys.exit(main())
