#!/usr/bin/env python3
"""
stemtape_player_song_library_mutations.py -- prove tests/test_song_library.c
goes red when the song library is broken, one way at a time (st78).

Each mutation edits PRODUCTION SOURCE (src/st_lib.c, src/st_lib_proto.c) and
removes or weakens one thing the library's safety rests on: the commit, the
mirror, the binding between a catalog header and the records it lists, the
bound on what an upload may write, the verification of uploaded audio,
migration, the selection state, and the 'L' verb's refusals. Every mutant
must COMPILE and fail for a behavioural reason; one that does not build
proves nothing and is a hole.

Usage: stemtape_player_song_library_mutations.py [report.md]
"""

import os
import shutil
import subprocess
import sys
import tempfile

SRC = "firmware/stemtape_player/src"
GATE = "firmware/stemtape_player/tests/test_song_library.c"
DEPS = [f"{SRC}/st_crc32.c", f"{SRC}/st_checksum32.c", f"{SRC}/st_sector_v11.c",
        f"{SRC}/st_stix.c", f"{SRC}/st_stcp.c", f"{SRC}/st_planar.c",
        f"{SRC}/st_ab_session.c", f"{SRC}/st_lib.c", f"{SRC}/st_lib_proto.c",
        f"{SRC}/st_fastup.c"]
LIB = f"{SRC}/st_lib.c"
PROTO = f"{SRC}/st_lib_proto.c"

MUTATIONS = [
    ("LB-1 a catalog block is not read back after it is written", LIB,
     "\treturn memcmp(scratch, data, ST_LIB_BLOCK_BYTES) == 0;\n",
     "\treturn true;\n", [],
     "A write that lands wrong is reported as a commit: the host is told its "
     "change is durable and a cold mount finds the old library."),

    ("LB-2 the header is bound to the block CRC, not the descriptor's", LIB,
     "\t\t    g32(r, ST_LIB_REC_OFF_SONG + ST_LIB_SONG_OFF_CRC) !=\n"
     "\t\t\t    g32(h, ST_LIB_HDR_OFF_REC_CRC + 4u * slot) ||\n",
     "\t\t    st_crc32_compute(r, ST_LIB_BLOCK_BYTES) != 0x2144DF1Cu ||\n", [],
     "The defect this suite's own gate found during development: any older, "
     "well-formed record of a slot is accepted under a newer header."),

    ("LB-3 space is handed out without completing the mirror", LIB,
     "\tif (st_lib_mirror(lib, io, work) != ST_LIB_OK) {\n\t\treturn ST_LIB_ERR_IO;\n\t}\n",
     "\t(void)io;\n\t(void)work;\n", [],
     "A deleted song's extent is given to an upload while the older catalog "
     "copy still lists it; lose the newer copy and that song is someone "
     "else's audio."),

    ("LB-4 a copy that had to be fallen back to is taken for a mirror", LIB,
     "\t\t\tlib->mirror_ok = (c == 0u && headers_agree(io, work)) ? 1u : 0u;\n",
     "\t\t\tlib->mirror_ok = headers_agree(io, work) ? 1u : 0u;\n", [],
     "A damaged copy whose header still reads is believed to be a good "
     "mirror, is never repaired, and is the only fallback."),

    ("LB-5 a commit does not advance the generation", LIB,
     "\tconst uint32_t generation = fresh ? 1u : lib->generation + 1u;\n",
     "\tconst uint32_t generation = fresh ? 1u : lib->generation;\n", [],
     "The new catalog is no newer than the old one: a cold mount may choose "
     "either."),

    ("LB-6 the catalog of a different-sized pool is mounted", LIB,
     "\t    g32(h, ST_LIB_HDR_OFF_POOL_BLOCKS) != pool_blocks) {\n",
     "\t    pool_blocks == 0u) {\n", [],
     "Extents that were allocated for another device's geometry are trusted "
     "on this one."),

    ("LB-7 an upload may write past the end of its extent", LIB,
     "\t       block - up->start <= up->blocks - n;\n",
     "\t       block - up->start <= up->blocks;\n", [],
     "The last sector of an upload can land in the song stored after it."),

    ("LB-9 uploaded audio is committed without being verified", LIB,
     "\tif (!st_song_acc_matches(&up->acc, song->sector_count, song->frames,\n"
     "\t\t\t\t song->stem_checksums)) {\n\t\treturn ST_LIB_ERR_VERIFY_FAILED;\n\t}\n",
     "", [],
     "A song with a wrong bit, or sectors in the wrong order, becomes "
     "playable."),

    ("LB-10 a short upload is not told it is incomplete", LIB,
     "\tif (up->acc.sectors != song->sector_count) {\n\t\treturn ST_LIB_ERR_INCOMPLETE;\n\t}\n",
     "", [],
     "A host that lost a sector is told the audio is corrupt instead of "
     "being told which case it is."),

    ("LB-11 a descriptor's geometry is not checked against its length", LIB,
     "\tif (s->frames == 0u || s->sector_count == 0u ||\n"
     "\t    s->sector_count != st_pl_groups_for_frames(s->frames)) {\n\t\treturn false;\n\t}\n",
     "", [],
     "A record whose frame count disagrees with its extent reaches the "
     "streamer."),

    ("LB-12 the checksum of checksums is not checked", LIB,
     "\treturn digest_of(s->stem_checksums) == s->song_checksum;\n",
     "\treturn digest_of(s->stem_checksums) == s->song_checksum || s->frames != 0u;\n", [],
     "A descriptor whose content identity is not self-consistent is stored, "
     "and sync by checksum compares against a number that means nothing."),

    ("LB-13 a new song is given an id that is already in use", LIB,
     "\t\tsong->song_id = next_id++;\n", "\t\tsong->song_id = next_id;\n", [],
     "Two songs with one id: every operation by id is ambiguous."),

    ("LB-14 a replacement is given a new id", LIB,
     "\t\tsong->song_id = up->replace_id;\n", "\t\tsong->song_id = next_id++;\n", [],
     "Replacing a song's audio changes its identity: the companion sees a "
     "delete and an add."),

    ("LB-15 free space is taken first-fit", LIB,
     "\t\tif (gb >= blocks && (!found || gb < best_blocks)) {\n",
     "\t\tif (gb >= blocks && (!found || best_blocks == 0u)) {\n", [],
     "A small song takes the first hole it fits, splitting it, where one it "
     "fills exactly was free."),

    ("LB-15b free space is taken worst-fit", LIB,
     "\t\tif (gb >= blocks && (!found || gb < best_blocks)) {\n",
     "\t\tif (gb >= blocks && (!found || gb > best_blocks)) {\n", [],
     "Every small song is carved out of the largest free extent, which is "
     "the one a full-length song needs."),

    ("LB-16 an extent that fits exactly is refused", LIB,
     "\t\tif (gb >= blocks && (!found || gb < best_blocks)) {\n",
     "\t\tif (gb > blocks && (!found || gb < best_blocks)) {\n", [],
     "The last free extent can never be used to its last sector."),

    ("LB-17 the 65th song is accepted at BEGIN", LIB,
     "\t} else if (lib->song_count >= ST_LIB_MAX_SONGS) {\n\t\treturn ST_LIB_ERR_FULL;\n\t}\n",
     "\t}\n", [],
     "A host uploads a whole song before being told there is no slot for it."),

    ("LB-18 a reorder may name a song twice", LIB,
     "\t\t\tif (g32(ids_le, 4u * j) == id) {\n\t\t\t\treturn ST_LIB_ERR_BAD_ORDER;\n\t\t\t}\n",
     "", [],
     "One song takes two playlist positions and another vanishes from the "
     "playlist while its audio stays allocated."),

    ("LB-19 deleting another song loses the selection", LIB,
     "\t\tlib->sel_pos = (uint8_t)(p >= 0 ? p : 0);\n\t} else {",
     "\t\tlib->sel_pos = (uint8_t)(p >= 0 ? old_sel : 0);\n\t} else {", [],
     "Deleting a song earlier in the playlist leaves the selection on a "
     "position, which is now a different song."),

    ("LB-20 the older selection record wins", LIB,
     "\tpick = (ok[1] && (!ok[0] || seq[1] > seq[0])) ? 1u : 0u;\n",
     "\tpick = (ok[1] && (!ok[0] || seq[1] < seq[0])) ? 1u : 0u;\n", [],
     "After a power cycle the device is on the song before last."),

    ("LB-21 a damaged selection record is believed", LIB,
     "\tif (g32(b, ST_LIB_STATE_OFF_MAGIC) != ST_LIB_STATE_MAGIC ||\n"
     "\t    st_crc32_compute(b, ST_LIB_STATE_OFF_CRC) != g32(b, ST_LIB_STATE_OFF_CRC)) {\n",
     "\tif (g32(b, ST_LIB_STATE_OFF_MAGIC) != ST_LIB_STATE_MAGIC) {\n", [],
     "A rotted selection block selects whatever its bytes happen to say."),

    ("LB-22 migration leaves the v1.3 index in place", LIB,
     "\t(void)io->write(io->ctx, lib->legacy_index_a, work, 1u);\n"
     "\t(void)io->write(io->ctx, lib->legacy_index_b, work, 1u);\n",
     "", [],
     "An older firmware flashed back plays 'its' song from an extent the "
     "library has since reused."),

    ("LB-23 INIT erases an existing library without being told to", LIB,
     "\tif (lib->mode == ST_LIB_MODE_LIBRARY && (flags & ST_LIB_INIT_FORCE) == 0u) {\n"
     "\t\treturn ST_LIB_ERR_ALREADY_INIT;\n\t}\n",
     "", [],
     "A companion that sends INIT twice wipes the playlist."),

    ("LB-24 migration adopts a song the library could not hold", LIB,
     "\t\tif (!st_lib_song_check(&song, lib->pool_start, lib->pool_blocks)) {\n"
     "\t\t\treturn ST_LIB_ERR_LEGACY_UNSAFE;\n\t\t}\n",
     "", [],
     "A record that will not validate at the next mount is committed as the "
     "library: the device comes back CORRUPT with the v1.3 index already "
     "erased."),

    ("LB-25 a stale host is obeyed", PROTO,
     "\treturn expect_generation != 0u && expect_generation != lib->generation;\n",
     "\t(void)lib;\n\t(void)expect_generation;\n\treturn false;\n", [],
     "A companion working from an old view of the playlist deletes or "
     "reorders against the one that is really there."),

    ("LB-26 a song can be deleted from under its own replacement", PROTO,
     "\t\tif (p->up->open && p->up->replace_id == g32(req, 4u)) {\n"
     "\t\t\treturn ST_LIB_ERR_BUSY;\n\t\t}\n",
     "", [],
     "The upload then commits a replacement for a song that no longer "
     "exists."),

    ("LB-27 the metadata adapter may write a non-zero v1.3 index block", PROTO,
     "\t\tif (data[i] != 0u) {\n\t\t\treturn false;\n\t\t}\n",
     "\t\tif (data[i] != 0u && i > 600u) {\n\t\t\treturn false;\n\t\t}\n", [],
     "The library's write path can forge a v1.3 index record."),

    ("LB-28 the metadata adapter may write the block after the catalog", PROTO,
     "\tif (st_lib_is_catalog_block(block, 1u)) {\n\t\treturn true;\n\t}\n",
     "\tif (block >= ST_LIB_AREA_BLOCK && block <= ST_LIB_AREA_END) {\n\t\treturn true;\n\t}\n", [],
     "One block beyond the catalog area is writable as metadata."),

    ("LB-29 a request CRC that covers only the payload", PROTO,
     "\tc = st_crc32_update(0xFFFFFFFFu, head, sizeof(head));\n",
     "\tc = 0xFFFFFFFFu;\n\t(void)head;\n", [],
     "A request whose op or length byte is damaged in transit still "
     "verifies."),

    ("LB-30 NO_SPACE does not say what would fit", PROTO,
     "\t\t\t\tp32(resp, 0u, sp.free_blocks);\n", "\t\t\t\tp32(resp, 0u, 0u);\n", [],
     "The companion cannot tell the user how much to free."),

    ("LB-31 VERIFY passes a song without reading all of it", PROTO,
     "\t\tif (v->acc.sectors >= v->sectors) {\n\t\t\tv->state = st_song_acc_matches(&v->acc, v->sectors, v->frames, v->sums)\n"
     "\t\t\t\t\t   ? (uint8_t)ST_LIBP_VERIFY_PASSED\n\t\t\t\t\t   : (uint8_t)ST_LIBP_VERIFY_FAILED;\n\t\t\tbreak;\n\t\t}\n",
     "\t\tif (v->acc.sectors >= v->sectors) {\n\t\t\tv->state = (uint8_t)ST_LIBP_VERIFY_PASSED;\n\t\t\tbreak;\n\t\t}\n", [],
     "A song with a wrong bit somewhere in its audio is reported as "
     "verified."),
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
    for path in (LIB, PROTO, GATE):
        if not os.path.exists(os.path.join(root, path)):
            print(f"FATAL: {path} not found (run from the repository root)", file=sys.stderr)
            return 1

    base, detail = build_and_run_in_copy(root, None, "", "", [])
    if base != "green":
        print(f"FATAL: the unmutated gate is not green: {detail}", file=sys.stderr)
        return 1
    print(f"baseline: {detail}")

    report = ["# Song library (st78): mutation results", "",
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
        report.append("What this does not prove: anything about the real eMMC. The "
                      "disk in the gate loses power, tears a block or lies about a "
                      "write exactly when told to; whether the device's flash "
                      "behaves like that, and how fast it is, is hardware's.")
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
