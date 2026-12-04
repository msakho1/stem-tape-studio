#!/usr/bin/env python3
"""
stemtape_fx_budget.py -- the FX RAM arithmetic for the ONE-RACK contract (st69).

Exactly ONE DSP rack exists. It is inserted either on one selected stem (STEM
scope) or over the complete audible mix (GLOBAL scope), and moving the target
moves the same rack. Four effects, one parameter each (0..20).

  Filter      swept lowpass, 18 kHz .. 180 Hz, Q 1.25        state only
  Distortion  tanh saturation, drive x1.5 .. x24             state only
  Echo        repeats under the source, 1/4 .. 3/4 beat      a delay line
  Stutter     a captured fragment retriggered, 1/8 .. 1/64   a capture buffer

TWO BUFFERS HOLD AUDIO ACROSS TIME, and they are the whole cost. Both are
sized by musical time, so each is a statement about the slowest tempo at which
a division still fits -- and when one does not fit, the firmware halves it
(st_fx_echo_frames(), st_fx_stutter_frames()) rather than failing.

This script is arithmetic, not a measurement: the linked image is what
stemtape_player_ram_inventory.py measures, against the `fx` category cap.
"""

SR = 48000                  # Hz, fixed by the I2S path
RAM_TOTAL = 262144
MIN_FREE = 32768            # stemtape_player_ram_budgets.json min_free_bytes

# st68, measured from the linked image (a4901aa): 203,742 B used, of which the
# st68 rack was 32,952 B.
ST68_USED = 203742
ST68_RACK = 32952

ECHO_FRAMES = 16384         # ST_FX_ECHO_MAX_FRAMES, mono Q15
STUTTER_FRAMES = 8192       # ST_FX_STUTTER_FRAMES, mono Q15
STUTTER_SPLICE = 128        # ST_FX_STUTTER_SPLICE
BLOCK_FRAMES = 256          # ST_FX_BLOCK_FRAMES
RACK_STRUCT = 49364         # sizeof(st_fx_t); tests/test_fx_gate.c prints it
INSERT_SCRATCH = 2 * (2 * BLOCK_FRAMES) * 4     # st_fx_ins_t: work + rest, int32

ECHO_DIVISIONS = [("3/4 beat", 0.75), ("1/2 beat", 0.5), ("3/8 beat", 0.375), ("1/4 beat", 0.25)]
STUTTER_DIVISIONS = [("1/8", 2), ("1/8T", 3), ("1/16", 4), ("1/16T", 6), ("1/32", 8),
                     ("1/32T", 12), ("1/64", 16)]


def slowest_bpm(frames_available, beats):
    """The slowest tempo at which `beats` of a beat still fits."""
    return SR * 60.0 * beats / frames_available


def main():
    print(__doc__)
    echo_bytes = ECHO_FRAMES * 2
    stutter_bytes = STUTTER_FRAMES * 2
    state = RACK_STRUCT - echo_bytes - stutter_bytes

    print("=" * 78)
    print("ECHO DELAY LINE")
    print("=" * 78)
    print(f"  {ECHO_FRAMES:,} frames, mono Q15 = {echo_bytes:,} B  (341 ms)")
    for name, beats in ECHO_DIVISIONS:
        print(f"    {name:<9} fits down to {slowest_bpm(ECHO_FRAMES - 1, beats):6.1f} BPM")
    print("  below that tempo the division is halved until it fits.")
    print(f"  a STEREO line would be {echo_bytes * 2:,} B -- rejected.")

    print()
    print("=" * 78)
    print("STUTTER CAPTURE")
    print("=" * 78)
    usable = STUTTER_FRAMES - STUTTER_SPLICE
    print(f"  {STUTTER_FRAMES:,} frames, mono Q15 = {stutter_bytes:,} B  "
          f"({usable:,} of fragment + {STUTTER_SPLICE} of splice)")
    for name, per_beat in STUTTER_DIVISIONS:
        print(f"    {name:<6} note fits down to {slowest_bpm(usable, 1.0 / per_beat):6.1f} BPM")
    print("  below that tempo the division is halved until it fits.")
    print()
    print("  WHY MONO. A stereo capture of the same length is another "
          f"{stutter_bytes:,} B:")
    for label, extra in (("mono (chosen)", 0), ("stereo, same length", stutter_bytes)):
        used = ST68_USED - ST68_RACK + RACK_STRUCT + INSERT_SCRATCH + extra
        free = RAM_TOTAL - used
        print(f"    {label:<22} free RAM {free:>7,} B   "
              f"{'above' if free >= MIN_FREE else 'BELOW'} the {MIN_FREE:,} B floor "
              f"by {abs(free - MIN_FREE):,} B")
    print("  and a stereo capture that fits (4,096 frames) cannot hold a 1/16 note")
    print(f"  below {slowest_bpm(4096 - STUTTER_SPLICE, 0.25):.0f} BPM. So: mono, and a stuttered stem or mix is centred")
    print("  while it repeats.")

    print()
    print("=" * 78)
    print("ONE-RACK RAM")
    print("=" * 78)
    rows = [("echo line", echo_bytes, "16,384 frames mono Q15"),
            ("stutter capture", stutter_bytes, "8,192 frames mono Q15"),
            ("rack state", state, "ramps, filter, distortion, echo, stutter, tempo"),
            ("insertion scratch", INSERT_SCRATCH,
             "one run through the rack: 256 frames x (Q23 pair + mix remainder)")]
    for name, b, note in rows:
        print(f"{name:<18}{b:>9,}   {note}")
    total = RACK_STRUCT + INSERT_SCRATCH
    print(f"{'':<18}{'=' * 9}")
    print(f"{'TOTAL FX RAM':<18}{total:>9,}")

    print()
    print("=" * 78)
    print("AGAINST THE IMAGE (projected from st68's measured 203,742 B used)")
    print("=" * 78)
    used = ST68_USED - ST68_RACK + total
    print(f"  st68 used, less its 32,952 B rack : {ST68_USED - ST68_RACK:>9,} B")
    print(f"  st69 FX                           : {total:>9,} B  (+{total - ST68_RACK:,})")
    print(f"  projected used                    : {used:>9,} B")
    print(f"  projected free                    : {RAM_TOTAL - used:>9,} B  "
          f"(floor {MIN_FREE:,}, margin {RAM_TOTAL - used - MIN_FREE:,})")
    print("  The linked image's real figure is the RAM inventory's, not this line.")


if __name__ == "__main__":
    main()
