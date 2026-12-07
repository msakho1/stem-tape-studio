#!/usr/bin/env python3
"""
stemtape_player_fast_upload_mutations.py -- prove the st79 gates go red when
what they guard is broken, one way at a time.

Three gates, three groups:

  FU / FP / FT   tests/test_fast_upload.c
                 FU: src/st_fastup.c, the stream itself -- framing, the
                     window, go-back-N, close and drain, the timeouts
                 FP: src/st_lib_proto.c, L STREAM / L XSTATS and what BEGIN,
                     ABORT and INFO do about a stream
                 FT: the gate's own transcription of main.c's burst writer.
                     These edit the TEST's device, not production source: they
                     show the gate would notice main.c doing the same thing,
                     and the wiring check's section O is what holds main.c to
                     the transcription.
  CR             tests/test_crc32.c -- src/st_crc32.c, table-driven since st79
  SC             tests/test_scratch_gate.c -- src/st_scratch.h, the scrub's
                 ceiling

Every mutant must COMPILE and fail for a behavioural reason; one that does not
build proves nothing and is a hole.

Usage: stemtape_player_fast_upload_mutations.py [report.md]
"""

import os
import shutil
import subprocess
import sys
import tempfile

SRC = "firmware/stemtape_player/src"
TST = "firmware/stemtape_player/tests"
FASTUP = f"{SRC}/st_fastup.c"
PROTO = f"{SRC}/st_lib_proto.c"
CRC = f"{SRC}/st_crc32.c"
SCRATCH = f"{SRC}/st_scratch.h"
FUTEST = f"{TST}/test_fast_upload.c"

GATES = {
    "FU": {
        "gate": FUTEST,
        "deps": [f"{SRC}/{f}" for f in (
            "st_crc32.c", "st_checksum32.c", "st_sector_v11.c", "st_stix.c", "st_stcp.c",
            "st_planar.c", "st_ab_session.c", "st_lib.c", "st_lib_proto.c", "st_fastup.c")],
        "flags": ["-O1", "-Wno-unused-function"],
        "pass": "FAST UPLOAD: a sector is counted only when it is on the disk, intact and in order",
        "timeout": 600,
    },
    "CR": {
        "gate": f"{TST}/test_crc32.c",
        "deps": [CRC],
        "flags": ["-O2"],
        "pass": "CRC32 PASSED",
        "timeout": 120,
    },
    "SC": {
        "gate": f"{TST}/test_scratch_gate.c",
        "deps": [f"{SRC}/{f}" for f in (
            "st_stem_stream.c", "st_stem_bufmbox.c", "st_pitch.c", "st_planar.c",
            "st_sector_v11.c", "st_crc32.c", "st_checksum32.c", "st_fx_ctl.c", "st_ctl.c",
            "st_loop.c", "st_ladder.c", "st_pwr_hold.c", "st_beat_phase.c")],
        "flags": ["-O2"],
        "pass": "SCRATCH GATE PASSED",
        "timeout": 600,
        "libs": ["-lm"],
    },
}

MUTATIONS = [
    # ------------------------------------------------------------------ FU
    ("FU-1 a sector's CRC is not checked as it arrives", "FU", FASTUP,
     "\t\t\tif ((f->run_crc ^ 0xFFFFFFFFu) == f->cur_crc) {\n",
     "\t\t\tif ((f->run_crc ^ 0xFFFFFFFFu) == f->cur_crc || f->pay_have != 0u) {\n", [],
     "A sector damaged on the way is programmed onto the card before anything "
     "notices."),

    ("FU-2 a header's own CRC is not checked", "FU", FASTUP,
     "\t    g32(f->hdr + ST_FU_OFF_HCRC) != st_crc32_compute(f->hdr, ST_FU_OFF_HCRC) ||\n",
     "", [],
     "A header with one bit wrong in its sequence number or its payload CRC is "
     "acted on."),

    ("FU-3 a header's magic is not checked", "FU", FASTUP,
     "\tif (f->hdr[ST_FU_OFF_MAGIC0] != ST_FU_MAGIC0 || f->hdr[ST_FU_OFF_MAGIC1] != ST_FU_MAGIC1 ||\n",
     "\tif (\n", [],
     "Sixteen bytes that happen to carry a matching CRC are a header whatever "
     "they begin with."),

    ("FU-4 a sector is taken with no free slot", "FU", FASTUP,
     "\t\tif (seq - f->done < ST_FU_SLOTS) {\n",
     "\t\tif (seq - f->done < ST_FU_SLOTS + 2u) {\n", [],
     "A host that runs ahead overwrites a slot the card has not written yet: "
     "the sector that was there is lost and another takes its place."),

    ("FU-5 a burst may run off the end of the buffer", "FU", FASTUP,
     "\tif (n > room) {\n\t\tn = room;\n\t}\n",
     "\t(void)room;\n", [],
     "A burst that wraps is read from past the end of the lent buffer: other "
     "memory goes to the card as audio."),

    ("FU-6 a burst is not limited", "FU", FASTUP,
     "\tif (n > ST_FU_BURST_MAX) {\n\t\tn = ST_FU_BURST_MAX;\n\t}\n",
     "", [],
     "The window's two-bursts-of-three shape is gone: one program takes every "
     "slot and there is nowhere to receive while it runs."),

    ("FU-7 sectors received after a failed one are kept", "FU", FASTUP,
     "\tf->rx_next = f->done;\n\tif (f->rx_state == ST_FU_RX_PAYLOAD",
     "\tif (f->rx_state == ST_FU_RX_PAYLOAD", [],
     "After a storage failure the slots still claim sectors the host is about "
     "to send again: the two interleave on the card."),

    ("FU-8 a failed sector is counted as verified", "FU", FASTUP,
     "\tif (ok > n) {\n\t\tok = n;\n\t}\n",
     "\tok = n;\n", [],
     "next_seq moves past a sector that is not intact on the card. The one "
     "thing the acknowledgement means is no longer true."),

    ("FU-9 damage in transit does not stop the sectors behind it", "FU", FASTUP,
     "\t\t\t\t/* DAMAGED ON THE WAY. It never reaches the card. */\n\t\t\t\tf->gap = true;\n",
     "\t\t\t\t/* DAMAGED ON THE WAY. It never reaches the card. */\n", [],
     "The sector after a damaged one is accepted in its place."),

    ("FU-10 a sector already held is accepted again", "FU", FASTUP,
     "\tif (seq == f->rx_next) {\n\t\tf->gap = false;",
     "\tif (seq <= f->rx_next && seq >= f->done) {\n\t\tf->gap = false;", [],
     "A duplicate overwrites a slot that is waiting for the card, and the "
     "count of what has arrived goes backwards."),

    ("FU-11 END is accepted while a sector is still owed", "FU", FASTUP,
     "\t\tif (f->gap) {\n\t\t\t/* The host ended before it heard the RESEND.",
     "\t\tif (false) {\n\t\t\t/* The host ended before it heard the RESEND.", [],
     "A host that sent END before it heard RESEND is answered with a closed "
     "stream instead of being allowed to send what is missing."),

    ("FU-12 END is accepted whatever count it names", "FU", FASTUP,
     "\t\tif (seq != f->rx_next) {\n\t\t\tclose_with(f, ST_FU_WHY_END_SHORT);\n\t\t\treturn;\n\t\t}\n",
     "", [],
     "The host says nine sectors, four arrived, and the device says DONE."),

    ("FU-13 DONE is said before the card has finished", "FU", FASTUP,
     "\tif (f->rx_state == ST_FU_RX_ENDED && f->taken == 0u && f->done == f->end_seq) {\n",
     "\tif (f->rx_state == ST_FU_RX_ENDED && f->taken == 0u) {\n", [],
     "The host is told the stream is complete while sectors are still in "
     "slots, unwritten."),

    ("FU-14 a sector past the extent is not refused", "FU", FASTUP,
     "\tif (seq >= f->total) {\n\t\tclose_with(f, ST_FU_WHY_BOUNDS);\n\t\treturn;\n\t}\n",
     "", [],
     "A sector number beyond the reserved extent goes on to the writer, whose "
     "own bound is then the only one."),

    ("FU-15 a frame that stops arriving never closes the stream", "FU", FASTUP,
     "\t\tif ((uint32_t)(now_ms - f->last_rx_ms) >= ST_FU_FRAME_STALL_MS) {\n"
     "\t\t\tclose_with(f, ST_FU_WHY_STALL);\n\t\t}\n",
     "", [],
     "A host that dies in the middle of a sector leaves the link waiting for "
     "the rest of it for ever."),

    ("FU-16 the idle clock runs while the card is the one that is busy", "FU", FASTUP,
     "\t} else if (f->rx_state == ST_FU_RX_HDR && f->taken == 0u && f->rx_next == f->done) {\n",
     "\t} else if (f->rx_state == ST_FU_RX_HDR && f->taken == 0u) {\n", [],
     "A card that stalls with the window full is blamed on the host and the "
     "stream is closed on a healthy upload."),

    ("FU-17 a closed stream is command mode at once", "FU", FASTUP,
     "\t\tif ((uint32_t)(now_ms - f->last_rx_ms) >= ST_FU_DRAIN_QUIET_MS &&\n"
     "\t\t    (uint32_t)(now_ms - f->last_ack_ms) >= ST_FU_DRAIN_QUIET_MS) {\n",
     "\t\tif (true) {\n", [],
     "Sectors still arriving after CLOSED are read as commands: eight "
     "kilobytes of audio through the command dispatcher."),

    ("FU-18 CLOSED is said on every pass", "FU", FASTUP,
     "\t\tif (!f->closed_said) {\n\t\t\tf->closed_said = true;\n",
     "\t\tif (!f->closed_said) {\n", [],
     "The device floods the host with CLOSED for as long as it drains, and "
     "never finishes draining: each one restarts its own quiet clock."),

    ("FU-19 a sector that keeps failing is asked for for ever", "FU", FASTUP,
     "\tif (f->fail_count >= ST_FU_STORAGE_TRIES) {\n"
     "\t\tclose_with(f, ST_FU_WHY_STORAGE_GAVE_UP);\n\t\treturn;\n\t}\n",
     "", [],
     "A card that cannot hold a block is retried until the host gives up "
     "without ever being told why."),

    ("FU-20 a lost RESEND is never repeated", "FU", FASTUP,
     "\t\t} else if ((uint32_t)(now_ms - f->resend_ms) >= ST_FU_RESEND_REPEAT_MS) {\n",
     "\t\t} else if (false) {\n", [],
     "If the one acknowledgement that said RESEND is lost, the host is never "
     "told again and can only give up."),

    ("FU-21 the USB hint promises the whole sector however much has arrived", "FU", FASTUP,
     "\tcase ST_FU_RX_PAYLOAD:\n\tcase ST_FU_RX_SKIP:\n\t\treturn ST11_SECTOR_BYTES - f->pay_have;\n",
     "\tcase ST_FU_RX_PAYLOAD:\n\tcase ST_FU_RX_SKIP:\n\t\treturn ST11_SECTOR_BYTES;\n", [],
     "The class arms a transfer for bytes the host is not going to send and "
     "the end of the sector waits in a USB buffer until something else is "
     "sent."),

    ("FU-22 an acknowledgement's CRC is not checked", "FU", FASTUP,
     "\tif (in[ST_FU_ACK_OFF_TAG] != ST_FU_ACK_TAG ||\n"
     "\t    g32(in + ST_FU_ACK_OFF_CRC) != st_crc32_compute(in, ST_FU_ACK_OFF_CRC)) {\n",
     "\tif (in[ST_FU_ACK_OFF_TAG] != ST_FU_ACK_TAG) {\n", [],
     "A damaged acknowledgement is believed: the reference parser the "
     "companion is specified against accepts a wrong next_seq."),

    ("FU-23 a header's CRC covers the wrong bytes", "FU", FASTUP,
     "\tp32(out + ST_FU_OFF_HCRC, st_crc32_compute(out, ST_FU_OFF_HCRC));\n",
     "\tp32(out + ST_FU_OFF_HCRC, st_crc32_compute(out, ST_FU_OFF_CRC));\n", [],
     "The documented frame and the built one disagree: a companion written "
     "from the document cannot talk to the device."),

    ("FU-24 QUERY is not answered", "FU", FASTUP,
     "\tif (type == ST_FU_TYPE_QUERY) {\n\t\tf->ev_reack = true;\n\t\treturn;\n\t}\n",
     "\tif (type == ST_FU_TYPE_QUERY) {\n\t\treturn;\n\t}\n", [],
     "A host that lost an acknowledgement and asks is met with silence."),

    ("FU-25 CLOSE is ignored", "FU", FASTUP,
     "\t\tclose_with(f, ST_FU_WHY_HOST);\n\t\treturn;\n",
     "\t\treturn;\n", [],
     "A host that has lost track has no way back to command mode except "
     "waiting out the idle clock."),

    ("FU-26 a parked receiver is never told to go on", "FU", FASTUP,
     "\t\tf->rx_state = ST_FU_RX_PAYLOAD;\n\t\tf->rx_parked = false;\n\t\treturn true;\n",
     "\t\tf->rx_state = ST_FU_RX_PAYLOAD;\n\t\tf->rx_parked = false;\n\t\treturn false;\n", [],
     "Once the receiver has stopped for want of a slot its interrupt is never "
     "turned back on: the link is dead until the cable is pulled."),

    ("FU-27 the stream keeps taking bytes after END", "FU", FASTUP,
     "\treturn f->rx_state != ST_FU_RX_OFF && f->rx_state != ST_FU_RX_ENDED;\n",
     "\treturn f->rx_state != ST_FU_RX_OFF;\n", [],
     "Between END and DONE the next bytes are commands; taken by the stream "
     "they are never executed, or are executed as something else."),

    ("FU-28 a stream can be opened past the end of the upload", "FU", FASTUP,
     "\tif (buf == NULL || total == 0u || first_seq > total) {\n",
     "\tif (buf == NULL || total == 0u) {\n", [],
     "A stream opens at a sector the extent does not have."),

    ("FU-29 a jump in the sequence is not noticed", "FU", FASTUP,
     "\t} else if (!f->gap) {\n\t\tf->gap = true;                               /* a sector went missing */\n"
     "\t\tf->ev_resend_why = ST_FU_WHY_SEQUENCE;\n",
     "\t} else if (!f->gap) {\n\t\tf->gap = true;                               /* a sector went missing */\n", [],
     "A sector that never arrived is dropped past silently: the host is not "
     "asked for it and waits."),

    # ------------------------------------------------------------------ FP
    ("FP-1 STREAM opens with no upload", "FU", PROTO,
     "\tif (!up->open) {\n\t\treturn ST_LIB_ERR_NO_UPLOAD;\n\t}\n\tif (g16(req, 6u) != 0u) {\n",
     "\tif (g16(req, 6u) != 0u) {\n", [],
     "A stream with no extent behind it: every sector it carries has nowhere "
     "it is allowed to go."),

    ("FP-2 STREAM opens at whatever sector the host names", "FU", PROTO,
     "\tif (!up->acc.valid || g32(req, 0u) != up->acc.sectors) {\n",
     "\tif (!up->acc.valid) {\n", [],
     "Host and device disagree about where the upload is, and the stream "
     "starts anyway."),

    ("FP-3 STREAM opens on an upload whose hash is no longer valid", "FU", PROTO,
     "\tif (!up->acc.valid || g32(req, 0u) != up->acc.sectors) {\n",
     "\tif (g32(req, 0u) != up->acc.sectors) {\n", [],
     "A whole song is streamed into an upload that can only end in "
     "VERIFY_FAILED."),

    ("FP-4 the USB chunk is not held to what the link can do", "FU", PROTO,
     "\tif (chunk == 0u || chunk > max) {\n\t\tchunk = max;\n\t}\n",
     "\tif (chunk == 0u) {\n\t\tchunk = max;\n\t}\n", [],
     "The class is told it may arm a transfer larger than its buffer."),

    ("FP-5 the USB chunk is not a whole number of packets", "FU", PROTO,
     "\tchunk -= chunk % 64u;\n",
     "", [],
     "A transfer sized between two packets: the last packet of it has nowhere "
     "to go."),

    ("FP-6 a new BEGIN leaves the old stream open", "FU", PROTO,
     "\t\tif (p->fu != NULL) {\n\t\t\tst_fu_close(p->fu);                  /* a new upload has no stream yet */\n\t\t}\n",
     "", [],
     "The stream of the upload that was replaced goes on taking the new "
     "upload's bytes at the old upload's sector numbers."),

    ("FP-7 ABORT leaves the stream open", "FU", PROTO,
     "\t\tst_lib_upload_abort(p->up);\n\t\tif (p->fu != NULL) {\n\t\t\tst_fu_close(p->fu);\n\t\t}\n\t\treturn ST_LIB_OK;\n",
     "\t\tst_lib_upload_abort(p->up);\n\t\treturn ST_LIB_OK;\n", [],
     "An aborted upload's stream still owns the link."),

    ("FP-8 the stream is told the extent's size in blocks", "FU", PROTO,
     "\tif (!st_fu_open(p->fu, p->fu_buf, up->acc.sectors, up->blocks / ST11_BLOCKS_PER_SECTOR,\n",
     "\tif (!st_fu_open(p->fu, p->fu_buf, up->acc.sectors, up->blocks,\n", [],
     "The stream believes the extent is sixteen times its size and passes on "
     "sectors that are far outside it."),

    ("FP-9 INFO advertises a stream this build does not have", "FU", PROTO,
     "\tif (p->fu != NULL && p->fu_buf != NULL) {\n\t\t/* st79: what a companion needs to know",
     "\tif (true) {\n\t\t/* st79: what a companion needs to know", [],
     "A companion is told to use STREAM and gets UNKNOWN_OP."),

    ("FP-10 XSTATS derives the upload's rate from the stream's sectors", "FU", PROTO,
     "\tr = (x->total_ms != 0u) ? ((uint64_t)x->blocks * ST_LIB_BLOCK_BYTES * 1000u) / x->total_ms\n",
     "\tr = (x->total_ms != 0u) ? ((uint64_t)x->sectors * ST_LIB_BLOCK_BYTES * 1000u) / x->total_ms\n", [],
     "The one number that says how long an upload takes is a sixteenth of "
     "the truth."),

    ("FP-11 unknown STREAM flags are accepted", "FU", PROTO,
     "\tif (g16(req, 6u) != 0u) {\n\t\treturn ST_LIB_ERR_BAD_ARG;                   /* flags: none defined */\n\t}\n",
     "", [],
     "A later companion asking for something this firmware does not do is "
     "told it was done."),

    # ------------------------------------------------------------------ FT
    ("FT-1 a sector is hashed before its read-back is checked", "FU", FUTEST,
     "\t\t\t\t\t\tif (st_crc32_compute(sec, ST11_SECTOR_BYTES) !=\n"
     "\t\t\t\t\t\t    st_fu_expect_crc(&FU, i)) {\n"
     "\t\t\t\t\t\t\twhy = ST_FU_WHY_VERIFY;\n\t\t\t\t\t\t\tbreak;\n\t\t\t\t\t\t}\n"
     "\t\t\t\t\t\tst_lib_upload_sector(&up, seq + i, sec);\n",
     "\t\t\t\t\t\tst_lib_upload_sector(&up, seq + i, sec);\n"
     "\t\t\t\t\t\tif (st_crc32_compute(sec, ST11_SECTOR_BYTES) !=\n"
     "\t\t\t\t\t\t    st_fu_expect_crc(&FU, i)) {\n"
     "\t\t\t\t\t\t\twhy = ST_FU_WHY_VERIFY;\n\t\t\t\t\t\t\tbreak;\n\t\t\t\t\t\t}\n", [],
     "TRANSCRIPTION. Bytes the card stored wrong are folded into the upload's "
     "checksums; the right ones, sent again, are then ignored as a repeat, "
     "and the song can never commit."),

    ("FT-2 the card is not read back", "FU", FUTEST,
     "\t\t\t\t} else if (!x_read(seq, n, data)) {\n",
     "\t\t\t\t} else if (false) {\n", [],
     "TRANSCRIPTION. What is checked and hashed is what the host sent, not "
     "what the card holds: a program that landed wrong is counted as good."),

    ("FT-3 every sector of a burst is released as verified", "FU", FUTEST,
     "\t\t\tst_fu_release(&FU, ok, why, T);\n",
     "\t\t\t(void)ok;\n\t\t\t(void)why;\n\t\t\tst_fu_release(&FU, n, ST_FU_WHY_NONE, T);\n", [],
     "TRANSCRIPTION. A failed program or a failed check moves next_seq "
     "anyway."),

    ("FT-4 a failed program is not repeated on the device", "FU", FUTEST,
     "\t\t\t\tfor (tries = 0; tries < WRITE_TRIES && !wrote; tries++) {\n",
     "\t\t\t\tfor (tries = 0; tries < 1u && !wrote; tries++) {\n", [],
     "TRANSCRIPTION. One rejected block and the host is asked to send three "
     "sectors again."),

    ("FT-5 the acknowledgement names what was received, not what was verified", "FU", FUTEST,
     "\tst_fu_build_ack(a, say->status, say->reason, st_fu_free_slots(&FU), FU.done);\n",
     "\tst_fu_build_ack(a, say->status, say->reason, st_fu_free_slots(&FU), FU.rx_next);\n", [],
     "TRANSCRIPTION. The host is told sectors are on flash that are still in "
     "RAM."),

    # ------------------------------------------------------------------ CR
    ("CR-1 the four tables are used in the wrong order", "CR", CRC,
     "\t\tcrc = st_crc32_tab[3][crc & 0xFFu] ^ st_crc32_tab[2][(crc >> 8) & 0xFFu] ^\n"
     "\t\t      st_crc32_tab[1][(crc >> 16) & 0xFFu] ^ st_crc32_tab[0][crc >> 24];\n",
     "\t\tcrc = st_crc32_tab[0][crc & 0xFFu] ^ st_crc32_tab[1][(crc >> 8) & 0xFFu] ^\n"
     "\t\t      st_crc32_tab[2][(crc >> 16) & 0xFFu] ^ st_crc32_tab[3][crc >> 24];\n", [],
     "A checksum that is fast and is not CRC-32: every upload fails against "
     "a companion that computes the real one."),

    ("CR-2 the word is assembled the other way round", "CR", CRC,
     "\t\tcrc ^= (uint32_t)data[0] | ((uint32_t)data[1] << 8) |\n"
     "\t\t       ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);\n",
     "\t\tcrc ^= (uint32_t)data[3] | ((uint32_t)data[2] << 8) |\n"
     "\t\t       ((uint32_t)data[1] << 16) | ((uint32_t)data[0] << 24);\n", [],
     "Correct for buffers under four bytes and for nothing else."),

    ("CR-3 the byte loop behind the word loop shifts the wrong way", "CR", CRC,
     "\t\tcrc = (crc >> 8) ^ st_crc32_tab[0][(crc ^ *data) & 0xFFu];\n",
     "\t\tcrc = (crc << 8) ^ st_crc32_tab[0][(crc ^ *data) & 0xFFu];\n", [],
     "Wrong for every length that is not a multiple of four -- which is every "
     "L frame."),

    ("CR-4 the final inversion is left out", "CR", CRC,
     "\treturn st_crc32_update(ST_CRC32_INIT, data, len) ^ 0xFFFFFFFFu;\n",
     "\treturn st_crc32_update(ST_CRC32_INIT, data, len);\n", [],
     "Every CRC the device sends or checks is the complement of the "
     "standard's."),

    ("CR-5 one table entry is wrong", "CR", CRC,
     "\t\t0x00000000u, 0x77073096u, 0xEE0E612Cu,",
     "\t\t0x00000000u, 0x77073096u, 0xEE0E612Du,", [],
     "Wrong only for inputs that reach that entry: the kind of fault a short "
     "test never meets."),

    # ------------------------------------------------------------------ SC
    ("SC-1 the scrub has no ceiling", "SC", SCRATCH,
     "\t\tmag = scrub ? ceil : want;\n",
     "\t\tmag = want;\n\t\t(void)ceil;\n", [],
     "st78: a scrub storage cannot feed is thrown between the limit and the "
     "cap every batch. The warble."),

    ("SC-2 one deep cap lowers a full-speed scrub", "SC", SCRATCH,
     "\t\t\tdrop = (x->chain_n >= ST_SCR_CEIL_PERSIST);\n",
     "\t\t\tdrop = true;\n", [],
     "A healthy scrub that meets one short batch on arriving at the limit is "
     "held below it: not st73's scrub."),

    ("SC-3 a lowered ceiling may rise at once", "SC", SCRATCH,
     "\t\t\tx->hold_n   = x->hold_len;\n",
     "\t\t\tx->hold_n   = 0u;\n", [],
     "No wait after a drop: the ceiling climbs back as soon as one bucket of "
     "evidence allows, and is knocked down again."),

    ("SC-4 the ceiling rises on one block's evidence", "SC", SCRATCH,
     "\tlow = (x->low_cur < x->low_prev) ? x->low_cur : x->low_prev;\n",
     "\tlow = cap;\n", [],
     "Storage refills in batches: between two tight blocks there are free "
     "ones, and on those the ceiling climbs -- to be knocked back by the next "
     "tight one. The hunt, every batch."),

    ("SC-5 the ceiling rises without headroom", "SC", SCRATCH,
     "\t\t   (low >= x->ceil_q16 + (x->ceil_q16 >> ST_SCR_CEIL_HEAD_SHIFT) ||\n",
     "\t\t   (low >= x->ceil_q16 ||\n", [],
     "Caps only just above the ceiling raise it: straight back to the edge "
     "it was lowered from."),

    ("SC-6 leaving the scrub does not forget the ceiling", "SC", SCRATCH,
     "\tif (!scrub) {\n\t\tx->ceil_dir = 0;\n\t\treturn ST_SCR_SUSTAIN_Q16;\n\t}\n",
     "\tif (!scrub) {\n\t\treturn ST_SCR_SUSTAIN_Q16;\n\t}\n", [],
     "One slow moment and every scrub after it, for the rest of the session, "
     "starts below the limit."),

    ("SC-7 a stroke is held under the ceiling", "SC", SCRATCH,
     "\t\tmag = scrub ? ceil : want;\n",
     "\t\tmag = (want > ceil) ? ceil : want;\n", [],
     "The throw of a scratch -- 2.0x, out of tape already in memory -- is "
     "capped at the scrub's 1.5x."),

    ("SC-8 the ceiling overrides the governor", "SC", SCRATCH,
     "\t\tmag = scrub ? ceil : want;\n\t\tif (mag > cap) {\n\t\t\tmag = cap;\n\t\t}\n",
     "\t\tmag = scrub ? ceil : want;\n\t\tif (!scrub && mag > cap) {\n\t\t\tmag = cap;\n\t\t}\n", [],
     "A scrub runs into the end of what is in memory: the stall the governor "
     "exists to prevent."),

    ("SC-9 each drop waits as long as the first", "SC", SCRATCH,
     "\t\t\t\t      ? ST_SCR_CEIL_HOLD_MAX : (uint16_t)(x->hold_len * 2u);\n",
     "\t\t\t\t      ? ST_SCR_CEIL_HOLD_MAX : x->hold_len;\n", [],
     "A ceiling that keeps being knocked down keeps trying as often: a slow "
     "warble in place of a fast one."),

    ("SC-10 a lowered ceiling tolerates small caps under it", "SC", SCRATCH,
     "\t} else if (x->ceil_q16 < ST_SCR_SUSTAIN_Q16 && vn > 0 && cap < (uint32_t)vn) {\n",
     "\t} else if (false) {\n", [],
     "The same small easing every batch, for ever: the warble, smaller."),

    ("SC-11 the ceiling drops toward the cap of the moment", "SC", SCRATCH,
     "\t\t\tto = x->arm_cap;\n",
     "", [],
     "From the limit the ceiling goes toward whichever cap it happened to drop "
     "on -- the deep one that followed from ignoring the gentler ones: far "
     "lower than storage asked."),

    ("SC-12 a cap is judged against the ceiling, not the tape", "SC", SCRATCH,
     "\tif (vn > 0 && cap < (uint32_t)vn - ((uint32_t)vn >> ST_SCR_CEIL_DEEP_SHIFT)) {\n",
     "\tif (vn > 0 && cap < x->ceil_q16 - (x->ceil_q16 >> ST_SCR_CEIL_DEEP_SHIFT)) {\n", [],
     "On the way up into a scrub, a cap that is over the tape but under the "
     "limit counts as storage refusing: a healthy scrub is lowered before it "
     "arrives."),

    ("SC-13 the ceiling returns to the limit in one block", "SC", SCRATCH,
     "\t\tx->ceil_q16 += ST_SCR_CEIL_RISE_Q16;\n",
     "\t\tx->ceil_q16 = ST_SCR_SUSTAIN_Q16;\n", [],
     "A step in what the tape is asked for where a climb was meant."),

    ("SC-14 the ceiling has no floor", "SC", SCRATCH,
     "\t\t\tif (to < ST_SCR_CEIL_FLOOR_Q16) {\n\t\t\t\tto = ST_SCR_CEIL_FLOOR_Q16;\n\t\t\t}\n",
     "", [],
     "One starved block and the scrub is asked to crawl, then waits out its "
     "hold there."),

    ("SC-15 the drop goes all the way to the cap", "SC", SCRATCH,
     "\t\t\tif ((uint32_t)vn > to) {\n\t\t\t\tto += ((uint32_t)vn - to) / 2u;\n\t\t\t}\n",
     "\t\t\t(void)vn;\n", [],
     "The governor's cap is what is safe for one block at the end of a short "
     "batch, which is less than what can be held: speed the device has is "
     "given up."),

    ("SC-16 a second deep cap inside the window lowers it", "SC", SCRATCH,
     "\t\t\tdrop = (x->chain_n >= ST_SCR_CEIL_PERSIST);\n",
     "\t\t\tdrop = (x->chain_n >= 1u);\n", [],
     "AN ARRIVAL TAKEN FOR A PATTERN -- st79's own first attempt. Turning from "
     "a forward scrub into a backward one, st73 is capped deep twice in nine "
     "blocks and then runs at the limit; this holds it at 1.31x instead."),

    ("SC-17 a run's clock is never restarted", "SC", SCRATCH,
     "\t\t\tif (x->arm_n == 0u) {\n\t\t\t\tx->chain_n = 0u;\n",
     "\t\t\tif (x->arm_n == 0u) {\n", [],
     "Two arrivals, any time apart, add up to a pattern: a healthy scrub is "
     "lowered the second time it meets a short batch."),

    ("SC-18 the run remembers its first objection, not its gentlest", "SC", SCRATCH,
     "\t\t\t} else if (cap > x->arm_cap) {\n\t\t\t\tx->arm_cap = cap;\n\t\t\t}\n",
     "\t\t\t}\n", [],
     "The first cap of a run is the arrival's -- the deepest there will be. "
     "Dropping toward it gives up speed storage never refused."),
]


def build_and_run(work, group, cflags):
    g = GATES[group]
    exe = os.path.join(work, "gate")
    cmd = ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror"] + g["flags"] + cflags + \
          [f"-I{SRC}", f"-I{TST}"] + g["deps"] + [g["gate"], "-o", exe] + g.get("libs", [])
    r = subprocess.run(cmd, cwd=work, capture_output=True, text=True)
    if r.returncode != 0:
        first = (r.stderr.strip().split("\n") or [""])[0]
        return "nobuild", first[:160]
    try:
        r = subprocess.run([exe], cwd=work, capture_output=True, text=True, timeout=g["timeout"])
    except subprocess.TimeoutExpired:
        return "red", "the gate did not finish (hung)"
    out = r.stdout
    if r.returncode == 0 and g["pass"] in out:
        last = [ln for ln in out.strip().split("\n") if ln.strip()]
        summary = next((ln for ln in reversed(last) if "checks" in ln), last[-1] if last else "")
        return "green", summary.strip()
    fails = [ln.strip() for ln in out.split("\n") if "FAIL" in ln]
    if r.returncode != 0 and not fails:
        return "red", f"the gate exited {r.returncode} without a verdict (crashed)"
    return "red", (fails[0] if fails else "no pass line")[:150]


def build_and_run_in_copy(root, group, path, old, new, cflags):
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
        return build_and_run(work, group, cflags)


def main() -> int:
    root = os.getcwd()
    for path in (FASTUP, PROTO, CRC, SCRATCH, FUTEST):
        if not os.path.exists(os.path.join(root, path)):
            print(f"FATAL: {path} not found (run from the repository root)", file=sys.stderr)
            return 1

    only = os.environ.get("ST_MUT_ONLY", "")
    report = ["# Fast upload, CRC-32 and the scrub's ceiling (st79): mutation results", ""]
    for group in GATES:
        base, detail = build_and_run_in_copy(root, group, None, "", "", [])
        if base != "green":
            print(f"FATAL: the unmutated {group} gate is not green: {detail}", file=sys.stderr)
            return 1
        print(f"baseline {group}: {detail}")
        report.append(f"Baseline `{GATES[group]['gate']}` (unmutated): `{detail}`")
        report.append("")
    report += ["| # | Mutation | Result | What it re-introduces |", "|---|---|---|---|"]
    holes = 0
    for name, group, path, old, new, cflags, why in MUTATIONS:
        if only and not name.startswith(only):
            continue
        status, detail = build_and_run_in_copy(root, group, path, old, new, cflags)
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
        print(f"{'ok  ' if status == 'red' else 'HOLE'}  {name}: {verdict}", flush=True)
        tag, rest = name.split(" ", 1)
        report.append(f"| {tag} | {rest} | {verdict.replace('|', '/')} | {why} |")

    report.append("")
    if holes:
        report.append(f"**{holes} mutation(s) did not turn their gate red.**")
    else:
        report.append(f"All {len(MUTATIONS)} mutations compile and turn their gate red.")
        report.append("")
        report.append("What this does not prove: that any of it is fast. The gates hold "
                      "the rules of the stream, the value of the checksum and the shape "
                      "of the scrub's speed against a modelled companion, card and "
                      "storage budget. Throughput, and what the scrub settles at, are "
                      "the device's to report (L XSTATS, \"STFUP\", \"STSCR2 ceil=\").")
    if len(sys.argv) > 1:
        with open(sys.argv[1], "w", encoding="utf-8") as fh:
            fh.write("\n".join(report) + "\n")
    print()
    print("\n".join(report))
    return 1 if holes else 0


if __name__ == "__main__":
    sys.exit(main())
