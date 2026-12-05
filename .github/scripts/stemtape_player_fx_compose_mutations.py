#!/usr/bin/env python3
"""
stemtape_player_fx_compose_mutations.py -- prove tests/test_fx_compose_gate.c
goes red when FX / loop / volume composition is broken, one way at a time
(st69).

Each mutation edits PRODUCTION SOURCE (src/st_fx_ctl.c, src/st_ctl.c,
src/st_ctl_pass.h, src/st_led_mvp.c) -- except FC-21, a compile-time switch
for one line of main.c's FUNCTION branch, which the wiring check (K-1) pins. Every mutant must COMPILE and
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
LAD = f"{SRC}/st_ladder.c"

MUTATIONS = [
    ("FC-1 the target walk ignores the loop's claim on Volume (st68)", FXC,
     "\tif (in->loop_owns_volume) {\n\t\treturn;\n\t}\n\tif (!out->vol_minus_fire && !out->vol_plus_fire) {\n\t\treturn;\n\t}\n\t/* The volume press belongs",
     "\tif (!out->vol_minus_fire && !out->vol_plus_fire) {\n\t\treturn;\n\t}\n\t/* The volume press belongs", [],
     "With the overlay open, FUNCTION + Volume walks the FX target and the "
     "latched loop cannot be resized."),

    ("FC-2 Tracks PLAY's voltage cannot name are read as released (st68)", LAD,
     "\t\t\t\t\t/* the Tracks keep their last value */\n\t\t\t\t\tl->play_mask_known = false;\n",
     "\t\t\t\t\tl->settled_mask = 0u;\n\t\t\t\t\tl->play_mask_known = true;\n", [],
     "PLAY pressed over a held chord drops both effects for as long as PLAY "
     "is down."),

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

    ("FC-10 PLAY + one Track is read as PLAY alone (st70)", LAD,
     "\tfor (i = 0u; i < ST_LADDER_PLAY_ROWS; i++) {\n\t\tint lo = (int)st_ladder_play_bands[i].lo;\n",
     "\tfor (i = 0u; i < 1u; i++) {\n\t\tint lo = (int)st_ladder_play_bands[i].lo;\n", [],
     "THE st70 HARDWARE FINDING: no effect can be engaged while PLAY holds a "
     "momentary loop."),

    ("FC-11 an effect held does not claim its Track button", FXC,
     "\t\t} else if (now_down) {\n\t\t\t/* Held: keep claiming it so no Track solo/chord handler\n\t\t\t * sees a button the overlay owns. */\n\t\t\tout->track_consumed |= bit;\n",
     "\t\t} else if (now_down) {\n", [],
     "A held effect also solos its stem."),

    ("FC-13 reverse is detected on the mask the overlay has claimed from (st69)", CTL,
     "\t\tconst uint8_t trk = st_ladder_mask(&c->ladder);\n",
     "\t\tconst uint8_t trk = out->track_mask;\n", [],
     "THE st69 HARDWARE DEFECT: with the overlay open, FUNCTION + a double tap "
     "reverses nothing."),

    ("FC-14 the latch toggles on the FUNCTION press edge (st69)", FXC,
     "\t\t\t\ts->fn_press |= bit;\n",
     "\t\t\t\ts->latch ^= bit;\n\t\t\t\ts->fn_press |= bit;\n", [],
     "The other half of it: a reverse double-tap in FX mode toggles that "
     "button's effect (the flashing light)."),

    ("FC-15 a Track pressed under FUNCTION solos its stem (st68)", CTL,
     "\t\tout->track_mask &= (uint8_t)~c->fn_trk;\n", "", [],
     "Each tap of a reverse double-tap cuts the other three stems out."),

    ("FC-16 a single tap superseded by another button is dropped", CTL,
     "\t\t\t\t\tif (c->rev_tap_trk >= 0) {\n\t\t\t\t\t\tout->fn_tap = true;\n",
     "\t\t\t\t\tif (c->rev_tap_trk >= 99) {\n\t\t\t\t\t\tout->fn_tap = true;\n", [],
     "Track 1 then Track 2 under one FUNCTION hold latches only the second."),

    ("FC-17 a latch tap waits out the double-tap window after FUNCTION is lifted", PASS,
     "\tci.fn_tap_resolves_on_release = p->fxo->fx_open;\n", "", [],
     "A latch lands 450 ms after the tap instead of when FUNCTION is released."),

    ("FC-18 the dispatcher's single-tap verdict does not reach the overlay", PASS,
     "\tfi.fn_tap_mask      = fn_tap;\n", "\tfi.fn_tap_mask      = (uint8_t)(fn_tap & 0u);\n", [],
     "Nothing can be latched at all."),

    ("FC-19 a rocker reading the tape took is not withheld (st72)", PASS,
     "\tif (p->so->rocker_consumed &&\n\t    (st_vraw == VOL_TEMPO_UP || st_vraw == VOL_TEMPO_DOWN)) {\n",
     "\tif (p->so->rocker_consumed && st_vraw == VOL_BOTH &&\n\t    (st_vraw == VOL_TEMPO_UP || st_vraw == VOL_TEMPO_DOWN)) {\n", [],
     "FUNCTION + rocker is the tape AND a pitch step once FUNCTION is lifted "
     "over a rocker that is still down."),

    ("FC-20 a scratch session does not spend its FUNCTION press in main()'s "
     "FUNCTION branch (st72)", None, "", "", ["-DFXC_SCR_NOT_SPENT"],
     "Releasing FUNCTION after a short scratch is a tap-tempo tap, and four "
     "scratches in rhythm retime the classic grid -- the leak st70 closed for "
     "the overlay, reopened for the tape."),

    ("FC-21 a FUNCTION press the overlay used is not spent in main.c's branch", None, "", "",
     ["-DFXC_FN_NOT_SPENT"],
     "A quick FUNCTION + chord or FUNCTION + rocker is also a tap-tempo tap "
     "(the wiring check, K-1, pins the main.c line)."),

    ("FC-22 a held FUNCTION + Track is never called a hold (st72)", CTL,
     "\t\t\t   (uint32_t)(in->now_ms - c->fn_trk_down_ms) >= ST_CTL_FN_HOLD_MS) {\n",
     "\t\t\t   (uint32_t)(in->now_ms - c->fn_trk_down_ms) >= 0xFFFFFFF0u) {\n", [],
     "st69's limitation back: with a loop running the FX target cannot be "
     "moved at all."),

    ("FC-23 the dispatcher's hold verdict does not reach the overlay (st72)", PASS,
     "\tfi.fn_hold_mask     = fn_hold;\n",
     "\tfi.fn_hold_mask     = (uint8_t)(fn_hold & 0u);\n", [],
     "A held FUNCTION + Track names nothing."),

    ("FC-25 a held FUNCTION + Track is a hold with the overlay SHUT too (st72)", CTL,
     "\t\t} else if (!c->fn_hold_done && c->rev_fn_held && in->function_down &&\n"
     "\t\t\t   in->fn_tap_resolves_on_release &&\n",
     "\t\t} else if (!c->fn_hold_done && c->rev_fn_held && in->function_down &&\n"
     "\t\t\t   (in->fn_tap_resolves_on_release || in->stem_song) &&\n", [],
     "Outside FX mode a slow first tap of a reverse double-tap stops "
     "counting: the reverse gesture changes where nothing asked it to."),

    ("FC-26 the stem that is already the target is not the way back to the master (st74)", FXC,
     "\t\tif (s->scope == ST_FX_SCOPE_STEM && s->target_stem == k) {\n",
     "\t\tif (s->scope == ST_FX_SCOPE_STEM && s->target_stem == k && k > 9u) {\n", [],
     "Once the rack has been sent to a stem there is no gesture that brings "
     "it home but walking the ring."),

    # ---- st73: the target acknowledgement --------------------------------
    ("FC-27 a committed target hold is never acknowledged", FXC,
     "\t\tout->target_changed = true;\n\t\tout->target_ack = true;\n",
     "\t\tout->target_changed = true;\n", [],
     "No answer to the gesture (st72 on the device)."),

    ("FC-28 FX mode opens wherever the target was left (st73)", FXC,
     "\t\t\t\tif (s->latch == 0u) {\n\t\t\t\t\ts->scope = ST_FX_SCOPE_GLOBAL;\n",
     "\t\t\t\tif (s->latch == 0u && s->chord_fn) {\n\t\t\t\t\ts->scope = ST_FX_SCOPE_GLOBAL;\n", [],
     "INCORRECT FX ENTRY TARGET: what an effect is about to land on depends "
     "on history the player cannot see."),

    ("FC-29 opening FX mode is not acknowledged (st74)", FXC,
     "\t\t\t\tout->opened = true;\n\t\t\t\tout->target_ack = true;\n",
     "\t\t\t\tout->opened = true;\n", [],
     "Nothing says the chord was taken, and nothing says where the rack is."),

    ("FC-12 FX mode darkens the Track LEDs whose effects are doing nothing (st69, st73)", LED,
     "\t\t\tif (!fx_shows(in, i)) {\n\t\t\t\tcontinue;        /* doing nothing: the LED is the song's */\n",
     "\t\t\tif (!fx_shows(in, i)) {\n\t\t\t\tout->level[ST_LED_TRACK_FIRST + i] = 0u;\n\t\t\t\tcontinue;\n", [],
     "THE st69 HARDWARE FINDING: the looping LED behaviour disappears inside "
     "FX mode -- and st73's: the LEDs are dark until an effect is triggered."),

    ("FC-24 an engaged effect draws nothing", LED,
     "\tif (!on && !live) {\n\t\treturn 0u;\n\t}\n",
     "\tif (on || !on) {\n\t\treturn 0u;\n\t}\n", [],
     "An effect engaged inside a latched loop shows only the loop chase."),

    # ---- st74 ---------------------------------------------------------------
    ("FC-30 the hold names its target when the button comes UP (st72, st73)", None,
     "", "", ["-DST_CTL_HOLD_ON_RELEASE"],
     "RELEASE-ONLY TARGET COMMITMENT: the target changes, and the lights "
     "answer, only after the player has let go -- having held for some "
     "unknown time with nothing to say the press was taken. The st73 "
     "hardware finding."),

    ("FC-31 a hold commits again on every pass it is held", CTL,
     "\t\t\tc->fn_hold_done    = true;\n",
     "\t\t\tc->fn_hold_done    = false;\n", [],
     "REPEATED TARGET TOGGLING: stem, master, stem, master, 125 times a "
     "second, for as long as the button is down."),

    ("FC-32 the release of a committed hold is a tap", CTL,
     "\t\t\t\tif (c->fn_hold_was ||\n"
     "\t\t\t\t    (in->fn_tap_resolves_on_release &&\n"
     "\t\t\t\t     (uint32_t)(in->now_ms - c->fn_trk_down_ms) >=\n"
     "\t\t\t\t     ST_CTL_FN_HOLD_MS)) {\n",
     "\t\t\t\tif (c->fn_hold_was && !c->fn_hold_was) {\n", [],
     "Letting go of the hold that chose a stem also latches that button's "
     "effect -- or is the first half of a reverse."),

    ("FC-33 the target cannot be named from the master (st72, st73)", FXC,
     "\tif (s->open && (in->fn_hold_mask & 0xFu) != 0u) {\n",
     "\tif (s->open && s->scope == ST_FX_SCOPE_STEM && (in->fn_hold_mask & 0xFu) != 0u) {\n", [],
     "FX mode opens on the master, and from there the hold does nothing: no "
     "stem can be chosen without the Volume walk."),

    ("FC-34 a change of target clears what is latched", FXC,
     "\t\t} else {\n\t\t\ts->scope = ST_FX_SCOPE_STEM;\n\t\t\ts->target_stem = k;\n\t\t}\n",
     "\t\t} else {\n\t\t\ts->scope = ST_FX_SCOPE_STEM;\n\t\t\ts->target_stem = k;\n"
     "\t\t\ts->latch = 0u;\n\t\t}\n", [],
     "CORRUPTED LATCH STATE: sending the rack to another stem silently "
     "switches off the effects that were latched on it."),

    # ---- st75: leaving FX mode is acknowledged -----------------------------
    ("FC-35 leaving FX mode is not acknowledged (st74)", None,
     "", "", ["-DST_FX_CTL_NO_EXIT_ACK"],
     "NO ANSWER ON EXIT: the overlay shuts and the lights say nothing -- the "
     "st74 behaviour the device was reported with."),
    ("FC-36 leaving FX mode is flashed on the target's LED, not on all eight", None,
     "", "", ["-DFCG_EXIT_ACK_ONE_LED"],
     "WRONG ANSWER ON EXIT: with a stem as the target, leaving flashes that "
     "stem's one LED -- which reads as a target statement, not as the mode."),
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
    for path in (FXC, LED, CTL, PASS, GATE):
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
