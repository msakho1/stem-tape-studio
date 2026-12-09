#!/usr/bin/env python3
"""
stemtape_player_transport_mutations.py -- prove tests/test_transport_gate.c
goes red when the shared transport is broken, one way at a time.

WHAT IS MUTATED. Unlike the older mutation scripts, which mutate a gate's own
model of main.c, almost every mutation here edits PRODUCTION SOURCE --
src/st_transport.h, src/st_stem_stream.c, src/st_stem_bufmbox.c -- because the
gate links that source. A red mutant is therefore a statement about the code
the firmware runs. Each mutation re-introduces one of the defects st67
removed, so the mutant's failure text doubles as the "before" measurement.

Three mutations (T-10, T-16, T-20) are compile-time switches in the gate instead: the
lines they stand for live in main.c (the reverse-release block and
stem_render_run()), which only the ARM toolchain can compile. The wiring check
(.github/scripts/stemtape_player_stem_playback_wiring_check.py, J-3 and J-4)
is what pins main.c to the fixed form; these two show the gate would notice
the unfixed one.

EVERY MUTANT MUST COMPILE and must FAIL FOR A BEHAVIOURAL REASON. A mutant
that does not build proves nothing, and is reported as a hole.

Usage: stemtape_player_transport_mutations.py [report.md]
"""

import os
import shutil
import subprocess
import sys
import tempfile

SRC = "firmware/stemtape_player/src"
GATE = "firmware/stemtape_player/tests/test_transport_gate.c"
DEPS = [f"{SRC}/st_stem_stream.c", f"{SRC}/st_stem_bufmbox.c", f"{SRC}/st_pitch.c",
        f"{SRC}/st_planar.c", f"{SRC}/st_sector_v11.c", f"{SRC}/st_crc32.c",
        f"{SRC}/st_checksum32.c"]
XP = f"{SRC}/st_transport.h"
STREAM = f"{SRC}/st_stem_stream.c"
MBOX = f"{SRC}/st_stem_bufmbox.c"
CUR = f"{SRC}/st_rs_cursor.h"

# (name, file or None, old, new, extra cflags, why)
MUTATIONS = [
    ("T-1 a stall advances every head by one frame (st66, root cause A)", XP,
     "\t\tif (!resident[k]) {\n\t\t\tst_stream_mark_underrun(&s[k]);\n\t\t}\n",
     "\t\t(void)st_stream_advance_frames(&s[k], 1u);\n", [],
     "The st66 call. A starved head freezes and every resident head moves one "
     "frame per stalled block."),

    ("T-2 the commit advances each head only if it is resident (root cause B)", XP,
     "\t\t\t\t\t: st_stream_advance_position(&s[k], g_used);\n",
     "\t\t\t\t\t: st_stream_advance_frames(&s[k], g_used);\n", [],
     "Residency decides WHERE a stem is again: a stem playing on silent past "
     "patience is left behind by the other three."),

    ("T-3 a mailbox hold is released only when all four stems miss (root cause D)", XP,
     "\t\tif (resident[k] && !from_pin[k]) {\n"
     "\t\t\tcontinue;       /* decoding out of its ring: the hold stands */\n"
     "\t\t}\n",
     "\t\t(void)from_pin;\n"
     "\t\tif (resident[0] || resident[1] || resident[2] || resident[3]) {\n"
     "\t\t\tcontinue;\n"
     "\t\t}\n", [],
     "The st66 rule. A stem that seeks alone onto the slot it still holds can "
     "never be refilled while any other stem is resident."),

    ("T-4 the backstop wraps while a seamed wrap is pending (root cause E)", XP,
     "\tconst bool group_due = st_xport_ordinary(&s[tr]) && pend == 0u &&\n",
     "\tconst bool group_due = st_xport_ordinary(&s[tr]) && (pend == 0u || pend != 0u) &&\n",
     [],
     "A second, un-ducked jump on top of the one already on its way: twice the "
     "seeks, twice the ring invalidations, and the click the duck exists to "
     "remove."),

    ("T-5 the wrap arms 128 SOURCE frames before the end (root cause C)", XP,
     "\tif (pos + seam_src < lp_end) {\n\t\treturn false;\n\t}\n\t*jump_to   = lp_lo;\n",
     "\tif (pos + ST_SEAM_FRAMES < lp_end) {\n\t\treturn false;\n\t}\n"
     "\t*jump_to   = lp_lo;\n", [],
     "The st66 arming test. Off unity it disagrees with the frame the clamp "
     "lands the transport on."),

    ("T-6 the seam counts the distance in SOURCE frames (root cause C)", XP,
     "\tst_seam_begin_in(seam, st_xport_out_to_boundary(lp_end - pos, frac, rate_q16));\n",
     "\t(void)frac;\n\t(void)rate_q16;\n"
     "\tst_seam_begin_in(seam, (uint16_t)(lp_end - pos));\n", [],
     "The st66 countdown: source frames handed to a counter that ticks output "
     "frames. Below 1x the jump comes early and every lap is short."),

    ("T-7 only the countdown ends a lap, not the boundary", XP,
     "\tif (st_seam_jump_due(seam)) {\n\t\treturn true;\n\t}\n"
     "\tif (!st_xport_ordinary(tr)) {\n\t\treturn false;\n\t}\n",
     "\tif (st_seam_jump_due(seam)) {\n\t\treturn true;\n\t}\n"
     "\tif (!st_xport_ordinary(tr) || armed_dir != 99) {\n\t\treturn false;\n\t}\n", [],
     "A countdown one frame long lets the transport sit on the boundary and "
     "then play past it."),

    ("T-8 the authoritative wrap moves only the master", XP,
     "\t\tif (!st_xport_ordinary(&s[k])) {\n\t\t\tcontinue;\n\t\t}\n"
     "\t\tif (st_stream_seek(&s[k], to)) {\n",
     "\t\tif (k != tr) {\n\t\t\tcontinue;\n\t\t}\n"
     "\t\tif (st_stream_seek(&s[k], to)) {\n", [],
     "What st65's positional guard did at pitch: the master wraps, the others "
     "do not."),

    ("T-9 the authoritative wrap drags a reversed stem with it", XP,
     "\t\tif (!st_xport_ordinary(&s[k])) {\n\t\t\tcontinue;\n\t\t}\n"
     "\t\tif (st_stream_seek(&s[k], to)) {\n",
     "\t\tif (st_stream_seek(&s[k], to)) {\n", [],
     "Per-track reverse inside a loop would be thrown to loop_start on every "
     "wrap."),

    ("T-10 a reverse release zeroes the rejoining lane's fraction (root cause F)", None,
     "", "", ["-DTG_REJOIN_FRAC_ZERO"],
     "The st66 rejoin, switched on in the gate's transcription of main.c's "
     "reverse block (wiring J-3 pins main.c itself)."),

    ("T-11 the invariant check finds a displaced stem and leaves it there", XP,
     "\t\t\tst_stream_follow(&s[k], &s[tr]);\n",
     "\t\t\t(void)0;\n", [],
     "Counting a violation is not repairing it."),

    ("T-12 patience never runs out: one dead stem holds the mix for ever", XP,
     "\t\tif (p->stall_blocks >= ST_XPORT_STALL_PATIENCE_BLOCKS) {\n",
     "\t\tif (p->stall_blocks >= 60000u) {\n", [],
     "The pure stall policy. Synchronised, and silent."),

    ("T-13 no patience at all: any partial miss plays on with stems missing", XP,
     "\t\tif (p->degraded) {\n\t\t\treturn ST_XPORT_PLAY;\n\t\t}\n",
     "\t\tif (p->degraded || !p->degraded) {\n\t\t\treturn ST_XPORT_PLAY;\n\t\t}\n", [],
     "Every late read becomes a stem dropping out and re-entering on its own."),

    ("T-14 the producer overwrites a slot that still names its old sector (root cause G)",
     MBOX,
     "\t\tst_atomic_set_sc(&mb->slot_sector[slot + i], ST_STEM_MBOX_NO_SECTOR);\n",
     "\t\t(void)0;\n", [],
     "No claim before the write: a head that comes back to that sector decodes "
     "a buffer mid-rewrite."),

    ("T-15 a sector adopted from the pin outlives the pin (root cause H)", XP,
     "\tif (*pin_adopted) {\n\t\t*pin_adopted = false;\n\t\tst_stream_drop_sector(st);\n\t}\n",
     "\tif (*pin_adopted) {\n\t\t*pin_adopted = false;\n\t}\n", [],
     "The stream still says resident, the pin is gone, and the lane decodes "
     "whatever ring slot it used last."),

    ("T-16 the unity path leaves stale interpolator history marked valid (root cause I)",
     None, "", "", ["-DTG_UNITY_KEEPS_STALE_PREV"],
     "Switched on in the gate's transcription of stem_render_run() (wiring J-4 "
     "pins main.c itself)."),

    ("T-17 the transport is not landed on the arming frame", XP,
     "\t\tif (run > to_arm) {\n\t\t\trun = to_arm;\n\t\t}\n",
     "\t\t(void)to_arm;\n", [],
     "The fade starts wherever a run happens to end: a partial duck and a "
     "louder join."),

    ("T-18 advance_position freezes a head whose sector is missing", STREAM,
     "\t\tst->state = ST_STREAM_UNDERRUN;\n\t}\n\n\tst->song_frame += count;\n",
     "\t\tst->state = ST_STREAM_UNDERRUN;\n\t\treturn ST_STREAM_TICK_UNDERRUN;\n\t}\n\n"
     "\tst->song_frame += count;\n", [],
     "st_stream_advance_frames()'s own rule, in the one primitive that exists "
     "so the shared position does not obey it."),
    # ---- st68: pitched reverse, and the release fade -----------------------
    ("T-19 a reversed stem asks for needed - refill again (st67: one sector per read)", XP,
     "\t\tif (!resident) {\n\t\t\treturn b * refill;\n\t\t}\n"
     "\t\tif (!st->reverse && from_pin && back_req != ST_XPORT_NO_REQ) {\n"
     "\t\t\treturn back_req;\n\t\t}\n"
     "\t\treturn (b > 0u) ? (b - 1u) * refill : 0u;\n",
     "\t\t(void)b;\n\t\t(void)back_req;\n\t\tif (!resident) {\n\t\t\treturn needed;\n\t\t}\n"
     "\t\treturn (needed >= refill) ? needed - refill : 0u;\n", [],
     "The st67 reverse request: every sector the reversed stem walks back into "
     "costs a whole read, fixed overhead and all."),

    ("T-20 one reversed stem takes all four lanes off the shared cursor (st67)", None,
     "", "", ["-DTG_NO_GROUP"],
     "The st67 render path, switched on in the gate's transcription of "
     "stem_render_run() (wiring J-7 pins main.c itself)."),

    ("T-21 the group predicate never finds a group", CUR,
     "\t\tif (n >= 2u) {\n\t\t\t*lead_out = lead;\n",
     "\t\tif (n >= 5u) {\n\t\t\t*lead_out = lead;\n", [],
     "The production predicate refusing every group: the same as st67, from "
     "the header side."),

    ("T-22 the group predicate ignores the fraction", CUR,
     "\t\t\t    src_avail[sp]      == src_avail[lead]      &&\n"
     "\t\t\t    frac[sp]           == frac[lead]           &&\n"
     "\t\t\t    prev_valid[sp]     == prev_valid[lead]) {\n"
     "\t\t\t\tmask |= 1u << sp;\n",
     "\t\t\t    src_avail[sp]      == src_avail[lead]      &&\n"
     "\t\t\t    prev_valid[sp]     == prev_valid[lead] && frac != NULL) {\n"
     "\t\t\t\tmask |= 1u << sp;\n", [],
     "Lanes at different sub-sample phases rendered as one cursor."),

    ("T-23 the group walk decodes the lead's bytes for every member", CUR,
     "\t\t\t\tsp = (uint32_t)__builtin_ctz(m);\n\t\t\t\tif (idx[sp] == pidx) {\n"
     "\t\t\t\t\tprev->stem_l[sp] = nxt->stem_l[sp];\n"
     "\t\t\t\t\tprev->stem_r[sp] = nxt->stem_r[sp];\n"
     "\t\t\t\t} else {\n\t\t\t\t\tst_pl_decode_stem_inline(grp[sp], pidx,\n",
     "\t\t\t\tsp = (uint32_t)__builtin_ctz(m);\n\t\t\t\tif (idx[sp] == pidx) {\n"
     "\t\t\t\t\tprev->stem_l[sp] = nxt->stem_l[sp];\n"
     "\t\t\t\t\tprev->stem_r[sp] = nxt->stem_r[sp];\n"
     "\t\t\t\t} else {\n\t\t\t\t\tst_pl_decode_stem_inline(grp[lead], pidx,\n", [],
     "Sharing the walk is only legitimate because the audio stays per lane."),

    ("T-24 the grouped fetch reads every lane at lane 0's index", CUR,
     "\t\tst_pl_decode_stem_inline(grp[sp], idx[sp], &nxt->stem_l[sp], &nxt->stem_r[sp]);\n",
     "\t\tst_pl_decode_stem_inline(grp[sp], idx[0], &nxt->stem_l[sp], &nxt->stem_r[sp]);\n",
     [],
     "A reversed lane rendered at the forward stems' position."),

    ("T-25 an abandoned wrap's fade is left to run down to silence (st67)", XP,
     "\t\t*pend = 0u;\n\t\tst_seam_cancel(seam);\n",
     "\t\t*pend = 0u;\n\t\t(void)seam;\n", [],
     "The release dip: a loop released inside the last fade of a lap fades to "
     "zero gain with no wrap at the bottom."),

    ("T-26 a head being brought back runs past the frame its fade was to end on (st82)", XP,
     "\t\treturn seam_hi;\n\t}\n\treturn lp_end;\n",
     "\t\treturn lp_end;\n\t}\n\treturn lp_end;\n", [],
     "A resize has left the head past the window and the wrap that brings it "
     "back is fading. The fade counts output frames; a tape that speeds up "
     "under it -- a hand, a glide -- is not stopped on the frame the fade was "
     "armed to end at and plays on, outside the loop."),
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
    for path in (XP, STREAM, MBOX, GATE):
        if not os.path.exists(os.path.join(root, path)):
            print(f"FATAL: {path} not found (run from the repository root)", file=sys.stderr)
            return 1

    base, detail = build_and_run_in_copy(root, None, "", "", [])
    if base != "green":
        print(f"FATAL: the unmutated gate is not green: {detail}", file=sys.stderr)
        return 1
    print(f"baseline: {detail}")

    report = ["# Shared transport: mutation results", "",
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
                      "proves the gate can tell the fixed transport from each of "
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
