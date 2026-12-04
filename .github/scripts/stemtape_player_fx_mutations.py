#!/usr/bin/env python3
"""
stemtape_player_fx_mutations.py -- prove the FX gates go red when the rack or
its insertion is broken, one way at a time (st69).

Each mutation edits PRODUCTION SOURCE (src/st_fx.c, src/st_fx.h or
src/st_fx_insert.h) and re-runs the gate that should notice:

  DSP   tests/test_fx_gate.c          the rack's rendered samples
  WIRE  tests/test_fx_wiring_gate.c   the rack inside the render path

Several re-introduce exactly what st68 did (marked st68). Every mutant must
COMPILE and fail for a behavioural reason; one that does not build proves
nothing and is a hole.

Usage: stemtape_player_fx_mutations.py [report.md]   (from the repository root)
"""

import os
import shutil
import subprocess
import sys
import tempfile

SRC = "firmware/stemtape_player/src"
TESTS = "firmware/stemtape_player/tests"
FXC = f"{SRC}/st_fx.c"
FXH = f"{SRC}/st_fx.h"
INS = f"{SRC}/st_fx_insert.h"

GATES = {
    "DSP": ([f"{SRC}/st_fx.c", f"{SRC}/st_fx_ctl.c", f"{TESTS}/test_fx_gate.c"],
            "FX GATE PASSED"),
    "WIRE": ([f"{SRC}/st_fx.c", f"{SRC}/st_fx_ctl.c", f"{SRC}/st_sector_v11.c",
              f"{SRC}/st_stem_mix.c", f"{TESTS}/test_fx_wiring_gate.c"],
             "FX WIRING GATE PASSED"),
}

# (name, gate, file, old, new, what it re-introduces)
MUTATIONS = [
    ("FX-1 the filter's resonance is doubled", "DSP", FXC,
     "#define FILTER_K_Q28 214748365\n", "#define FILTER_K_Q28 107374182\n",
     "A 2 dB lift at the cutoff becomes 8 dB: the response is not the one "
     "st_fx.h states."),

    ("FX-2 the filter's coefficients step once per block", "DSP", FXC,
     "\t\t\tfx->f_da[2] = (fx->f_at[2] - fx->f_a[2]) / (int32_t)ST_FX_BLOCK_FRAMES;\n"
     "\t\t\tfx->glide_left = (uint16_t)ST_FX_BLOCK_FRAMES;\n",
     "\t\t\tfx->f_da[2] = (fx->f_at[2] - fx->f_a[2]) / (int32_t)ST_FX_BLOCK_FRAMES;\n"
     "\t\t\tfx->f_da[0] = fx->f_da[1] = fx->f_da[2] = 0;\n",
     "The cutoff moves in steps at the block rate: zipper noise on a sweep."),

    ("FX-3 the filter's cutoff jumps to the parameter", "DSP", FXH,
     "#define ST_FX_FILTER_GLIDE_PER_BLOCK 12", "#define ST_FX_FILTER_GLIDE_PER_BLOCK 100000",
     "A parameter step is a quarter-octave jump of the cutoff inside one block."),

    ("FX-4 the filter keeps its state across a release", "DSP", FXC,
     "\t\tmemset(fx->f_ic1, 0, sizeof(fx->f_ic1));\n"
     "\t\tmemset(fx->f_ic2, 0, sizeof(fx->f_ic2));\n", "",
     "Re-pressing the filter starts a recursive filter from an unrelated "
     "moment's history: a click on every press."),

    ("FX-5 the distortion's trim ignores the drive (st68)", "DSP", FXC,
     "\t\tconst int32_t trim = dirt_trim_q25[m[ST_FX_DIRT]];\n",
     "\t\tconst int32_t trim = dirt_trim_q25[0];\n",
     "Level follows the drive: a nominal signal comes out up to 12 dB louder."),

    ("FX-6 the distortion rectifies", "DSP", FXC,
     "\ty = mul_hi(y, trim_q25);                        /* Q30 * Q25 >> 32 = Q23 */\n"
     "\treturn (y ^ sgn) - sgn;\n",
     "\ty = mul_hi(y, trim_q25);                        /* Q30 * Q25 >> 32 = Q23 */\n"
     "\treturn y;\n",
     "The curve is no longer odd: DC and even harmonics, a different sound."),

    ("FX-7 the distortion never uses the paired evaluation", "DSP", FXH,
     "#define ST_FX_DIRT_PAIR_FROM 9u", "#define ST_FX_DIRT_PAIR_FROM 99u",
     "At the hardest drive a 5 kHz tone's inharmonic energy is back near "
     "st68's level."),

    ("FX-8 the distortion's drive steps without a glide", "DSP", FXC,
     "\t\t\tfx->d_dtrim = (trim - fx->d_trim) / (int32_t)ST_FX_BLOCK_FRAMES;\n"
     "\t\t\tfx->glide_left = (uint16_t)ST_FX_BLOCK_FRAMES;\n",
     "\t\t\tfx->d_dtrim = (trim - fx->d_trim) / (int32_t)ST_FX_BLOCK_FRAMES;\n"
     "\t\t\tfx->d_ddrive = 0;\n\t\t\tfx->d_dtrim = 0;\n",
     "The run-length invariance and sweep checks see a stepped parameter."),

    ("FX-9 the echo has no dry path (st68)", "DSP", FXC,
     "\t\tio[2u * k] = clamp_q23(xl + rep);\n\t\tio[2u * k + 1u] = clamp_q23(xr + rep);\n",
     "\t\tio[2u * k] = clamp_q23(rep);\n\t\tio[2u * k + 1u] = clamp_q23(rep);\n",
     "Engaging the echo replaces the source with its repeats: a gap, then the "
     "stem a dotted sixteenth late."),

    ("FX-10 the echo's feedback is tripled", "DSP", FXC,
     "\t\tline[wi] = sat16((snd + mul_q26(rep, fb)) >> 8);\n",
     "\t\tline[wi] = sat16((snd + 3 * mul_q26(rep, fb)) >> 8);\n",
     "A loop gain above 1: repeats grow instead of decaying."),

    ("FX-11 the echo is cut on release (st68)", "DSP", FXC,
     "\t\t\tfx->e_tail = fx->e_len * echo_tail_repeats[m[ST_FX_ECHO]] +\n",
     "\t\t\tfx->e_tail = 0u * echo_tail_repeats[m[ST_FX_ECHO]] +\n",
     "The repeats stop with the button instead of ringing out."),

    ("FX-12 the echo keeps sending after release", "DSP", FXC,
     "\tconst int32_t send = engaged ? ECHO_SEND_Q26 : 0;\n",
     "\tconst int32_t send = ECHO_SEND_Q26;\n",
     "Audio played after the button is let go is still echoed."),

    ("FX-13 the echo line is never emptied", "DSP", FXC,
     "\t\t\tfx->e_written = 0u;\n\t\t\tfx->e_lp = 0;\n",
     "\t\t\tfx->e_lp = 0;\n",
     "A later press replays whatever an earlier use left in the line."),

    ("FX-14 the echo's read point jumps on a retime", "DSP", FXC,
     "\t\t\t\tfx->e_len_old = fx->e_len;\n\t\t\t\tfx->e_len = len;\n"
     "\t\t\t\tfx->e_xfade = ST_FX_ENGAGE_FRAMES;\n",
     "\t\t\t\tfx->e_len_old = fx->e_len;\n\t\t\t\tfx->e_len = len;\n"
     "\t\t\t\tfx->e_xfade = 0u;\n",
     "Changing the delay (parameter or pitch) is a discontinuity in the "
     "repeats."),

    ("FX-15 tempo-locked lengths ignore the pitch", "DSP", FXC,
     "\t\t} else if (rate_q16 == ST_FX_RATE_ONE) {\n",
     "\t\t} else if (rate_q16 != 0u) {\n",
     "Echo and stutter stay locked to the song's tempo, not the tempo heard: "
     "off the beat as soon as the rocker moves."),

    ("FX-16 the stutter starts already repeating", "DSP", FXC,
     "\t\tfx->s_state = ST_FX_STUT_FIRST;\n", "\t\tfx->s_state = ST_FX_STUT_REPEAT;\n",
     "The first fragment is not heard as played, and what repeats was never "
     "captured."),

    ("FX-17 the stutter captures nothing", "DSP", FXC,
     "\t\t\t\tbuf[fill++] = (int16_t)(((xl >> 1) + (xr >> 1)) >> 8);\n",
     "\t\t\t\tbuf[fill++] = 0;\n",
     "It repeats silence: the amplitude gate st68 had, minus the audio."),

    ("FX-18 the stutter's retriggers are bare jumps", "DSP", FXC,
     "\t\t\t\tif (pos < (1u << sshift)) {\n"
     "\t\t\t\t\tconst int32_t c = (int32_t)buf[cont + pos];\n",
     "\t\t\t\tif (pos > play) {\n"
     "\t\t\t\t\tconst int32_t c = (int32_t)buf[cont + pos];\n",
     "Each retrigger is a step from the fragment's end to its start: a click "
     "per repeat."),

    ("FX-19 the stutter releases with a cut", "DSP", FXC,
     "\t\t\t\tif (w != target) {\n\t\t\t\t\tw = wet_toward(w, target);\n\t\t\t\t}\n"
     "\t\t\t\tio[0] = mix_wet(xl, s, w);\n",
     "\t\t\t\tif (w != target) {\n\t\t\t\t\tw = target;\n\t\t\t\t}\n"
     "\t\t\t\tio[0] = mix_wet(xl, s, w);\n",
     "Letting go switches from the fragment to the live signal in one sample."),

    ("FX-20 a stutter division is wrong", "DSP", FXC,
     "static const uint8_t stutter_per_beat[7] = { 2u, 3u, 4u, 6u, 8u, 12u, 16u };",
     "static const uint8_t stutter_per_beat[7] = { 2u, 3u, 5u, 6u, 8u, 12u, 16u };",
     "The default fragment is a fifth of a beat: not a note division."),

    ("FX-21 a shorter division mid-hold is ignored", "DSP", FXC,
     "\t\t\tplay = (fx->s_want != 0u && fx->s_want < fx->s_len) ? fx->s_want\n"
     "\t\t\t\t\t\t\t\t\t     : fx->s_len;\n",
     "\t\t\tplay = fx->s_len;\n",
     "The parameter cannot shorten a held stutter."),

    ("FX-22 the filter drops an integrator state between runs", "DSP", FXC,
     "\tfx->f_ic1[0] = l1;\n\tfx->f_ic2[0] = l2;\n\tfx->f_ic1[1] = r1;\n",
     "\tfx->f_ic2[0] = l2;\n\tfx->f_ic1[1] = r1;\n",
     "How the transport splits a block into runs changes the audio: the left "
     "channel's filter restarts at every run boundary."),

    ("FX-23 the rack's plan forgets the echo's tail", "DSP", FXC,
     "\t\t     fx->wet[ST_FX_ECHO] != 0u || fx->e_tail != 0u)) {\n",
     "\t\t     fx->wet[ST_FX_ECHO] != 0u)) {\n",
     "The echo stops being processed the block after its send ramp ends."),

    ("FI-1 STEM scope parks the whole mix as the remainder", "WIRE", INS,
     "\tx->rest[2u * k]      = (int32_t)mix_l - st_fx_ins_term(dry_l, gain_q8);\n",
     "\tx->rest[2u * k]      = (int32_t)mix_l;\n",
     "The target stem is in the output twice: once dry, once processed."),

    ("FI-2 STEM scope re-adds the stem at unity, not at its fader", "WIRE", INS,
     "\t*out_l = st_fx_ins_sat16(x->rest[2u * k] + st_fx_ins_term(wet_l, gain_q8));\n",
     "\t*out_l = st_fx_ins_sat16(x->rest[2u * k] + st_fx_ins_term(wet_l, 256));\n",
     "A stem with its fader down comes back at full level while an effect is "
     "on it."),

    ("FI-3 the stem is handed to the rack unshifted", "WIRE", INS,
     "\tx->work[2u * k]      = dry_l * (1 << ST_FX_STEM_SHIFT);\n",
     "\tx->work[2u * k]      = dry_l;\n",
     "A 16-bit sample in a Q23 rack: 48 dB down the distortion curve, where "
     "it does nothing."),

    ("FI-4 GLOBAL scope returns at the wrong scale", "WIRE", INS,
     "\t*out_l = st_fx_ins_sat16(x->work[2u * k] >> 8);\n",
     "\t*out_l = st_fx_ins_sat16(x->work[2u * k] >> 7);\n",
     "Opening FX in GLOBAL scope doubles the left channel."),

    ("FI-5 the per-stem term floors instead of rounding toward zero", "WIRE", INS,
     "\treturn (p + ((p >> 31) & (ST_STEM_MIX_GAIN_UNITY_Q8 - 1))) >>\n"
     "\t       ST_STEM_MIX_GAIN_UNITY_SHIFT;\n",
     "\treturn p >> ST_STEM_MIX_GAIN_UNITY_SHIFT;\n",
     "A processed stem re-enters the mix one count off the mixer's own "
     "arithmetic on negative samples."),

    ("FI-6 STEM scope is inserted on the whole mix", "WIRE", INS,
     "\tif (stem_scope) {\n\t\treturn ST_FX_INS_STEM;\n\t}\n",
     "\tif (stem_scope) {\n\t\treturn ST_FX_INS_GLOBAL;\n\t}\n",
     "An effect meant for one stem processes all four."),
]


def build_and_run(root, gate):
    files, ok_line = GATES[gate]
    binp = os.path.join(root, "gate")
    cc = subprocess.run(
        ["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", f"-I{SRC}", f"-I{TESTS}",
         *files, "-o", binp, "-lm"],
        capture_output=True, text=True, cwd=root)
    if cc.returncode != 0:
        err = [ln for ln in cc.stderr.strip().split("\n") if "error" in ln]
        return "nobuild", (err[0] if err else cc.stderr.strip().split("\n")[0])
    try:
        run = subprocess.run([binp], capture_output=True, text=True, cwd=root, timeout=900)
    except subprocess.TimeoutExpired:
        return "red", "did not terminate within 900 s"
    out = run.stdout
    fails = [ln.strip() for ln in out.split("\n")
             if ln.strip().startswith("FAIL") or ln.strip().startswith("[FAIL]")]
    if run.returncode == 0:
        passed = [ln for ln in out.split("\n") if ok_line in ln]
        return "green", (passed[0] if passed else out.strip().split("\n")[-1])
    if run.returncode < 0:
        return "red", f"killed by signal {-run.returncode} (a crash is not a behavioural failure -- tighten this mutation)"
    first = fails[0] if fails else out.strip().split("\n")[-1]
    first = first.split(": ", 2)[-1] if ": " in first else first
    return "red", f"{len(fails)} failure(s); first: {first[:150]}"


def in_copy(root, path, old, new, gate):
    with tempfile.TemporaryDirectory() as work:
        os.makedirs(os.path.join(work, "firmware/stemtape_player"))
        for sub in ("src", "tests"):
            shutil.copytree(os.path.join(root, "firmware/stemtape_player", sub),
                            os.path.join(work, "firmware/stemtape_player", sub))
        # the wiring gate opens its fixture relative to the repository root
        os.symlink(os.path.join(root, "handoff"), os.path.join(work, "handoff"))
        if path is not None:
            full = os.path.join(work, path)
            text = open(full, encoding="utf-8").read()
            n = text.count(old)
            if n != 1:
                return "anchor", f"{path}: {n} occurrences"
            open(full, "w", encoding="utf-8").write(text.replace(old, new))
        return build_and_run(work, gate)


def main():
    root = os.getcwd()
    for path in (FXC, FXH, INS):
        if not os.path.exists(os.path.join(root, path)):
            print(f"FATAL: {path} not found (run from the repository root)", file=sys.stderr)
            return 1

    report = ["# FX rack and insertion: mutation results", ""]
    for gate in GATES:
        status, detail = in_copy(root, None, "", "", gate)
        if status != "green":
            print(f"FATAL: the unmutated {gate} gate is not green: {detail}", file=sys.stderr)
            return 1
        print(f"baseline {gate}: {detail}")
        report.append(f"Baseline ({gate}, unmutated): `{detail.strip()}`")
    report += ["", "| # | Mutation | Gate | Result | What it re-introduces |", "|---|---|---|---|---|"]

    holes = 0
    for name, gate, path, old, new, why in MUTATIONS:
        status, detail = in_copy(root, path, old, new, gate)
        if status == "red" and "killed by signal" not in detail:
            verdict = f"red -- {detail}"
        elif status == "red":
            holes += 1
            verdict = f"**CRASHED -- proves nothing** ({detail})"
        elif status == "nobuild":
            holes += 1
            verdict = f"**DID NOT COMPILE -- proves nothing** ({detail})"
        elif status == "anchor":
            holes += 1
            verdict = f"**ANCHOR NOT FOUND EXACTLY ONCE** ({detail})"
        else:
            holes += 1
            verdict = "**STILL PASSES -- HOLE**"
        print(f"{'ok  ' if verdict.startswith('red') else 'HOLE'}  {name}: {verdict}")
        tag, rest = name.split(" ", 1)
        report.append(f"| {tag} | {rest} | {gate} | {verdict.replace('|', '/')} | {why} |")

    report.append("")
    if holes:
        report.append(f"**{holes} mutation(s) did not turn its gate red.**")
    else:
        report.append(f"All {len(MUTATIONS)} mutations compile and turn their gate red.")
        report.append("")
        report.append("What this does not prove: that an effect sounds convincing, or "
                      "what it costs on the device. It proves the gates can tell the "
                      "rack and its insertion from each of these broken ones, in the "
                      "code the firmware links.")
    if len(sys.argv) > 1:
        with open(sys.argv[1], "w", encoding="utf-8") as fh:
            fh.write("\n".join(report) + "\n")
    print()
    print("\n".join(report[-6:]))
    return 1 if holes else 0


if __name__ == "__main__":
    sys.exit(main())
