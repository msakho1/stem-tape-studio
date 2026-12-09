#!/usr/bin/env python3
"""
stemtape_player_led_compose_mutations.py -- prove the two LED gates go red
when a light stops following what it is supposed to show (st70).

Two gates are built for every mutant, and a mutant counts as caught when
EITHER goes red:

  tests/test_st_led_mvp.c        the LED decision's own rules, hand-set inputs
  tests/test_led_compose_gate.c  the same decision fed by the real FX rack

Each mutation edits PRODUCTION SOURCE (src/st_led_mvp.c, src/st_fx.c,
src/st_fx.h), except LM-9, a compile-time override of one constant, and LM-31,
a compile-time switch back to st73's reading of the distortion.

st74 rewrote the layering (opening the overlay changes no light; an engaged
effect owns its LED; the reverse stays on the Track row; the acknowledgement
is all eight LEDs for the master) and three of the measurements. The
mutations of code that no longer exists were replaced, under the same
numbers, by the st74 form of the same failure; LM-31..LM-38 are new. Every mutant must COMPILE; one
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
FXH = f"{SRC}/st_fx.h"
GATES = [
    ("matrix", [f"{SRC}/st_led_mvp.c", f"{SRC}/st_beat_phase.c", f"{SRC}/st_ladder.c",
                f"{TESTS}/test_st_led_mvp.c"]),
    ("rack", [f"{SRC}/st_fx.c", f"{SRC}/st_led_mvp.c", f"{SRC}/st_beat_phase.c",
              f"{TESTS}/test_led_compose_gate.c"]),
]

MUTATIONS = [
    ("LM-1 FX mode darkens every Track LED whose effect is doing nothing (st69, st73)", LED,
     "\t\t\tif (!fx_shows(in, i)) {\n\t\t\t\tcontinue;        /* doing nothing: the LED is the song's */\n",
     "\t\t\tif (!fx_shows(in, i)) {\n\t\t\t\tout->level[ST_LED_TRACK_FIRST + i] = 0u;\n\t\t\t\tcontinue;\n", [],
     "TWO HARDWARE FINDINGS IN ONE LINE: the loop animation disappears inside "
     "FX mode (st69), and entering FX mode makes the LEDs dark until an effect "
     "is triggered (st73)."),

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

    ("LM-7 a reversed stem's glow is laid over an engaged effect's light", LED,
     "\t\tif (in->fx_open && fx_shows(in, i)) {\n",
     "\t\tif (in->fx_open && fx_shows(in, i) && !in->fx_open) {\n", [],
     "Two lights on one LED: a steady glow with a notch in it over a "
     "stutter's flash or an echo's repeats is neither."),

    ("LM-8 the reverse light has no beat notch", LED,
     "\t\tif (notch) {\n\t\t\tout->level[ST_LED_TRACK_FIRST + i] = 0u;\n\t\t} else {\n",
     "\t\tif (notch && !notch) {\n\t\t\tout->level[ST_LED_TRACK_FIRST + i] = 0u;\n\t\t} else {\n", [],
     "A reversed stem is a steady light, which is what a loud stem's meter is."),

    ("LM-9 an effect's light may reach full brightness", None, "", "",
     ["-DST_LED_FX_MAX_OVERRIDE=255u"],
     "An effect at full level is as bright as the loop chase LED."),

    ("LM-10 the filter's light ignores the filtered signal", LED,
     "\t\treturn fx_level_to_light(live ? in->fx_level_filter : 0u, floor,\n",
     "\t\treturn fx_level_to_light(0u, floor,\n", [],
     "The light says the filter is on and nothing about what it is doing."),

    ("LM-11 the distortion's light ignores the driven signal", LED,
     "\t\treturn fx_level_to_light(live ? in->fx_level_dirt : 0u, floor, cap);\n",
     "\t\treturn fx_level_to_light(0u, floor, cap);\n", [],
     "Same, for the distortion."),

    ("LM-12 latched effects vanish when the overlay is shut", LED,
     "\tif (in->playing && in->song_selected) {\n\t\tconst uint8_t f = fx_light(in, 0u, ST_LED_FX_SIDE_FLOOR, ST_LED_FX_SIDE_MAX);\n",
     "\tif (in->playing && in->song_selected && in->fx_open) {\n\t\tconst uint8_t f = fx_light(in, 0u, ST_LED_FX_SIDE_FLOOR, ST_LED_FX_SIDE_MAX);\n", [],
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
     "\t\t\t\tout->level[ST_LED_TRACK_FIRST + i] = (uint8_t)(ST_LED_MAX -\n"
     "\t\t\t\t\t((uint32_t)l * ST_LED_FX_DIP) / ST_LED_FX_MAX);\n",
     "\t\t\t\tout->level[ST_LED_TRACK_FIRST + i] = ST_LED_MAX;\n", [],
     "With a quarter-bar loop the chase never leaves one LED, and that "
     "effect's light is not seen for as long as the loop runs (st70 on the "
     "device)."),

    ("LM-17 the levels are absolute again (st70's fixed dBFS window)", FX,
     "\treturn (uint32_t)(h + ST_FX_VIS_REL_MAX - r);\n",
     "\treturn (h > 45u) ? (uint32_t)(h - 45u) : 1u;\n", [],
     "TOO SUBTLE: a quiet stem's effect light barely moves."),

    ("LM-18 the stutter flashes on every retrigger however short", FX,
     "\t\t\twhile (sh < 3u && (fx->s_play << sh) < ST_FX_VIS_FLASH_MIN) {\n",
     "\t\t\twhile (sh < 3u && (fx->s_play << sh) < 1u) {\n", [],
     "At the shortest fragment the light flickers at 32 Hz: a blur, not a flash."),

    ("LM-19 the filter's reference falls as fast as a sweep", FX,
     "\trf = vis_rel(&v->hold[0], &v->ref[0], lf, half ? 1u : 0u, slow_f);\n",
     "\trf = vis_rel(&v->hold[0], &v->ref[0], lf, half ? 1u : 0u, (v->tick & 7u) == 0u || slow_f);\n", [],
     "The level's own range follows a closing filter down as fast as it "
     "closes, so against its recent peak the signal never looks any quieter."),

    ("LM-20 silence is shown as loud as the effect recently was", FX,
     "\tif (h < ST_FX_VIS_LEVEL_FLOOR) {\n\t\treturn 0u;\n\t}\n", "", [],
     "An effect on a silent stem never returns to its floor."),

    # ---- st73 -----------------------------------------------------------
    ("LM-21 the light map is linear in the level again (st72)", LED,
     "\treturn (uint8_t)(floor + (span * x * x) /\n\t\t\t (ST_LED_FX_LEVEL_SPAN * ST_LED_FX_LEVEL_SPAN));\n",
     "\treturn (uint8_t)(floor + (span * x) / ST_LED_FX_LEVEL_SPAN);\n", [],
     "NOT REACTIVE ENOUGH (st72 on the device): a repeat 12 dB down is still half "
     "as bright, and a transient barely clears the sustain."),

    ("LM-22 an effect's light is held under the chase's ceiling with no chase on the row", LED,
     "\t\t\t\t     loop_chase ? ST_LED_FX_MAX : ST_LED_FX_TRACK_MAX);\n",
     "\t\t\t\t     loop_chase ? ST_LED_FX_MAX : ST_LED_FX_MAX);\n", [],
     "56..150 is under three to one; the device reported the lights as not "
     "reactive enough (st72)."),

    ("LM-23 the echo fills the dark half of the stutter's flash on S3", LED,
     "in->fx_stutter_state == ST_LED_STUT_REPEAT) {\n\t\t\tlift(out, ST_LED_S3, t);\n",
     "in->fx_stutter_state == ST_LED_STUT_REPEAT) {\n\t\t\tlift(out, ST_LED_S3, e > t ? e : t);\n", [],
     "With both time effects on, the retriggers cannot be seen."),

    ("LM-24 the hand takes the whole side row from the effects (st72)", LED,
     "\tif (fx_on_side(in)) {\n",
     "\tif (fx_on_side(in) && !in->scr_on) {\n", [],
     "MASKED: a latched effect's light vanishes for as long as the tape is being "
     "scratched."),

    ("LM-25 the FX target acknowledgement is never drawn", LED,
     "\tif (!in->fx_ack_on || t >= ST_LED_ACK_TOTAL_MS) {\n\t\treturn;\n",
     "\tif (in->fx_ack_on || !in->fx_ack_on) {\n\t\treturn;\n", [],
     "A committed target selection gets no answer (st72)."),

    ("LM-26 the acknowledgement has no dark guard", LED,
     "\tlit = ((t >= a0 && t < a1) || (t >= b0 && t < b1)) ? ST_LED_MAX : 0u;\n",
     "\tlit = ((t < a1) || (t >= b0 && (t < b1 || a0 != 0u))) ? ST_LED_MAX : 0u;\n", [],
     "On the loop chase's own LED, already at full, two flashes with no dark "
     "either side are the chase with one notch in it."),

    ("LM-27 the acknowledgement is one flash", LED,
     "\tlit = ((t >= a0 && t < a1) || (t >= b0 && t < b1)) ? ST_LED_MAX : 0u;\n",
     "\tlit = ((t >= a0 && t < a1) || (t >= b0 && t < b1 && t < a0)) ? ST_LED_MAX : 0u;\n", [],
     "One flash is what a meter does on a snare."),

    ("LM-28 the acknowledgement does not end", LED,
     "\tif (!in->fx_ack_on || t >= ST_LED_ACK_TOTAL_MS) {\n\t\treturn;\n",
     "\tif (!in->fx_ack_on || t >= 100000u) {\n\t\treturn;\n", [],
     "The Track LED stays dark after the flashes instead of going back to the layers."),

    ("LM-29 the acknowledgement is on the wrong Track LED", LED,
     "\tout->level[ST_LED_TRACK_FIRST + (in->fx_ack_stem & 3u)] = lit;\n",
     "\tout->level[ST_LED_TRACK_FIRST + ((in->fx_ack_stem + 1u) & 3u)] = lit;\n", [],
     "The answer names a stem that was not chosen."),

    ("LM-30 the distortion's level is peak-relative again (st72)", FX,
     "\trel = vis_against_avg(h, avg, slow);\n",
     "\trel = vis_against_avg(h, avg, slow);\n"
     "\trel = (uint32_t)ST_FX_VIS_REL_MAX - ((*avg > h) ? (uint32_t)(*avg - h) : 0u);\n", [],
     "A driven signal sits at the top of a peak-relative window all the time: "
     "the light the device reported as nearly static."),

    ("LM-15 the parameter bar is not drawn", LED,
     "\t\tif (in->fx_param_show) {\n", "\t\tif (in->fx_param_show && !in->fx_open) {\n", [],
     "Moving a parameter shows nothing."),

    # ---- st74 ---------------------------------------------------------------
    ("LM-31 the distortion's light is read from what comes OUT of it (st70..st73)", None,
     "", "", ["-DST_FX_VIS_DIRT_OUTPUT"],
     "At a stem's ordinary level the stage flattens an accent 10 dB high to 4 "
     "dB: the light has almost nothing to show on exactly the loud material a "
     "distortion is used on. The st73 hardware finding."),

    ("LM-32 the filter's light is its level against its recent peak alone (st71..st73)", FX,
     "\t\trf = (rf + cf + 1u) / 2u;\n",
     "\t\trf = rf + (cf & 0u);\n", [],
     "A note 6 dB down is still 56% of the way up: over a bass line or a pad "
     "the light hardly moves. The st73 hardware finding."),

    ("LM-33 the filter's light does not show where the cutoff is", LED,
     "\t\tconst uint32_t cut = (span * (100u - ST_LED_FX_FILTER_SHUT) * pos) / (100u * 20u);\n",
     "\t\tconst uint32_t cut = (span * (100u - ST_LED_FX_FILTER_SHUT) * pos * 0u) / (100u * 20u);\n", [],
     "Turning the filter is seen only when, seconds later, the level's own "
     "range has caught up with it."),

    ("LM-34 the master's acknowledgement is one Track LED", LED,
     "\tif (in->fx_ack_all) {\n",
     "\tif (in->fx_ack_all && !in->fx_ack_on) {\n", [],
     "MISSING MASTER ACKNOWLEDGEMENT: entering FX mode, and sending the target "
     "home, flash a stem's LED -- the answer for a different question."),

    ("LM-35 a stem's acknowledgement lights all eight LEDs", LED,
     "\tif (in->fx_ack_all) {\n",
     "\tif (in->fx_ack_all || in->fx_ack_on) {\n", [],
     "Every answer is the master's: which stem was chosen is not said."),

    ("LM-36 an engaged effect's light is laid over its stem's meter, not instead of it", LED,
     "\t\t\t\tout->level[ST_LED_TRACK_FIRST + i] = l;\n",
     "\t\t\t\tlift(out, (uint8_t)(ST_LED_TRACK_FIRST + i), l);\n", [],
     "EFFECT MODULATION MASKED: the meter shows through the dark half of a "
     "stutter's flash and between an echo's repeats, filling in exactly the "
     "gaps that make those lights what they are."),

    ("LM-37 opening the overlay takes the side row from the song (st70..st73)", LED,
     "\t\tif (in->fx_param_show) {\n",
     "\t\tfor (i = 0; i < ST_LED_SIDE_COUNT; i++) {\n"
     "\t\t\tout->level[ST_LED_SIDE_FIRST + i] = 0u;\n\t\t}\n"
     "\t\tif (in->fx_param_show) {\n", [],
     "BASE LED EXTINCTION IN FX MODE, the other row: the beat and the loop "
     "marker go out for as long as the overlay is open."),

    ("LM-39 a transition's blip is not confined to its 60 ms (st83)", LED,
     "\t\tif ((!moving && !incoming) || in->mash_ms % period >= ST_LED_MASH_BLIP_MS) {\n",
     "\t\tif ((!moving && !incoming) || in->mash_ms % period >= period) {\n", [],
     "A stem on the incoming song has its Track LED inverted for as long as the "
     "transition is armed: the beat pulse, the meter and the effect lights on "
     "that LED are gone."),
    ("LM-40 a transition blips every Track LED, part of it or not (st83)", LED,
     "\t\tif ((!moving && !incoming) || in->mash_ms % period >= ST_LED_MASH_BLIP_MS) {\n",
     "\t\tif ((!moving && !incoming && period == 0u) || in->mash_ms % period >= ST_LED_MASH_BLIP_MS) {\n", [],
     "Arming a transition disturbs the lights of stems that have not moved."),
    ("LM-41 a transition's lights are drawn when nothing is playing (st83)", LED,
     "\tif (!in->mash_on || !in->playing || !in->song_selected) {\n",
     "\tif (!in->mash_on) {\n", [],
     "The battery gauge and the stopped display are written over."),
    ("LM-42 a transition's blips are drawn over the answers to gestures (st83)", LED,
     "\tlayer_mash(in, out);\n\n\t/* 5. THE FX ACKNOWLEDGEMENT (st73/st74): all eight LEDs or one Track\n\t *    LED, 280 ms. */\n\tlayer_fx_ack(in, out);\n\n\t/* 6. SONG NAVIGATION (st78): the Track row, 180-250 ms, then gone. */\n\tlayer_nav(in, out);\n",
     "\t/* 5. THE FX ACKNOWLEDGEMENT (st73/st74): all eight LEDs or one Track\n\t *    LED, 280 ms. */\n\tlayer_fx_ack(in, out);\n\n\t/* 6. SONG NAVIGATION (st78): the Track row, 180-250 ms, then gone. */\n\tlayer_nav(in, out);\n\tlayer_mash(in, out);\n", [],
     "An arm, a cancel or a song change is confirmed with holes in it."),
    ("LM-38 the lights draw whichever word is current when they look (st70..st73)", FXH,
     "\treturn (w & ~0x7FFFu) | (f0 > f1 ? f0 : f1) | ((e0 > e1 ? e0 : e1) << 5) |\n"
     "\t       ((d0 > d1 ? d0 : d1) << 10);\n",
     "\treturn w | ((f0 & f1 & e0 & e1 & d0 & d1) & 0u);\n", [],
     "A flash that falls between two of the lights' frames is drawn at "
     "whatever is left of it, or not at all: every repeat a different height "
     "for no musical reason."),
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
