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
  SC             tests/test_scratch_gate.c -- src/st_scratch.h, the shuttle's
                 ceiling (st80; st79's ceiling and its mutants are gone)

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
    # st80, st81: the shuttle's ceiling (st79's is gone, and so are its mutants;
    # st81 removed what st80 kept between holds and its step for every hiccup,
    # and SC-4, SC-6 and SC-12 put each of those back to show the gate sees it).
    ("SC-1 the shuttle has no ceiling", "SC", SCRATCH,
     "\t\tmag = scrub ? ceil : want;\n",
     "\t\tmag = want;\n\t\t(void)ceil;\n", [],
     "st78: a shuttle storage cannot feed is thrown between the limit and the "
     "cap every batch. The warble."),

    ("SC-2 the ceiling goes back up while the rocker is held", "SC", SCRATCH,
     "\t\t\t * the one after it, and leaves the count as it is) */\n\t\t\tx->short_run = 0u;\n\t\t}\n",
     "\t\t\t * the one after it, and leaves the count as it is) */\n\t\t\tx->short_run = 0u;\n"
     "\t\t\tif (x->ceil_q16 < ST_SCR_SUSTAIN_Q16) {\n"
     "\t\t\t\tx->ceil_q16 += ST_RS_ONE / 16u;\n"
     "\t\t\t\tif (x->ceil_q16 > ST_SCR_SUSTAIN_Q16) {\n"
     "\t\t\t\t\tx->ceil_q16 = ST_SCR_SUSTAIN_Q16;\n\t\t\t\t}\n\t\t\t}\n\t\t}\n", [],
     "st79: down when storage refuses, up when it seems it might not. The "
     "tape sags and recovers for as long as the button is down -- what "
     "hardware reported as accelerating and decelerating unpredictably."),

    ("SC-3 arriving is measured", "SC", SCRATCH,
     "\t\tx->grace_n    = (uint8_t)ST_SCR_SH_GRACE;\n",
     "\t\tx->grace_n    = 0u;\n", [],
     "The two short batches a healthy shuttle meets while the ring is "
     "re-centred are taken for a shortage: st73's scrub, held below 1.5x."),

    ("SC-4 two short windows running are taken for a shortage (st80)", "SC", SCRATCH,
     "\t\t\tif (x->short_run >= ST_SCR_SH_RUN) {\n",
     "\t\t\tif (x->short_run >= 2u) {\n", [],
     "st80's rule. Two running is what ONE hiccup looks like -- the throw, "
     "and the ring finding its place as the tape arrives back -- so every "
     "slow read of 10 ms or more takes the ceiling down, for the rest of "
     "the hold."),

    ("SC-5 a shortage is never acted on", "SC", SCRATCH,
     "\t\t\tif (x->short_run >= ST_SCR_SH_RUN) {\n",
     "\t\t\tif (false) {\n", [],
     "Storage a fifth short of what is asked, and the tape thrown between "
     "the limit and the cap every batch for as long as the button is down: "
     "st78."),

    ("SC-6 every later short window takes a sixteenth off (st80's ratchet)", "SC", SCRATCH,
     "\t\t\tif (x->shorts != UINT8_MAX) {\n\t\t\t\tx->shorts++;\n\t\t\t}\n\t\t} else if (!under) {\n",
     "\t\t\tif (to == 0u && x->shorts != 0u && x->ceil_q16 > ST_SCR_DRAG_Q16) {\n"
     "\t\t\t\tto = x->ceil_q16 - (x->ceil_q16 >> 4);\n\t\t\t}\n"
     "\t\t\tif (x->shorts != UINT8_MAX) {\n\t\t\t\tx->shorts++;\n\t\t\t}\n\t\t} else if (!under) {\n", [],
     "WHAT FAILED ON THE DEVICE. Hiccups a slower tape does nothing to "
     "prevent each take a step off the ceiling: 1.5x at power-on, the "
     "song's own speed fifteen seconds of shuttling later."),

    ("SC-7 the ceiling is set AT what storage supplies", "SC", SCRATCH,
     "\t\t\t\tto = mean - (mean >> ST_SCR_SH_MARGIN_SHIFT);\n",
     "\t\t\t\tto = mean + (mean >> ST_SCR_SH_MARGIN_SHIFT);\n", [],
     "Nothing left for the streamer to refill the ring with: the tape is "
     "asked for a little more than there is, which is where it started."),

    ("SC-8 the fall to a new ceiling is measured", "SC", SCRATCH,
     "\t\t\tx->arrived   = false;\n\t\t\tx->arrive_n  = 0u;\n\t\t\tx->short_run = 0u;\n",
     "\t\t\tx->arrive_n  = 0u;\n", [],
     "A tape that was in a hole when its ceiling came down is counted short "
     "again for the climb out of it, and the ceiling comes down twice for "
     "one shortage."),

    ("SC-9 the tail of a hole counts as another hole", "SC", SCRATCH,
     "\t\tconst bool is_short = under && x->win_hits != 0u;\n",
     "\t\tconst bool is_short = under;\n\t\t(void)x->win_hits;\n", [],
     "One slow read that takes several windows to climb out of reads as a "
     "run of them: a healthy shuttle is cut to the mean of its own recovery."),

    ("SC-10 st73's own easing is taken for being pushed down", "SC", SCRATCH,
     "\treturn (ceil_q16 >> 6) + (ceil_q16 >> 8);\n",
     "\treturn (ceil_q16 >> 7);\n", [],
     "The 1/64 the governor eases a shuttle that IS keeping up counts as "
     "storage refusing: the scrub everyone accepted is slowed."),

    ("SC-11 a tape shaken by an eighth is called steady", "SC", SCRATCH,
     "\treturn (ceil_q16 >> 6) + (ceil_q16 >> 8);\n",
     "\treturn (ceil_q16 >> 3);\n", [],
     "A ceiling just under the supply, and the governor still clipping the "
     "tape by a few percent every batch: a quieter warble, left alone."),

    ("SC-12 a hold starts from the ceiling the last one ended at (st80)", "SC", SCRATCH,
     "\t\t/* st81: every hold, either way, from the top */\n"
     "\t\tx->ceil_q16   = ST_SCR_SUSTAIN_Q16;\n",
     "\t\tif (x->ceil_q16 == 0u || x->ceil_q16 > ST_SCR_SUSTAIN_Q16) {\n"
     "\t\t\tx->ceil_q16 = ST_SCR_SUSTAIN_Q16;\n\t\t}\n", [],
     "WHAT FAILED ON THE DEVICE. What one hold was slowed to is where the "
     "next starts, in either direction: a shuttle slowed once stays slowed "
     "after the cause has gone -- 'subsequent forward shuttle attempts do "
     "not restore the intended behavior'."),

    ("SC-13 short windows anywhere in a hold add up", "SC", SCRATCH,
     "\t\t\t * the one after it, and leaves the count as it is) */\n\t\t\tx->short_run = 0u;\n",
     "\t\t\t * the one after it, and leaves the count as it is) */\n", [],
     "Four hiccups, minutes apart, read as a shortage: the ratchet again, "
     "one step for every four."),

    ("SC-14 the floor is the drag, under the song's own speed", "SC", SCRATCH,
     "\t\t\t\tto = ST_SCR_CEIL_FLOOR_Q16;\n",
     "\t\t\t\tto = ST_SCR_DRAG_Q16;\n", [],
     "Storage that supplies less than the song's speed takes the shuttle "
     "under it: a 'fast-forward' slower than playing. Not acceptable at any "
     "supply."),

    ("SC-15 stopping the transport keeps the ceiling", "SC", SCRATCH,
     "static inline void st_scr_xport_rest(st_scr_xport_t *x)\n{\n\tst_scr_xport_reset(x);\n}\n",
     "static inline void st_scr_xport_rest(st_scr_xport_t *x)\n{\n\tx->active = false;\n}\n", [],
     "Stop and play leave the last hold's state in place for the next one "
     "to trip over."),

    ("SC-16 a stroke is held under the ceiling", "SC", SCRATCH,
     "\t\tmag = scrub ? ceil : want;\n",
     "\t\tmag = (want > ceil) ? ceil : want;\n", [],
     "The throw of a scratch -- 2.0x, out of tape already in memory -- is "
     "capped at the shuttle's speed."),

    ("SC-17 the ceiling overrides the governor", "SC", SCRATCH,
     "\t\tmag = scrub ? ceil : want;\n\t\tif (mag > cap) {\n\t\t\tmag = cap;\n\t\t}\n",
     "\t\tmag = scrub ? ceil : want;\n\t\tif (!scrub && mag > cap) {\n\t\t\tmag = cap;\n\t\t}\n", [],
     "A shuttle runs into the end of what is in memory: the stall the "
     "governor exists to prevent."),

    ("SC-18 the ceiling has no floor", "SC", SCRATCH,
     "\t\t\tif (to < ST_SCR_CEIL_FLOOR_Q16) {\n\t\t\t\tto = ST_SCR_CEIL_FLOOR_Q16;\n\t\t\t}\n",
     "", [],
     "Starved storage and the shuttle is asked to crawl for the rest of the "
     "hold: under the song's own speed, which st81 rules out at any supply."),

    ("SC-19 one short window is taken for a shortage", "SC", SCRATCH,
     "\t\t\tif (x->short_run >= ST_SCR_SH_RUN) {\n",
     "\t\t\tif (x->short_run >= 1u) {\n", [],
     "Once is a pattern: one slow read of any length in a healthy hold and "
     "the shuttle is slower for the rest of it."),

    ("SC-20 leaving the shuttle does not end the hold", "SC", SCRATCH,
     "\tif (!scrub) {\n\t\tst_scr_ceiling_end(x);\n\t\treturn ST_SCR_SUSTAIN_Q16;\n\t}\n",
     "\tif (!scrub) {\n\t\treturn ST_SCR_SUSTAIN_Q16;\n\t}\n", [],
     "The rocker let go and held again is the same hold: the ceiling the "
     "first was slowed to, and its run of short windows, carry into the "
     "second."),

    ("SC-21 the settle margin is a sixteenth (st80)", "SC", SCRATCH,
     "\t\t\t\tto = mean - (mean >> ST_SCR_SH_MARGIN_SHIFT);\n",
     "\t\t\t\tto = mean - (mean >> 4);\n", [],
     "Under the supply, but not by what the governor wants in hand: the "
     "tape is still pushed back every batch, and the shortage takes a "
     "second step -- another half second of shaking -- to find."),

    ("SC-22 the tape is not given up on reaching its ceiling", "SC", SCRATCH,
     "\t\t    vmag + st_scr_sh_dip(x->ceil_q16) < x->v_last ||\n"
     "\t\t    ++x->arrive_n >= ST_SCR_SH_ARRIVE_MAX) {\n",
     "\t\t    false) {\n", [],
     "A tape storage will not let reach 1.5x is never measured at all, "
     "because it never arrives: st78, exactly."),

    ("SC-23 the end of the song is taken for storage falling short", "SC", SCRATCH,
     "\tif (song_edge) {\n",
     "\tif (song_edge && x->ceil_q16 == 0u) {\n", [],
     "A shuttle run into the last frame is eased to a crawl by the governor, "
     "and that crawl is taken for storage falling short: the hold's ceiling "
     "comes down for the end of the song."),

    ("SC-24 the audio block does not say when the edge is the song's", "SC", SCRATCH,
     "", "", ["-DTG_SCR_EDGE_UNTOLD"],
     "TRANSCRIPTION (tests/test_transport_gate.c's audio block, which is "
     "main.c's): the same, from the caller's side. The wiring check holds "
     "main.c to the call."),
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
        if path is not None and old != "":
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
    report = ["# Fast upload, CRC-32 (st79) and the shuttle's ceiling (st80): mutation results", ""]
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
                      "storage budget. Throughput, and what the shuttle settles at, are "
                      "the device's to report (L XSTATS, \"STFUP\", \"STSCR2 ceil= cf= cb=\").")
    if len(sys.argv) > 1:
        with open(sys.argv[1], "w", encoding="utf-8") as fh:
            fh.write("\n".join(report) + "\n")
    print()
    print("\n".join(report))
    return 1 if holes else 0


if __name__ == "__main__":
    sys.exit(main())
