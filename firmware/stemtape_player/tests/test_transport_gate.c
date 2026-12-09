/*
 * test_transport_gate.c -- THE INTEGRATED TRANSPORT GATE (st67).
 *
 * WHAT IS REAL AND WHAT IS MODELLED. Read this before trusting a green run.
 *
 *   REAL PRODUCTION CODE, linked or included unchanged:
 *     st_transport.h      every transport decision: the invariant, the
 *                         underrun policy, loop arm / due / jump / backstop,
 *                         run bounds, the group commit, the per-stem release
 *     st_stem_stream.c    song position, residency state, seek, advance
 *     st_stem_bufmbox.c   the sector ring handoff, incl. claim-before-write
 *     st_rs_cursor.h      the resampler cursor walk and the shared lane
 *     st_resample.h, st_seam.h, st_planar.[ch], st_pitch.[ch]
 *
 *   TRANSCRIBED from main.c (kept honest by
 *   .github/scripts/stemtape_player_transport_wiring_check.py, which fails
 *   if main.c stops making these calls in this order):
 *     audio_block()       the ORDER in which stem_audio_block() calls the
 *                         functions above, the residency acquire, the
 *                         request publish, the reverse-request block
 *     render_run()        stem_render_run()'s cursor skeleton (no FX, no
 *                         mix, no meter: positions and samples only)
 *
 *   MODELLED (not production, and the limit of what this gate can say):
 *     the streamer        a single-threaded scheduler that calls the REAL
 *                         producer functions and completes each read after
 *                         a configurable cost. It is not the eMMC, not the
 *                         Zephyr scheduler, and not concurrent.
 *     the loop pin        base/count per region, loaded by that streamer
 *     the control thread  loop bounds, reverse requests, rate
 *     the tape            a synthetic song whose samples encode
 *                         (stem, song frame), so alignment is checked in
 *                         the RENDERED AUDIO, not only in the counters
 *
 * WHY THE OLD GATES PASSED WHILE THE DEVICE FAILED. test_loop_pitch_gate.c
 * and friends are self-contained models of main.c's loop: a green run proved
 * the model, and the model had quietly left out the arming clamp, had a
 * perfect streamer, and never let one stem miss alone. Nothing here is a
 * second copy of a transport decision; a wrong decision is wrong in the
 * firmware too.
 *
 * THIS IS STILL NOT THE DEVICE. No timing, no audio thread pre-empting a
 * read, no real storage. It establishes that the logic keeps four stems on
 * one tape under every sequence below; what it sounds like is a hardware
 * question.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "st_pitch.h"
#include "st_planar.h"
#include "st_resample.h"
#include "st_rs_cursor.h"
#include "st_scratch.h"
#include "st_seam.h"
#include "st_stem_bufmbox.h"
#include "st_stem_scr.h"
#include "st_stem_stream.h"
#include "st_transport.h"
#include "st_v11_format.h"

#define NS          ST_PL_STEMS
#define FPS         ST11_FRAMES_PER_SECTOR
#define BLK_FRAMES  256u
#define SLOTS       ST_STEM_MBOX_SLOTS
#define REFILL      ST_LAT_REFILL_GROUPS
#define PIN_DEPTH   ST_LAT_RESIDENCY_SECTORS
#define JUMP_WRAP   2u
#define TAPE_MOD    60000u

static int g_checks, g_failures, g_cases;

#ifndef TG_FAIL_PRINT_MAX
#define TG_FAIL_PRINT_MAX 40
#endif
#define CHECK(cond, ...)                                                       \
	do {                                                                   \
		g_checks++;                                                    \
		if (!(cond)) {                                                 \
			if (g_failures < TG_FAIL_PRINT_MAX) {                               \
				printf("  FAIL %s:%d: ", __FILE__, __LINE__);  \
				printf(__VA_ARGS__);                           \
				printf("\n");                                  \
			}                                                      \
			g_failures++;                                          \
		}                                                              \
	} while (0)

#define CASE(name)                                                             \
	do {                                                                   \
		g_cases++;                                                     \
		printf("case %d: %s\n", g_cases, (name));                      \
	} while (0)

/* ------------------------------------------------------------------ tape */

static int16_t tape_l(uint32_t frame)
{
	return (int16_t)((int32_t)(frame % TAPE_MOD) - 30000);
}
static int16_t tape_r(uint32_t stem)
{
	return (int16_t)((stem + 1u) * 1000u);
}
/*
 * st74: THE OFFLINE SCRATCH RENDERER'S HOOKS (tests/scratch_render.c). With
 * TG_RENDER_HOOKS the tape is real audio and every rendered output frame is
 * handed out, so the SAME machine the gates check -- the production gesture,
 * control pass, velocity, transport, governor, mailbox, planar decode and
 * resampler cursor -- can be LISTENED to. The synthetic tape's sample checks
 * mean nothing against real audio and are compiled out; no gate defines
 * this, and nothing in the firmware knows it exists.
 */
#ifdef TG_RENDER_HOOKS
static void tg_tape_frame(uint32_t stem, uint32_t frame, int16_t *l, int16_t *r);
static void tg_out_frame(const int32_t *l, const int32_t *r);
#endif

static void tape_group(uint8_t *buf, uint32_t stem, uint32_t group, uint32_t frames)
{
	uint32_t f;

	memset(buf, 0, ST_PL_GROUP_BYTES);
	for (f = 0; f < FPS; f++) {
		const uint32_t fr = group * FPS + f;
		uint32_t w;

		if (fr >= frames) {
			break;
		}
#ifdef TG_RENDER_HOOKS
		{
			int16_t hl = 0, hr = 0;

			tg_tape_frame(stem, fr, &hl, &hr);
			w = ((uint32_t)(uint16_t)hl) | (((uint32_t)(uint16_t)hr) << 16);
		}
#else
		w = ((uint32_t)(uint16_t)tape_l(fr)) | (((uint32_t)(uint16_t)tape_r(stem)) << 16);
#endif
		memcpy(buf + st_pl_frame_off(f), &w, sizeof(w));
	}
}

/* ------------------------------------------------- the machine under test */

static st_stream_t       S[NS];
static st_stem_mbox_t    MB[NS];
static uint8_t           RING[NS][SLOTS][ST_PL_GROUP_BYTES];
static int32_t           RING_TAG[NS][SLOTS];   /* group physically in the buffer, -1 = being written */
static uint8_t           PINBUF[NS][2u * PIN_DEPTH][ST_PL_GROUP_BYTES];
static int32_t           PIN_BASE[2], PIN_COUNT[2], PIN_WANT[2];
static int32_t           PIN_TAG[2u * PIN_DEPTH];   /* group physically in each pin buffer */
static uint8_t           SILENT[ST_PL_GROUP_BYTES];
static uint8_t           ACTIVE_SLOT[NS];
static bool              PIN_ADOPTED[NS];
static uint32_t          PIN_BUSY;              /* regions the last block read from */
static uint32_t          FRAC[NS];
static bool              PV[NS];
static st11_audio_frame_t PREV;
static st_seam_t         SEAM;
static uint8_t           JUMP_PEND;
static uint32_t          JUMP_TO, SEAM_LO, SEAM_HI;
static uint8_t           TRANSPORT;
/* st72: master scratch -- main.c's s_scr, s_stem_xdir, s_stem_jump_dir */
static st_scr_xport_t    SCR;
static st_xport_gov_t    GOV;
static int8_t            XDIR;
static int8_t            JUMP_DIR;
static st_xport_lap_t    LAP;          /* st82: main.c's s_stem_lap */
static bool              PULL_PEND;    /* st82 (rig only): the pending wrap was armed
					* by a resize, so its jump ends no lap */
static st_xport_policy_t POL;
static st_xport_diag_t   D;
/* st77: independent stem scratch -- main.c's s_sscr */
static st_sscr_voice_t   SSCR;
static uint32_t          SONG_FRAMES, SONG_SECTORS;

/* the control thread's outputs */
static struct {
	uint32_t rate_q16;
	bool     at_rest;       /* pitch at unity, no glide, inertia at unity */
	bool     loop_active;
	uint32_t lp_lo, lp_hi;
	bool     exit_req;
	uint32_t reverse_req;   /* 0 none, else stem + 1 */
	uint32_t scr_cmd;       /* st72: ST_SCR_CMD_*, as the control pass publishes it */
	uint32_t sscr_cmd;      /* st77: ST_SSCR_CMD_*, likewise */
} C;

/* the streamer model */
typedef struct {
	bool     active, is_pin, fail;
	uint32_t stem, first, slot, n, region;
	int32_t  base;
	int64_t  remain_us;
} inflight_t;

static struct {
	inflight_t in;
	uint32_t   rr;
	uint32_t   read_us[NS];
	int64_t    blackout_us[NS];   /* reads for this stem fail while > 0 */
	uint32_t   avail_us;          /* streamer CPU per audio block */
	/* st81: THE STREAMER'S IDLE SLEEP. streamer_thread() sleeps when a pass
	 * finds nothing to read, and until st81 that was k_msleep(2): a request
	 * the audio thread posted during the sleep waited for the sleep to end.
	 * poll_us is that sleep; 0 is st81's streamer, which the request wakes. */
	uint32_t   poll_us;
	int64_t    nap_us;            /* what is left of the sleep it is in */
	bool       pin_enabled, pin_just_loaded;
	int64_t    slow_us[NS];       /* this stem's reads are slow while > 0 */
	uint32_t   reads, stale, claim_lost;
	uint64_t   read_blocks;
	uint32_t   reads_stem[NS];
} ST;

/* observations */
static struct {
	uint64_t out_frames, stalled_blocks, blocks;
	uint64_t audible[NS];
	uint32_t silent_blocks_now[NS], silent_blocks_max[NS];
	uint32_t runs_this_block, runs_max;
	uint32_t h_unity, h_locked, h_group, h_indep;
	uint64_t master_src;            /* source frames the master consumed */
	uint64_t lap_src;               /* ... since the last wrap           */
	uint32_t laps, laps_exact, lap_short_max, lap_long_max;
	bool     lap_valid;
	uint32_t arm_min;               /* shortest countdown ever armed with */
	uint32_t jump_slack_max;        /* frames_to_jump left when jumping   */
	uint32_t post_boundary;         /* rendered frames at/after loop end  */
	/* st82: WHERE EVERY AUDIBLE FRAME CAME FROM, [0] the ordinary group,
	 * [1] reversed lanes -- and how many came from outside the window the
	 * control thread has PUBLISHED (C.lp_lo, C.lp_hi), which is not a
	 * number the transport computes. Reset with obs_reset(). */
	uint32_t src_lo[2], src_hi[2], src_n[2], out_win[2];
	/* ...and every loop jump of the master: where it stood, where it
	 * landed. [0] a lap's wrap, [1] a resize bringing the head back. */
	uint32_t jump_n[2], jump_from_lo[2], jump_from_hi[2], jump_to_lo[2], jump_to_hi[2];
	uint32_t ring_violations;       /* rendered from a buffer not holding `needed` */
	uint32_t sample_bad, cross_bad, idx_bad;
	uint32_t rev_checked, rev_bad;     /* reversed-lane rendered samples */
	uint32_t orphan_fade;             /* frames faded down with no wrap pending */
	uint32_t rev_seeked_by_wrap;
	uint32_t block_spread_max, block_frac_bad;
	/* st72 */
	uint32_t scr_blocks;              /* blocks the hand owned              */
	uint32_t scr_runs_max;            /* most runs in one such block        */
	uint32_t scr_stalled;             /* ... cut short by a stall           */
	uint32_t edge_holds;              /* runs held at a song edge           */
	uint32_t back_checked, back_bad;  /* ordinary samples rendered backward */
	uint32_t out_of_song;             /* a cursor index outside the song    */
	uint32_t eof_under_hand;          /* end of song reached under the hand */
	int64_t  travel_q16;              /* signed tape travelled, Q16 frames  */
	uint32_t rest_moved;              /* runs that consumed tape at rate 0  */
	/* st73 */
	uint32_t scr_governed;            /* blocks the runway lowered a stroke */
	uint32_t scr_struck;              /* strokes the audio side took up     */
	uint32_t scr_vpeak[2];            /* largest velocity, [0] fwd [1] back */
	uint32_t scr_vblocks[2];          /* blocks at a velocity of that sign  */
	int64_t  scr_travel[2];           /* source frames (Q16) by direction   */
	uint32_t scr_runway_last;         /* the runway the last block was given */
	uint32_t fast_runs;               /* runs rendered above 1x             */
} O;

/* st82: start the source and jump observations afresh */
static void obs_reset(void)
{
	unsigned w;

	for (w = 0; w < 2u; w++) {
		O.src_lo[w] = UINT32_MAX;
		O.src_hi[w] = 0u;
		O.src_n[w] = 0u;
		O.out_win[w] = 0u;
		O.jump_n[w] = 0u;
		O.jump_from_lo[w] = UINT32_MAX;
		O.jump_from_hi[w] = 0u;
		O.jump_to_lo[w] = UINT32_MAX;
		O.jump_to_hi[w] = 0u;
	}
}

static bool s_was_silent[NS];
static bool s_scr_was_on;            /* st72: the previous block was the hand's */
static uint32_t s_scr_engage_pos;    /* ... and where it took the tape up       */
static uint32_t SETTLE[NS];
static bool rejoin_frac_zero;
static uint32_t g_lap_stall_worst, g_lap_stall_laps;
static int g_lap_stall_half;
static uint32_t g_runs_max_seen;      /* TG_REJOIN_FRAC_ZERO: the st66 rejoin */

static void rs_drop(void)
{
	uint32_t k;

	for (k = 0; k < NS; k++) {
		PV[k] = false;
		FRAC[k] = 0u;
	}
}
static bool rs_all_aligned(void)
{
	uint32_t k;

	for (k = 0; k < NS; k++) {
		if (FRAC[k] != 0u) {
			return false;
		}
	}
	return true;
}

static void machine_init(uint32_t frames)
{
	uint32_t k, g;

	memset(&C, 0, sizeof(C));
	memset(&ST, 0, sizeof(ST));
	memset(&O, 0, sizeof(O));
	obs_reset();
	memset(&D, 0, sizeof(D));
	memset(&POL, 0, sizeof(POL));
	memset(&PREV, 0, sizeof(PREV));
	memset(RING_TAG, 0xff, sizeof(RING_TAG));
	memset(PIN_ADOPTED, 0, sizeof(PIN_ADOPTED));
	memset(s_was_silent, 0, sizeof(s_was_silent));
	memset(SETTLE, 0, sizeof(SETTLE));
	PIN_BUSY = 0u;
	SONG_FRAMES = frames;
	SONG_SECTORS = (frames + FPS - 1u) / FPS;
	C.rate_q16 = ST_RS_ONE;
	C.at_rest = true;
	O.arm_min = UINT32_MAX;
	st_seam_reset(&SEAM);
	JUMP_PEND = 0u;
	PULL_PEND = false;
	st_xport_lap_reset(&LAP);
	TRANSPORT = 0u;
	st_scr_xport_reset(&SCR);
	st_xport_gov_reset(&GOV);
	st_sscr_voice_reset(&SSCR);
	s_scr_was_on = false;
	s_scr_engage_pos = 0u;
	XDIR = 1;
	JUMP_DIR = 1;
	rs_drop();
	for (k = 0; k < 2u; k++) {
		PIN_BASE[k] = -1;
		PIN_COUNT[k] = 0;
		PIN_WANT[k] = -1;
	}
	for (k = 0; k < NS; k++) {
		(void)st_stream_init(&S[k], 0u, SONG_SECTORS * ST11_BLOCKS_PER_SECTOR, frames,
				      SONG_SECTORS, false);
		st_stem_mbox_init(&MB[k], 0u);
		/* stem_prime_group0() + stem_prime_read_ahead() */
		for (g = 0; g < SLOTS && g < SONG_SECTORS; g++) {
			tape_group(RING[k][g % SLOTS], k, g, frames);
			RING_TAG[k][g % SLOTS] = (int32_t)g;
			if (g > 0u) {
				st_stem_mbox_publish_ready(&MB[k], g, g % SLOTS);
			}
		}
		st_stream_play(&S[k]);
		ST.read_us[k] = ST_LAT_READ_TYP_US;
	}
	ST.avail_us = 4300u;
	ST.pin_enabled = true;
}

/* ---------------------------------------------------- the streamer model */

static void streamer_finish(void)
{
	inflight_t *in = &ST.in;
	uint32_t i, k;

	if (in->is_pin) {
		uint32_t filled = PIN_DEPTH;

		if ((uint32_t)in->base >= SONG_SECTORS) {
			filled = 0u;
		} else if (filled > SONG_SECTORS - (uint32_t)in->base) {
			filled = SONG_SECTORS - (uint32_t)in->base;
		}
		for (k = 0; k < NS; k++) {
			for (i = 0; i < filled; i++) {
				tape_group(PINBUF[k][in->region * PIN_DEPTH + i], k,
					   (uint32_t)in->base + i, SONG_FRAMES);
				PIN_TAG[in->region * PIN_DEPTH + i] = (int32_t)((uint32_t)in->base + i);
			}
		}
		if (filled > 0u) {
			PIN_COUNT[in->region] = (int32_t)filled;
			PIN_BASE[in->region] = in->base;
		}
	} else {
		const uint32_t rq = st_stem_mbox_producer_requested_sector(&MB[in->stem]);

		ST.reads++;
		ST.reads_stem[in->stem]++;
		if (in->first + in->n <= rq || in->first >= rq + SLOTS) {
			ST.stale++;
		}
		if (!in->fail) {
			for (i = 0; i < in->n; i++) {
				tape_group(RING[in->stem][in->slot + i], in->stem, in->first + i,
					   SONG_FRAMES);
				RING_TAG[in->stem][in->slot + i] = (int32_t)(in->first + i);
				st_stem_mbox_publish_ready(&MB[in->stem], in->first + i,
							   st_stem_mbox_slot_of(in->first + i));
			}
		}
	}
	in->active = false;
}

static bool streamer_start(void)
{
	inflight_t *in = &ST.in;
	uint32_t r, k;

	/* the pin first, as streamer_thread() does -- ONE region, then a ring
	 * read, then the other region */
	for (r = 0; r < 2u && !ST.pin_just_loaded; r++) {
		if (PIN_BASE[r] != PIN_WANT[r] && (PIN_BUSY & (1u << r)) != 0u) {
			continue;       /* streamer_thread(): a busy region is left alone */
		}
		if (PIN_WANT[r] >= 0 && PIN_BASE[r] != PIN_WANT[r]) {
			PIN_COUNT[r] = 0;
			PIN_BASE[r] = -1;
			for (k = 0; k < PIN_DEPTH; k++) {
				PIN_TAG[r * PIN_DEPTH + k] = -1;   /* being rewritten from now */
			}
			in->active = true;
			in->is_pin = true;
			in->region = r;
			in->base = PIN_WANT[r];
			in->remain_us = (int64_t)NS * ST.read_us[0];
			ST.pin_just_loaded = true;
			return true;
		}
		if (PIN_WANT[r] < 0 && PIN_BASE[r] >= 0) {
			PIN_COUNT[r] = 0;
			PIN_BASE[r] = -1;
		}
	}
	ST.pin_just_loaded = false;
	ST.rr = (ST.rr + 1u) & (NS - 1u);
	for (k = 0; k < NS; k++) {
		const uint32_t stem = (ST.rr + k) & (NS - 1u);
		uint32_t first, slot, n, i;

		if (!st_stem_mbox_producer_next_run(&MB[stem], SONG_SECTORS, REFILL, &first, &slot,
						     &n)) {
			continue;
		}
		if (!st_stem_mbox_producer_claim(&MB[stem], slot, n)) {
			ST.claim_lost++;
			continue;
		}
		/* THE READ STARTS WRITING NOW. From here until it completes the
		 * buffers hold neither the old group nor the new one. */
		for (i = 0; i < n; i++) {
			memset(RING[stem][slot + i], 0x5a, ST_PL_GROUP_BYTES);
			RING_TAG[stem][slot + i] = -1;
		}
		in->active = true;
		in->is_pin = false;
		in->stem = stem;
		in->first = first;
		in->slot = slot;
		in->n = n;
		in->fail = (ST.blackout_us[stem] > 0);
		/* WHAT A READ COSTS. st_planar.h's hardware fit, us = 650 +
		 * 159 * blocks (four blocks a group), scaled by the 1.43 the
		 * same capture measured between a bench read and one taken
		 * during live playback. A 3-group read costs 3657 us, a 1-group
		 * read 1839 -- half of which is the fixed cost a reversed stem
		 * used to pay once per sector. read_us[] above the typical
		 * figure (a slow-card episode) scales the whole read. */
		in->remain_us = ((int64_t)(650 + 636 * (int64_t)n) * 143 / 100) *
				(int64_t)ST.read_us[stem] / (int64_t)ST_LAT_READ_TYP_US;
		ST.read_blocks += 4u * n;
		return true;
	}
	return false;
}

static void streamer_run(int64_t us)
{
	uint32_t k;

	for (k = 0; k < NS; k++) {
		if (ST.blackout_us[k] > 0) {
			ST.blackout_us[k] -= ST_XPORT_BLOCK_US;
		}
		if (ST.slow_us[k] > 0) {
			ST.slow_us[k] -= ST_XPORT_BLOCK_US;
			if (ST.slow_us[k] <= 0) {
				ST.read_us[k] = ST_LAT_READ_TYP_US;
			}
		}
	}
	/* a sleep runs on the wall clock: through the audio thread's part of
	 * the block as well as the streamer's own */
	if (ST.nap_us > 0) {
		ST.nap_us -= (int64_t)ST_XPORT_BLOCK_US - us;
		if (ST.nap_us < 0) {
			ST.nap_us = 0;
		}
	}
	while (us > 0) {
		if (!ST.in.active) {
			if (ST.nap_us > 0) {
				if (ST.nap_us >= us) {
					ST.nap_us -= us;
					break;
				}
				us -= ST.nap_us;
				ST.nap_us = 0;
			}
			if (!streamer_start()) {
				if (ST.poll_us == 0u) {
					break;          /* woken by the next request */
				}
				ST.nap_us = (int64_t)ST.poll_us;
				continue;
			}
		}
		if (ST.in.remain_us > us) {
			ST.in.remain_us -= us;
			break;
		}
		us -= ST.in.remain_us;
		streamer_finish();
	}
}

static bool pin_lookup(uint32_t sector, uint32_t *idx)
{
	uint32_t r;

	if (!ST.pin_enabled) {
		return false;
	}
	for (r = 0; r < 2u; r++) {
		if (PIN_BASE[r] < 0 || PIN_COUNT[r] <= 0) {
			continue;
		}
		if (sector < (uint32_t)PIN_BASE[r] ||
		    sector >= (uint32_t)PIN_BASE[r] + (uint32_t)PIN_COUNT[r]) {
			continue;
		}
		*idx = r * PIN_DEPTH + (sector - (uint32_t)PIN_BASE[r]);
		return true;
	}
	return false;
}

/* --------------------------------------------- stem_render_run, skeleton */

static void render_run(const uint8_t *const grp[NS], const uint32_t fig[NS], uint32_t n,
			uint32_t rate_q16, const uint32_t src_avail[NS], uint32_t used_out[NS],
			const int8_t dirs[NS], const bool resident[NS], const uint32_t needed[NS],
			const bool was_silent[NS], uint32_t bound_hi, uint32_t bound_lo)
{
	uint32_t frac[NS], cur[NS], idx[NS];
	uint32_t sp, k;
	bool together = true;
	bool settling[NS];      /* interpolator not yet on real, valid history */

	for (sp = 0; sp < NS; sp++) {
		frac[sp] = FRAC[sp];
		cur[sp] = 0u;
		/* A lane whose `prev` is not the tape's own frame behind the
		 * cursor -- it is being primed this run (after a seek, a
		 * rejoin or a direction change), or it was rendering the silent
		 * group last run -- holds or blends from that for as many output
		 * frames as the cursor takes to move on: one above 1x, a few
		 * below, and across a run boundary if the run was a single
		 * frame. Its POSITION is checked like any other lane's (idx_bad,
		 * the block-boundary spread); its SAMPLES are not compared
		 * against lanes with real history until its cursor has moved
		 * three source frames. */
		if (!PV[sp] || was_silent[sp]) {
			SETTLE[sp] = 3u;
		}
		settling[sp] = SETTLE[sp] > 0u;
		if (dirs[sp] < 0 || fig[sp] != fig[0]) {
			together = false;
		}
	}
	const bool unity = (rate_q16 == ST_RS_ONE) && rs_all_aligned() && together;
	const bool locked = !unity && st_rs_cursor_locked(fig, dirs, src_avail, frac, PV);
	const bool sscr_on = st_sscr_busy(&SSCR);       /* st77 */
	uint32_t g_lead = 0u;
#ifdef TG_NO_GROUP
	const uint32_t group = 0u;
#else
	const uint32_t group = (!unity && !locked)
			       ? st_rs_cursor_group(fig, dirs, src_avail, frac, PV, &g_lead)
			       : 0u;
#endif

	if (unity) {
		O.h_unity++;
	} else if (locked) {
		O.h_locked++;
	} else if (group != 0u) {
		O.h_group++;
	} else {
		O.h_indep++;
	}

	for (k = 0; k < n; k++) {
		st11_audio_frame_t frame;
		uint32_t abs_idx[NS];
		int32_t ref_l = 0;
		bool have_ref = false;

		if (unity) {
			st_pl_decode_frame_shared(grp, fig[0] + k, &frame);
			for (sp = 0; sp < NS; sp++) {
				cur[sp] = k;
				abs_idx[sp] = needed[sp] * FPS + fig[0] + k;
			}
		} else {
			st11_audio_frame_t nxt;

			if (group != 0u) {
				st_rs_cursor_index_g(fig, dirs, src_avail, cur, idx, group, g_lead);
			} else {
				st_rs_cursor_index(fig, dirs, src_avail, cur, idx, locked);
			}
			if (group != 0u) {
				st_rs_cursor_fetch_g(grp, idx, &nxt);
			} else {
				st_rs_cursor_fetch(grp, idx, &nxt, locked);
			}
			for (sp = 0; sp < NS; sp++) {
				abs_idx[sp] = needed[sp] * FPS + idx[sp];
			}
			st_rs_cursor_prime(&nxt, &PREV, PV, locked);
			for (sp = 0; sp < NS; sp++) {
				const int32_t pl = PREV.stem_l[sp];
				const int32_t pr = PREV.stem_r[sp];

				frame.stem_l[sp] = pl + (int32_t)(((int64_t)(nxt.stem_l[sp] - pl) *
								    (int32_t)frac[sp]) >> 16);
				frame.stem_r[sp] = pr + (int32_t)(((int64_t)(nxt.stem_r[sp] - pr) *
								    (int32_t)frac[sp]) >> 16);
			}
			if (group != 0u) {
				st_rs_cursor_advance_g(grp, fig, dirs, src_avail, idx, &nxt, rate_q16,
						       frac, cur, &PREV, group, g_lead);
			} else {
				st_rs_cursor_advance(grp, fig, dirs, src_avail, idx, &nxt, rate_q16,
						     frac, cur, &PREV, locked);
			}
		}

#ifdef TG_RENDER_HOOKS
		tg_out_frame(frame.stem_l, frame.stem_r);
#else
		/* ---- THE AUDIO, CHECKED. Every audible stem's R is its own
		 * marker (the right stem's bytes, not another's, not a buffer
		 * being rewritten) and its L is the tape at the frame the
		 * cursor is on. Every audible FORWARD stem carries the SAME L:
		 * that is integer alignment, read out of the rendered samples. */
		for (sp = 0; sp < NS; sp++) {
			const bool skip_edge = settling[sp] && !unity;
			const uint32_t a = abs_idx[sp];
			int32_t l_at, l;

			if (resident[sp]) {
				const unsigned w = st_xport_ordinary(&S[sp]) ? 0u : 1u;

				if (a < O.src_lo[w]) {
					O.src_lo[w] = a;
				}
				if (a > O.src_hi[w]) {
					O.src_hi[w] = a;
				}
				O.src_n[w]++;
				if (C.loop_active && C.lp_hi > C.lp_lo &&
				    (a < C.lp_lo || a >= C.lp_hi)) {
					O.out_win[w]++;
				}
			}

			if (!st_xport_ordinary(&S[sp])) {
				/* an independent lane answers only for its own bytes */
				/* A REVERSED lane answers for its own bytes AND for
				 * the frame it is on: travelling backward, the frame
				 * behind the cursor is the one AFTER it in the song,
				 * so its blend lies between tape(a) and tape(a+1) --
				 * or up to two frames further on for the one output
				 * frame a sector join forces (st_rs_cursor.h). */
				if (resident[sp] && !skip_edge && dirs[sp] < 0) {
					const int32_t lr = frame.stem_l[sp];
					const int32_t lo = tape_l(a);
					const uint32_t am = a % TAPE_MOD;

					O.rev_checked++;
					if (frame.stem_r[sp] != tape_r(sp) ||
					    (am > 2u && am < TAPE_MOD - 4u &&
					     (lr < lo || lr - lo > (unity ? 0 : 2)))) {
						O.rev_bad++;
						if (O.rev_bad <= 3u) {
							printf("    rev lane %u: a=%u l=%d tape=%d r=%d "
							       "rate=%u unity=%d locked=%d\n",
							       (unsigned)sp, (unsigned)a, (int)lr,
							       (int)lo, (int)frame.stem_r[sp],
							       (unsigned)rate_q16, (int)unity,
							       (int)locked);
						}
					}
				}
				continue;
			}
			if (abs_idx[sp] != abs_idx[TRANSPORT]) {
				O.idx_bad++;
			}
			if (a >= SONG_FRAMES) {
				O.out_of_song++;
			}
			if (!resident[sp]) {
				continue;
			}
			O.audible[sp]++;
			if (a >= bound_hi || a < bound_lo) {
				O.post_boundary++;
			}
			if (skip_edge || (a % TAPE_MOD) < 2u || (a % TAPE_MOD) > TAPE_MOD - 3u) {
				continue;
			}
			l = frame.stem_l[sp];
			l_at = tape_l(a);
			if (dirs[sp] < 0) {
				/* st72: THE WHOLE TRANSPORT GOING BACKWARD. The
				 * frame behind the cursor is the one AFTER it in
				 * the song, so the blend lies between tape(a)
				 * and tape(a+1) -- two further for the one output
				 * frame a sector join forces. Every audible
				 * ordinary stem must still carry the SAME sample:
				 * that is the group being one tape, read backward
				 * out of the rendered audio. */
				O.back_checked++;
				if (frame.stem_r[sp] != tape_r(sp) || l < l_at ||
				    l - l_at > 2) {
					O.back_bad++;
					if (O.back_bad <= 3u) {
						printf("    back lane %u: a=%u l=%d tape=%d rate=%u\n",
						       (unsigned)sp, (unsigned)a, (int)l,
						       (int)l_at, (unsigned)rate_q16);
					}
				}
				if (!have_ref) {
					ref_l = l;
					have_ref = true;
				} else if (l != ref_l) {
					O.cross_bad++;
				}
				continue;
			}
			/* The blend sits between the frame AT the cursor and the
			 * one behind it; above 1x the cursor's hard bound at a
			 * sector join puts "behind" two frames back for that one
			 * output frame (st_rs_cursor.h). On the unity path, or a
			 * lane primed this frame, it is the frame itself. */
			if (frame.stem_r[sp] != tape_r(sp) || l > l_at ||
			    l_at - l > (unity ? 0 : 2)) {
				O.sample_bad++;
			}
			if (!have_ref) {
				ref_l = l;
				have_ref = true;
			} else if (l != ref_l) {
				O.cross_bad++;
			}
		}
#endif /* TG_RENDER_HOOKS */
		/* st77: main.c, between the decode and the mixer. (Here after
		 * the checks above, which are of what the STREAMS decoded.) */
		{
#ifdef TG_SSCR_OBSERVE
			const st11_audio_frame_t decoded = frame;
#endif
			if (sscr_on) {
				st_sscr_frame(&SSCR, MB, (const uint8_t *)RING, sizeof(RING[0]),
					      frame.stem_l, frame.stem_r);
			}
#ifdef TG_SSCR_OBSERVE
			TG_SSCR_OBSERVE(&decoded, &frame, resident);
#endif
		}
		/* A FADE STILL GOING DOWN WITH NO WRAP AT THE BOTTOM OF IT is
		 * an attenuation nobody asked for (the st67 release dip). The
		 * one frame at the very bottom, just after the jump, is the
		 * join itself and is not counted. */
		if (SEAM.phase == ST_SEAM_DOWN && SEAM.step < ST_SEAM_FRAMES &&
		    JUMP_PEND == 0u) {
			O.orphan_fade++;
		}
		st_seam_tick(&SEAM);
	}
	O.out_frames += n;

	if (unity) {
		for (sp = 0; sp < NS; sp++) {
			used_out[sp] = n;
#ifndef TG_UNITY_KEEPS_STALE_PREV
			PV[sp] = false;         /* main.c: the history is stale now */
#endif
		}
		return;
	}
	if (group != 0u) {
		st_rs_cursor_finish_g(frac, cur, src_avail, FRAC, used_out, group, g_lead);
	} else {
		st_rs_cursor_finish(frac, cur, src_avail, FRAC, used_out, locked);
	}
	for (sp = 0; sp < NS; sp++) {
		SETTLE[sp] = (SETTLE[sp] > used_out[sp]) ? SETTLE[sp] - used_out[sp] : 0u;
	}
}

/* ------------------------------------------ stem_audio_block, transcribed */

static void end_of_song(void)
{
	uint32_t k;

	for (k = 0; k < NS; k++) {
		st_stream_end_of_song(&S[k]);
	}
	rs_drop();
	JUMP_PEND = 0u;
	st_seam_reset(&SEAM);
	st_sscr_voice_abort(&SSCR, MB);         /* main.c: stem_scratch_abort() */
}

static void audio_block(void)
{
	const uint32_t normal_q16 = st_rs_rate_clamp(C.rate_q16);
	/* st73: the hand. main.c: the runway in the commanded direction, then
	 * st_scr_xport_block(&s_scr, cmd, normal_q16, runway). */
	uint32_t rate_q16 = normal_q16;
	int xdir = 1;
	uint32_t scr_edge = 0u;
	uint32_t scr_runway = UINT32_MAX;
	bool scr_song_edge = false;                  /* st80 */
	/* main.c: the governor watches the edge with no hand on the tape too,
	 * forward, so a stroke begins knowing how long the fetch has run. */
#ifdef TG_SCR_GOV_COLD   /* mutation: asked only while a hand commands a direction */
	const int gov_dir = st_scr_cmd_dir(C.scr_cmd);
#else
	const int gov_dir = ((C.scr_cmd & ST_SCR_CMD_ON) != 0u) ? st_scr_cmd_dir(C.scr_cmd) : 1;
#endif
	uint32_t scr_cap_gov = ST_SCR_CAP_FREE;

	if (gov_dir != 0) {
		const bool g_on = C.loop_active && C.lp_hi > C.lp_lo;
		const uint32_t g_lo = g_on ? C.lp_lo : 0u;
		const uint32_t g_hi = g_on ? C.lp_hi : 0u;

		scr_runway = st_xport_runway(S, MB, gov_dir, SONG_SECTORS,
					     pin_lookup, g_on, g_lo,
					     st_xport_loop_end(g_on, &S[TRANSPORT], g_lo, g_hi),
					     &scr_edge);
		scr_cap_gov = st_xport_gov_cap(&GOV, scr_runway, scr_edge, gov_dir, REFILL);
		scr_song_edge = st_xport_edge_is_song(scr_runway, scr_edge, SONG_SECTORS);
	} else {
		st_xport_gov_reset(&GOV);
	}
#ifndef TG_SCR_EDGE_UNTOLD   /* mutation: the shuttle is not told about the song's ends */
	st_scr_xport_edge(&SCR, scr_song_edge);   /* main.c: before st_scr_xport_block() */
#else
	(void)scr_song_edge;
#endif
#ifdef TG_SCR_NO_GOVERNOR
	const uint32_t scr_cap = ST_SCR_CAP_FREE;
	(void)scr_cap_gov;
#else
	const uint32_t scr_cap = scr_cap_gov;
#endif
#ifdef TG_SCR_MODEL_FN   /* the renderer's comparison models; no gate defines it */
	const bool scr_on = TG_SCR_MODEL_FN(&SCR, C.scr_cmd, normal_q16, scr_cap);
#else
	const bool scr_on = st_scr_xport_block(&SCR, C.scr_cmd, normal_q16, scr_cap);
#endif
	int cmd_dir = 1;

	if (scr_on) {
		const int32_t v = SCR.v_q16;

		rate_q16 = (uint32_t)((v < 0) ? -v : v);
		xdir = (v < 0) ? -1 : (v > 0) ? 1 : (int)XDIR;
		cmd_dir = (SCR.target_q16 < 0) ? -1 : (SCR.target_q16 > 0) ? 1 : 0;
	}
	const uint32_t seam_src = st_rs_src_for_out(ST_SEAM_FRAMES, rate_q16);
	uint32_t f = 0u;
	uint32_t pin_used = 0u;
	bool stalled = false;
	bool block_resident[NS];
	bool rendered = false;
	uint32_t k;

	for (k = 0; k < NS; k++) {
		block_resident[k] = true;
	}
	st_xport_wrap_abandon(&JUMP_PEND, JUMP_WRAP, C.loop_active, &SEAM);
	if (!scr_on && C.at_rest && rate_q16 == ST_RS_ONE && !rs_all_aligned()) {
		rs_drop();
	}

	/* ---- the reverse-request block ---- */
	if (C.reverse_req != 0u) {
		const uint32_t rk = C.reverse_req - 1u;

		C.reverse_req = 0u;
		if (rk < NS) {
			const bool turning_on = !S[rk].reverse;
			const uint32_t master = S[TRANSPORT].song_frame;
			uint32_t j;

			for (j = 0; j < NS; j++) {
				const bool want = turning_on && (j == rk);

				if (want || !S[j].reverse) {
					continue;
				}
				st_stream_set_reverse(&S[j], false);
				if (S[j].song_frame != master) {
					(void)st_stream_seek(&S[j], master);
					D.seeks++;
				}
				PV[j] = false;
				FRAC[j] = rejoin_frac_zero ? 0u : FRAC[TRANSPORT];
			}
			if (turning_on && !S[rk].reverse) {
				st_stream_set_reverse(&S[rk], true);
				PV[rk] = false;
				FRAC[rk] = 0u;
			}
			for (j = 0; j < NS; j++) {
				if (!S[j].reverse) {
					TRANSPORT = (uint8_t)j;
					break;
				}
			}
		}
	}

	/* ---- st77: the hand on ONE stem, once per block ---- */
	{
		uint32_t rev = 0u;
		bool v_on = C.loop_active;
		const uint32_t v_lo = v_on ? C.lp_lo : 0u;
		const uint32_t v_hi = v_on ? C.lp_hi : 0u;

		if (v_on && v_hi <= v_lo) {
			v_on = false;
		}
		for (k = 0; k < NS; k++) {
			if (S[k].reverse) {
				rev |= 1u << k;
			}
		}
		st_sscr_voice_block(&SSCR, C.sscr_cmd,
#ifdef TG_SSCR_UNDER_MASTER   /* mutation: a stem stays detached under a master scratch */
				    (S[TRANSPORT].state == ST_STREAM_PLAYING ||
				     S[TRANSPORT].state == ST_STREAM_UNDERRUN),
#else
				    !scr_on && (C.scr_cmd & ST_SCR_CMD_ON) == 0u &&
				    (S[TRANSPORT].state == ST_STREAM_PLAYING ||
				     S[TRANSPORT].state == ST_STREAM_UNDERRUN),
#endif
				    rev, S[TRANSPORT].song_frame, SONG_FRAMES, v_on, v_lo, v_hi,
				    MB, SONG_SECTORS);
	}

	/* ---- the direction of travel, once per block (st72) ---- */
#ifndef TG_SCR_NO_TURN
	if (xdir != (int)XDIR) {
		bool t_on = C.loop_active;
		uint32_t t_lo = t_on ? C.lp_lo : 0u;
		uint32_t t_hi = t_on ? C.lp_hi : 0u;

		if (t_on && t_hi <= t_lo) {
			t_on = false;
		}
		st_xport_turn(S, TRANSPORT, FRAC, PV, xdir, t_on, t_lo,
			      st_xport_loop_end(t_on, &S[TRANSPORT], t_lo, t_hi), &D);
		XDIR = (int8_t)xdir;
	}
#else
	XDIR = (int8_t)xdir;       /* mutation: the walk reverses, the cursor is not re-spelled */
#endif
	if (scr_on) {
		(void)st_xport_wrap_turned(&JUMP_PEND, JUMP_WRAP, JUMP_DIR, xdir, rate_q16 != 0u,
					   &SEAM);
		if (O.scr_blocks == 0u || !s_scr_was_on) {
			s_scr_engage_pos = S[TRANSPORT].song_frame;
		}
		O.scr_blocks++;
		O.scr_runway_last = scr_runway;
		if (SCR.governed) {
			O.scr_governed++;
		}
		if (SCR.struck) {
			O.scr_struck++;
		}
		if (SCR.v_q16 != 0) {
			const unsigned vi = (SCR.v_q16 < 0) ? 1u : 0u;

			O.scr_vblocks[vi]++;
			if (rate_q16 > O.scr_vpeak[vi]) {
				O.scr_vpeak[vi] = rate_q16;
			}
		}
	}
#ifdef TG_SCR_RELEASE_SEEKS
	/* mutation: letting go puts the tape back where the hand found it */
	if (!scr_on && s_scr_was_on) {
		for (k = 0; k < NS; k++) {
			if (st_xport_ordinary(&S[k])) {
				(void)st_stream_seek(&S[k], s_scr_engage_pos);
			}
		}
		rs_drop();
	}
#endif
	s_scr_was_on = scr_on;

	O.runs_this_block = 0u;
	while (f < BLK_FRAMES) {
		st_stream_t *const tr = &S[TRANSPORT];
		uint32_t needed[NS], fis[NS], run_k[NS], pin_idx[NS], stem_used[NS];
		bool from_pin[NS], resident[NS];
		bool res_set[NS], res_pol[NS];  /* st77: st_sscr_residency() */
		int8_t dirs[NS];
		const uint8_t *grp[NS];
		uint32_t run, out_n, sk, slack, bound_hi, bound_lo, run_rate;
		bool at_edge = false;
		uint32_t wraps0, pos0;
		bool lp_on = C.loop_active;
		uint32_t lp_lo = lp_on ? C.lp_lo : 0u;
		uint32_t lp_hi = lp_on ? C.lp_hi : 0u;

		if (lp_on && lp_hi <= lp_lo) {
			lp_on = false;
		}
#ifndef TG_NO_LOOP_ANCHOR
		/* st82: THE LOOP ANCHOR, as main.c has it */
		if (st_xport_lap_note(&LAP, lp_on, lp_lo, lp_hi)) {
			st_xport_resize_rev(S, lp_lo, lp_hi, FRAC, PV, &D);
		}
#endif
		if (C.exit_req) {
			C.exit_req = false;
			if (JUMP_PEND == JUMP_WRAP) {
				JUMP_PEND = 0u;
				st_seam_cancel(&SEAM);
			}
		}

		st_xport_converge(S, TRANSPORT, FRAC, &D);

		uint32_t lp_end = st_xport_loop_end(lp_on, tr, lp_lo, lp_hi);

#ifndef TG_NO_LOOP_ANCHOR
		if (st_xport_resize_arm(lp_on, LAP.entry_lap, &JUMP_PEND, JUMP_WRAP, &JUMP_TO,
					&SEAM_LO, &SEAM_HI, &SEAM, tr, lp_lo, lp_hi, lp_end,
					seam_src, FRAC[TRANSPORT], rate_q16, xdir, &JUMP_DIR, &D)) {
			PULL_PEND = true;
		}
#endif
		if (st_xport_wrap_arm(lp_on, &JUMP_PEND, JUMP_WRAP, &JUMP_TO, &SEAM_LO, &SEAM_HI,
				      &SEAM, tr, lp_lo, lp_end, seam_src, FRAC[TRANSPORT],
				      rate_q16, xdir, lp_hi, &JUMP_DIR)) {
			const uint32_t armed = st_seam_frames_to_jump(&SEAM);

			if (O.lap_valid && armed < O.arm_min) {
				O.arm_min = armed;
			}
		}

#ifndef TG_NO_LOOP_ANCHOR
		lp_end = st_xport_pending_end(JUMP_PEND, JUMP_DIR, tr, lp_hi, SEAM_HI, lp_end);
#endif
		if (JUMP_PEND == 0u) {
			PULL_PEND = false;      /* released, turned or abandoned */
		}
		slack = st_seam_frames_to_jump(&SEAM);
		if (st_xport_wrap_due(JUMP_PEND, &SEAM, tr, SEAM_LO, SEAM_HI, JUMP_DIR)) {
			uint32_t rev_before[NS];

			for (sk = 0; sk < NS; sk++) {
				rev_before[sk] = S[sk].song_frame;
			}
			rs_drop();
			wraps0 = D.wraps;
			{
				const uint32_t from = tr->song_frame;
				const unsigned w = PULL_PEND ? 1u : 0u;

				if (st_xport_wrap_jump(S, TRANSPORT, JUMP_TO, &SEAM, &D)) {
					const uint32_t to = tr->song_frame;

					O.jump_n[w]++;
					if (from < O.jump_from_lo[w]) O.jump_from_lo[w] = from;
					if (from > O.jump_from_hi[w]) O.jump_from_hi[w] = from;
					if (to < O.jump_to_lo[w]) O.jump_to_lo[w] = to;
					if (to > O.jump_to_hi[w]) O.jump_to_hi[w] = to;
				}
			}
			JUMP_PEND = 0u;
			lp_end = st_xport_loop_end(lp_on, tr, lp_lo, lp_hi);
			for (sk = 0; sk < NS; sk++) {
				if (S[sk].reverse && S[sk].song_frame != rev_before[sk]) {
					O.rev_seeked_by_wrap++;
				}
			}
			if (D.wraps != wraps0) {
				if (slack != UINT16_MAX && slack > O.jump_slack_max) {
					O.jump_slack_max = slack;
				}
				if (JUMP_DIR < 0) {
					D.back_wraps++;
				}
				if (PULL_PEND) {
					/* a resize brought the head back: whatever it
					 * had covered since the last wrap is not a lap */
					O.lap_valid = false;
				}
				if (O.lap_valid) {
					const uint32_t len = lp_hi - lp_lo;

					O.laps++;
					if (O.lap_src == len) {
						O.laps_exact++;
					} else if (O.lap_src < len) {
						if (len - O.lap_src > O.lap_short_max) {
							O.lap_short_max = len - (uint32_t)O.lap_src;
						}
					} else if (O.lap_src - len > O.lap_long_max) {
						O.lap_long_max = (uint32_t)O.lap_src - len;
					}
				}
				O.lap_src = 0u;
				O.lap_valid = true;
			}
			PULL_PEND = false;
		}

		for (sk = 0; sk < NS; sk++) {
			needed[sk] = st_stream_required_sector(&S[sk]);
			from_pin[sk] = false;
			pin_idx[sk] = 0u;
		}
		for (sk = 0; sk < NS; sk++) {
			if (st_sscr_lane_active(&SSCR, sk) ||
			    (!S[sk].reverse &&
			     st_sscr_lane_waiting(&SSCR, &MB[sk], sk, needed[sk], SONG_SECTORS))) {
				/* st77: under the hand -- its ring is the voice's --
				 * or let go and not yet back */
				resident[sk] = false;
				continue;
			}
			from_pin[sk] = pin_lookup(needed[sk], &pin_idx[sk]);
			if (from_pin[sk]) {
				pin_used |= (pin_idx[sk] >= PIN_DEPTH) ? 2u : 1u;
			}
			(void)st_xport_adopt(&S[sk], &MB[sk], needed[sk], from_pin[sk],
					     &PIN_ADOPTED[sk], &ACTIVE_SLOT[sk]);
			resident[sk] = (S[sk].ready_sector == needed[sk]) &&
				       (S[sk].state != ST_STREAM_START_OF_SONG);
			if (resident[sk]) {
				st_sscr_rejoined(&SSCR, sk);
			}
		}
		st_sscr_residency(&SSCR, S, resident, res_set, res_pol);
#ifdef TG_SSCR_WAITS_FOR_ABSENT   /* mutation: the group waits for the stem under the hand */
		memcpy(res_pol, resident, sizeof(res_pol));
#endif
		st_xport_settle(S, MB, res_set, from_pin, &D);

#ifdef TG_SCR_WANT_FOLLOWS_VELOCITY
		const int want_dir = xdir;
		(void)cmd_dir;
#else
		const int want_dir = st_xport_want_dir(tr, xdir, cmd_dir, REFILL);
#endif

		for (sk = 0; sk < NS; sk++) {
			uint32_t pin_end = 0u;

			if (from_pin[sk]) {
				const uint32_t r = (pin_idx[sk] >= PIN_DEPTH) ? 1u : 0u;

				if (PIN_BASE[r] >= 0 && PIN_COUNT[r] > 0) {
					pin_end = (uint32_t)PIN_BASE[r] + (uint32_t)PIN_COUNT[r];
				}
			}
			st_stem_mbox_set_requested_sector(
				&MB[sk],
				st_sscr_lane_active(&SSCR, sk)
				? SSCR.request      /* st77: where the HAND has the stem */
				: st_xport_want(&S[sk], needed[sk], resident[sk], from_pin[sk],
						       pin_end, SONG_SECTORS, REFILL, want_dir,
						       (lp_on && from_pin[sk] &&
							pin_idx[sk] < PIN_DEPTH)
						       ? st_xport_back_req(lp_hi, REFILL)
						       : ST_XPORT_NO_REQ));
		}

		if (st_xport_policy(&POL, S, TRANSPORT, res_pol, &D) == ST_XPORT_STALL) {
			st_seam_advance(&SEAM, BLK_FRAMES - f);
			stalled = (tr->state == ST_STREAM_PLAYING || tr->state == ST_STREAM_UNDERRUN);
			if (scr_on && stalled) {
				O.scr_stalled++;
			}
			break;
		}

		run = st_xport_bounds(S, TRANSPORT, resident, needed, lp_on, lp_lo, lp_end, xdir,
				      scr_on, &at_edge, fis, dirs, run_k);
		run_rate = at_edge ? 0u : rate_q16;
		if (at_edge) {
			O.edge_holds++;
		}
		run = st_xport_arm_clamp(run, lp_on, JUMP_PEND, tr, lp_lo, lp_end, seam_src,
					 xdir);
		if (run == 0u) {
			st_seam_advance(&SEAM, BLK_FRAMES - f);
			break;
		}
		{
			uint32_t frac_max = FRAC[0];

			for (sk = 1; sk < NS; sk++) {
				if (FRAC[sk] > frac_max) {
					frac_max = FRAC[sk];
				}
			}
			out_n = (run_rate == 0u) ? (BLK_FRAMES - f)
						 : st_rs_out_frames(run, frac_max, run_rate);
		}
		if (out_n > BLK_FRAMES - f) {
			out_n = BLK_FRAMES - f;
		}
		if (JUMP_PEND) {
			const uint32_t to_jump = st_seam_frames_to_jump(&SEAM);

			if (to_jump > 0u && out_n > to_jump) {
				out_n = to_jump;
			}
		}
		if (out_n == 0u) {
			st_seam_advance(&SEAM, BLK_FRAMES - f);
			break;
		}

		for (sk = 0; sk < NS; sk++) {
			if (!resident[sk]) {
				grp[sk] = SILENT;
				block_resident[sk] = false;
			} else if (from_pin[sk]) {
				grp[sk] = PINBUF[sk][pin_idx[sk]];
				if (PIN_TAG[pin_idx[sk]] != (int32_t)needed[sk]) {
					O.ring_violations++;
				}
			} else {
				grp[sk] = RING[sk][ACTIVE_SLOT[sk]];
				/* THE RING HANDOFF, CHECKED: the buffer this lane
				 * is about to decode must physically hold the group
				 * it needs -- not one mid-rewrite, not another. */
				if (RING_TAG[sk][ACTIVE_SLOT[sk]] != (int32_t)needed[sk]) {
					O.ring_violations++;
				}
			}
		}
		pos0 = tr->song_frame;
		bound_hi = (lp_on && pos0 >= lp_lo && pos0 < lp_end) ? lp_end : UINT32_MAX;
		/* st72: and travelling backward inside the window, nothing
		 * below loop_start may sound either */
		bound_lo = (lp_on && xdir < 0 && pos0 >= lp_lo && pos0 < lp_end) ? lp_lo : 0u;
		if (JUMP_PEND == JUMP_WRAP) {
			/* a wrap is on its way: nothing at or past the boundary
			 * it was armed for may sound, whatever the window says */
			bound_hi = SEAM_HI;
		}
		render_run(grp, fis, out_n, run_rate, run_k, stem_used, dirs, resident, needed,
			   s_was_silent, bound_hi, bound_lo);
		if (run_rate == 0u && stem_used[TRANSPORT] != 0u) {
			O.rest_moved++;
		}
		O.travel_q16 += (int64_t)xdir * (int64_t)run_rate * (int64_t)out_n;
		if (scr_on) {
			O.scr_travel[(xdir < 0) ? 1 : 0] += (int64_t)run_rate * (int64_t)out_n;
		}
		/* Above 1x a run that ends on a sector join can fall one whole
		 * source frame short of what its rate asked for (st_rs_cursor.h,
		 * the forced frame; since st57). This is the bound on how many. */
		if (run_rate > ST_RS_ONE) {
			O.fast_runs++;
		}
		for (sk = 0; sk < NS; sk++) {
			s_was_silent[sk] = !resident[sk];
		}
		rendered = true;
		f += out_n;
		O.runs_this_block++;

		{
			const uint32_t before = tr->song_frame;
			bool eof;

			st_sscr_commit_begin(&SSCR, S);
			eof = st_xport_commit(S, TRANSPORT, stem_used, res_pol, FRAC, PV, &D, xdir);
			st_sscr_commit_end(&SSCR, S);

			O.master_src += stem_used[TRANSPORT];
			O.lap_src += stem_used[TRANSPORT];
			(void)before;
			if (lp_on && lp_end > lp_lo) {
				if (st_xport_backstop(S, TRANSPORT, JUMP_PEND, lp_lo, lp_end, lp_hi,
						      FRAC, PV, &D)) {
					O.lap_src = 0u;
					O.lap_valid = false;
				}
			}
			if (eof && !lp_on) {
				if (scr_on) {
					O.eof_under_hand++;
				}
				end_of_song();
				st_seam_advance(&SEAM, BLK_FRAMES - f);
				break;
			}
		}
	}

	PIN_BUSY = pin_used;

	/* ---- per-block observations: the harness's OWN view of the invariant,
	 * taken from the raw state rather than from the transport's counters -- */
	O.blocks++;
	if (stalled) {
		O.stalled_blocks++;
	}
	if (O.runs_this_block > O.runs_max) {
		O.runs_max = O.runs_this_block;
	}
	if (scr_on && O.runs_this_block > O.scr_runs_max) {
		O.scr_runs_max = O.runs_this_block;
	}
	for (k = 0; k < NS; k++) {
		if (!st_xport_ordinary(&S[k]) || !st_xport_ordinary(&S[TRANSPORT])) {
			continue;
		}
		if (S[k].song_frame != S[TRANSPORT].song_frame) {
			const uint32_t a = S[k].song_frame, b = S[TRANSPORT].song_frame;
			const uint32_t sp = (a > b) ? (a - b) : (b - a);

			if (sp > O.block_spread_max) {
				O.block_spread_max = sp;
			}
		}
		if (FRAC[k] != FRAC[TRANSPORT]) {
			O.block_frac_bad++;
		}
	}
	for (k = 0; k < NS; k++) {
		/* a stem is "silent this block" if the tape moved and it did not sound */
		if (rendered && !block_resident[k] && S[k].state != ST_STREAM_START_OF_SONG) {
			if (++O.silent_blocks_now[k] > O.silent_blocks_max[k]) {
				O.silent_blocks_max[k] = O.silent_blocks_now[k];
			}
		} else if (rendered) {
			O.silent_blocks_now[k] = 0u;
		}
	}
}

static void step(uint32_t blocks)
{
	uint32_t i;

	for (i = 0; i < blocks; i++) {
		audio_block();
		streamer_run(ST.avail_us);
	}
}

/* ---------------------------------------------------------- the controls */

static uint32_t rate_for_half(int half)
{
	st_pitch_t p;

	st_pitch_reset(&p);
	p.half = (int8_t)half;
	return st_rs_rate_clamp(st_pitch_ratio_q16(&p));
}
static void set_rate(uint32_t r)
{
	C.rate_q16 = r;
	C.at_rest = (r == ST_RS_ONE);
}
static void loop_on(uint32_t lo, uint32_t hi)
{
	C.lp_lo = lo;
	C.lp_hi = hi;
	C.loop_active = true;
	PIN_WANT[0] = (int32_t)(lo / FPS);
	PIN_WANT[1] = (int32_t)(hi / FPS);
	O.lap_valid = false;
}
static void loop_off(void)
{
	C.loop_active = false;
	C.exit_req = true;
	PIN_WANT[0] = -1;
	PIN_WANT[1] = -1;
	O.lap_valid = false;
}
static uint32_t master(void)
{
	return S[TRANSPORT].song_frame;
}

/* The checks every scenario ends with. `healthy` = the storage model was
 * never made to fail, so nothing may have stalled past the first blocks. */
static void check_invariants(const char *what)
{
	CHECK(D.pos_repairs == 0u, "%s: an ordinary stem left the master's frame %u time(s), "
	      "max spread %u", what, (unsigned)D.pos_repairs, (unsigned)D.pos_spread_max);
	CHECK(D.frac_repairs == 0u, "%s: an ordinary stem left the master's fraction %u time(s)",
	      what, (unsigned)D.frac_repairs);
	CHECK(D.used_mismatch == 0u, "%s: ordinary lanes consumed different source counts %u "
	      "time(s)", what, (unsigned)D.used_mismatch);
	CHECK(O.block_spread_max == 0u, "%s: raw positional spread %u at a block boundary", what,
	      (unsigned)O.block_spread_max);
	CHECK(O.block_frac_bad == 0u, "%s: raw fractional mismatch at %u block boundaries", what,
	      (unsigned)O.block_frac_bad);
	CHECK(O.idx_bad == 0u, "%s: %u output frames where a forward lane's cursor was not the "
	      "master's", what, (unsigned)O.idx_bad);
	CHECK(O.sample_bad == 0u, "%s: %u rendered samples were not the tape at the cursor "
	      "(wrong stem, wrong frame, or a buffer being rewritten)", what,
	      (unsigned)O.sample_bad);
	CHECK(O.cross_bad == 0u, "%s: %u output frames where two audible forward stems carried "
	      "different source frames", what, (unsigned)O.cross_bad);
	CHECK(O.ring_violations == 0u, "%s: rendered %u run(s) from a ring buffer that did not "
	      "hold the needed group", what, (unsigned)O.ring_violations);
	CHECK(O.post_boundary == 0u, "%s: %u frames rendered at or past the loop end", what,
	      (unsigned)O.post_boundary);
	CHECK(O.rev_bad == 0u, "%s: %u rendered samples of a REVERSED stem were not the tape at "
	      "its cursor", what, (unsigned)O.rev_bad);
	CHECK(O.orphan_fade == 0u, "%s: %u output frames faded down with no wrap pending", what,
	      (unsigned)O.orphan_fade);
	CHECK(O.rev_seeked_by_wrap == 0u, "%s: the loop wrap moved a reversed stem %u time(s)",
	      what, (unsigned)O.rev_seeked_by_wrap);
	/* Every boundary in a block (sector end, arming frame, loop end, a
	 * reversed lane's own sector end) costs two runs off unity: the floored
	 * run up to it and the one forced frame across it. A handful is normal;
	 * the pathology this guards against is one frame per run, 256 a block. */
	CHECK(O.runs_max <= 16u, "%s: %u render runs in one block", what, (unsigned)O.runs_max);
	if (O.runs_max > g_runs_max_seen) {
		g_runs_max_seen = O.runs_max;
	}
}
static void check_all_audible(const char *what)
{
	uint32_t k;
	uint64_t before[NS];

	for (k = 0; k < NS; k++) {
		before[k] = O.audible[k];
	}
	step(40u);
	for (k = 0; k < NS; k++) {
		if (S[k].reverse || S[k].state == ST_STREAM_END_OF_SONG) {
			continue;
		}
		CHECK(O.audible[k] > before[k], "%s: stem %u is not sounding", what, (unsigned)k);
	}
}

/* --------------------------------------------------------------- the cases */

static void test_converge_repairs_and_counts(void)
{
	CASE("the invariant is enforced, and every enforcement is counted");
	machine_init(600000u);
	step(20u);
	CHECK(D.pos_repairs == 0u && D.frac_repairs == 0u, "repairs before any fault");
	(void)st_stream_seek(&S[2], master() + 37u);
	FRAC[3] = FRAC[TRANSPORT] + 123u;
	st_xport_converge(S, TRANSPORT, FRAC, &D);
	CHECK(S[2].song_frame == master(), "a displaced forward stem was not brought back");
	CHECK(FRAC[3] == FRAC[TRANSPORT], "a displaced fraction was not brought back");
	CHECK(D.pos_repairs == 1u && D.pos_spread_max == 37u, "position repair not counted "
	      "(%u, spread %u)", (unsigned)D.pos_repairs, (unsigned)D.pos_spread_max);
	CHECK(D.frac_repairs == 1u && D.frac_spread_max == 123u, "fraction repair not counted");
	st_stream_set_reverse(&S[1], true);
	(void)st_stream_seek(&S[1], 1000u);
	st_xport_converge(S, TRANSPORT, FRAC, &D);
	CHECK(S[1].song_frame == 1000u, "a REVERSED stem was dragged to the master");
}

static void test_ordinary_playback(void)
{
	CASE("initial and extended ordinary playback, to the end of the song");
	machine_init(600000u);
	step(2400u);
	check_invariants("unity");
	CHECK(O.stalled_blocks == 0u, "unity: %u stalled blocks on healthy storage",
	      (unsigned)O.stalled_blocks);
	CHECK(O.h_locked == 0u && O.h_indep == 0u, "unity playback left the unity path");
	CHECK(S[0].state == ST_STREAM_END_OF_SONG && S[3].state == ST_STREAM_END_OF_SONG,
	      "the song did not end for all four");
	CHECK(O.master_src == 600000u, "master consumed %llu of 600000 frames",
	      (unsigned long long)O.master_src);
	CHECK(O.audible[0] == O.audible[1] && O.audible[1] == O.audible[2] &&
	      O.audible[2] == O.audible[3] && O.audible[0] == 600000u,
	      "stems were not audible for the same frames");
	CHECK(ST.stale == 0u, "%u superseded reads in plain playback", (unsigned)ST.stale);
}

static void test_every_pitch(void)
{
	int half;

	CASE("every pitch step: one clock, shared lane, no stall");
	for (half = ST_PITCH_MIN_HALF; half <= ST_PITCH_MAX_HALF; half++) {
		const uint32_t r = rate_for_half(half);
		char what[32];
		uint64_t expect;

		machine_init(600000u);
		set_rate(r);
		step(1500u);
		snprintf(what, sizeof(what), "half=%d", half);
		check_invariants(what);
		CHECK(O.stalled_blocks == 0u, "%s: %u stalled blocks", what,
		      (unsigned)O.stalled_blocks);
		if (r != ST_RS_ONE) {
			CHECK(O.h_indep <= 1u, "%s: %u runs fell off the shared lane", what,
			      (unsigned)O.h_indep);
		}
		expect = ((uint64_t)O.out_frames * r) >> 16;
		/* the cursor's hard bound gives up a fraction of a frame at a
		 * sector join above 1x; the same fraction on every stem */
		CHECK(O.master_src + 2u + expect / FPS >= expect && O.master_src <= expect + 2u,
		      "%s: master consumed %llu, rate says %llu", what,
		      (unsigned long long)O.master_src, (unsigned long long)expect);
	}
}

static void test_pitch_changes_and_return(void)
{
	uint32_t i, seed = 12345u;

	CASE("repeated pitch changes across the range, glides, and the return to unity");
	machine_init(6000000u);
	for (i = 0; i < 400u; i++) {
		int half;

		seed = seed * 1664525u + 1013904223u;
		half = ST_PITCH_MIN_HALF +
		       (int)((seed >> 8) % (uint32_t)(ST_PITCH_MAX_HALF - ST_PITCH_MIN_HALF + 1));
		set_rate(rate_for_half(half));
		step(7u + (seed >> 20) % 23u);
	}
	/* an inertia-style glide: the rate moves every block, down to a
	 * crawl and back */
	for (i = 0; i < 300u; i++) {
		set_rate(ST_RS_ONE - i * 215u);
		C.at_rest = false;
		step(1u);
	}
	for (i = 300u; i > 0u; i--) {
		set_rate(ST_RS_ONE - i * 215u);
		C.at_rest = false;
		step(1u);
	}
	check_invariants("pitch changes");
	CHECK(O.stalled_blocks == 0u, "pitch changes: %u stalled blocks",
	      (unsigned)O.stalled_blocks);
	{
		const uint32_t unity_before = O.h_unity;

		set_rate(ST_RS_ONE);
		step(50u);
		CHECK(rs_all_aligned(), "back at unity the fractions are not all zero");
		CHECK(O.h_unity > unity_before + 40u, "the unity path did not resume");
	}
	check_invariants("after return to unity");
}

static void run_loop_case(int half, uint32_t start, uint32_t len, uint32_t engage_at,
			   bool pin, uint32_t laps_wanted)
{
	char what[96];
	uint32_t guard = 0u, seeks0;
	uint64_t stalled_lap1 = 0u;

	machine_init(900000u);
	ST.pin_enabled = pin;
	set_rate(rate_for_half(half));
	while (master() < engage_at && guard++ < 20000u) {
		step(1u);
	}
	seeks0 = D.seeks;
	loop_on(start, start + len);
	step(1u);
	snprintf(what, sizeof(what), "loop half=%d start=%u len=%u at=%u pin=%d", half,
		 (unsigned)start, (unsigned)len, (unsigned)engage_at, (int)pin);
	CHECK(D.seeks == seeks0 + 4u * D.wraps, "%s: engaging the loop seeked", what);
	guard = 0u;
	while (D.wraps + D.backstops < laps_wanted && guard++ < 400000u) {
		step(1u);
		if (D.wraps + D.backstops <= 1u) {
			stalled_lap1 = O.stalled_blocks;
		}
	}
	CHECK(D.wraps + D.backstops >= laps_wanted, "%s: only %u wraps", what,
	      (unsigned)(D.wraps + D.backstops));
	check_invariants(what);
	CHECK(D.backstops == 0u, "%s: %u wraps went un-seamed through the backstop", what,
	      (unsigned)D.backstops);
	CHECK(D.seeks - seeks0 == 4u * D.wraps, "%s: %u seeks for %u wraps (want 4 each: one "
	      "per stem, once)", what, (unsigned)(D.seeks - seeks0), (unsigned)D.wraps);
	CHECK(O.laps > 0u && O.laps_exact == O.laps, "%s: %u of %u laps were not exactly %u "
	      "source frames (short by up to %u, long by up to %u)", what,
	      (unsigned)(O.laps - O.laps_exact), (unsigned)O.laps, (unsigned)len,
	      (unsigned)O.lap_short_max, (unsigned)O.lap_long_max);
	if (len > 2u * ST_SEAM_FRAMES + 64u) {
		CHECK(O.arm_min >= ST_SEAM_FRAMES - 3u, "%s: a fade was armed with only %u "
		      "frames to run", what, (unsigned)O.arm_min);
	}
	CHECK(O.jump_slack_max <= 1u, "%s: a jump was taken with %u fade frames still to run",
	      what, (unsigned)O.jump_slack_max);
	CHECK(master() >= start && master() < start + len, "%s: master at %u is outside the "
	      "loop", what, (unsigned)master());
	if (pin) {
		/* The first lap may wait on the pin itself being loaded (this
		 * model requests it at the instant of engaging; the firmware
		 * asks a full hold earlier). Every LATER lap must be free. */
		const uint32_t later = (uint32_t)(O.stalled_blocks - stalled_lap1);

		if (later > g_lap_stall_worst) {
			g_lap_stall_worst = later;
			g_lap_stall_laps = D.wraps;
			g_lap_stall_half = half;
		}
		/* WHAT THIS BOUND IS AND IS NOT. Where the pinned stretch hands
		 * back to the ring, the ring must have its first sector ready;
		 * whether it does is a race between the tape and the storage,
		 * and this model's storage (a flat 5.07 ms per read whatever its
		 * length, 80% of each block) is not the device's. The TRANSPORT
		 * claim is that a late sector there is a short COHERENT stall
		 * that moves nothing -- checked by every invariant above. This
		 * line only fails if the handoff costs more than two blocks a
		 * lap, which no storage timing excuses. */
		CHECK(later <= 2u * D.wraps, "%s: %u stalled blocks after the first lap over %u "
		      "laps, loop pinned", what, (unsigned)later, (unsigned)D.wraps);
	}
	/* RELEASE: no seek, no jump back, the tape simply carries on. */
	{
		const uint32_t s0 = D.seeks, w0 = D.wraps + D.backstops;
		const uint32_t p0 = master();
		const uint64_t src0 = O.master_src;

		loop_off();
		step(60u);
		CHECK(D.seeks == s0, "%s: releasing the loop seeked", what);
		CHECK(D.wraps + D.backstops == w0, "%s: wrapped after release", what);
		CHECK(master() == p0 + (uint32_t)(O.master_src - src0), "%s: release displaced "
		      "the playhead", what);
		check_invariants(what);
		check_all_audible(what);
	}
}

static void test_loops_at_every_rate(void)
{
	static const int halves[] = { -24, -13, -5, -1, 0, 1, 3, 4, 5 };
	static const uint32_t lens[] = { 700u, 2400u, 6000u, 24000u, 96000u };
	static const uint32_t starts[] = { 51000u, 51017u, 76500u, 102255u };
	uint32_t h, l, s;

	CASE("loops: every rate x short and long x aligned and unaligned starts, pinned");
	for (h = 0; h < sizeof(halves) / sizeof(halves[0]); h++) {
		for (l = 0; l < sizeof(lens) / sizeof(lens[0]); l++) {
			for (s = 0; s < sizeof(starts) / sizeof(starts[0]); s++) {
				run_loop_case(halves[h], starts[s], lens[l], starts[s] + 300u,
					      true, lens[l] > 20000u ? 4u : 12u);
			}
		}
	}
	printf("    pinned loops: worst post-first-lap stall %u blocks over %u laps (half=%d) -- "
	       "storage-model dependent\n", (unsigned)g_lap_stall_worst,
	       (unsigned)g_lap_stall_laps, g_lap_stall_half);
	CASE("loops: engaged late (already past the loop end), and with no pin at all");
	for (h = 0; h < sizeof(halves) / sizeof(halves[0]); h++) {
		run_loop_case(halves[h], 51017u, 2400u, 51017u + 9000u, true, 10u);
		run_loop_case(halves[h], 51017u, 6000u, 51017u + 300u, false, 10u);
		run_loop_case(halves[h], 76500u, 24000u, 76500u + 300u, false, 4u);
	}
}

/* THE BOUNDARY IS THE AUTHORITY. The seam's countdown is an estimate made at
 * the rate of the block it was armed in. Let the rate climb while fades are
 * running and the transport reaches the loop end before the countdown does;
 * it must wrap THERE, not sit on the boundary and then play past it. */
static void test_loop_under_a_rising_rate(void)
{
	uint32_t pass, i;

	CASE("a loop while the rate glides: the boundary, not the countdown, ends the lap");
	for (pass = 0; pass < 2u; pass++) {
		machine_init(900000u);
		set_rate(ST_RS_ONE / 2u);
		step(200u);
		loop_on(master() + 800u, master() + 800u + (pass ? 1111u : 700u));
		for (i = 0; i < 6000u; i++) {
			/* a triangle between 0.5x and 1.15x at 3% of unity per
			 * block -- as steep as an inertia brake or start gets */
			const uint32_t ph = i % 44u;
			const uint32_t up = (ph < 22u) ? ph : 44u - ph;

			set_rate(ST_RS_ONE / 2u + up * 1966u);
			C.at_rest = false;
			step(1u);
		}
		check_invariants("gliding loop");
		CHECK(D.wraps > 200u, "gliding loop: only %u wraps", (unsigned)D.wraps);
		CHECK(O.lap_long_max == 0u, "gliding loop: a lap ran %u source frames past its "
		      "length", (unsigned)O.lap_long_max);
		/* A FALLING rate is the other side of the same estimate: the
		 * countdown bottoms out a few frames before the boundary and
		 * the jump is taken there, at zero gain. Bounded by the rate
		 * step across one fade: 3% of 128 frames. */
		CHECK(O.lap_short_max <= 5u, "gliding loop: a lap was cut %u frames short",
		      (unsigned)O.lap_short_max);
		CHECK(D.backstops == 0u, "gliding loop: %u un-seamed wraps",
		      (unsigned)D.backstops);
	}
}

static void test_loop_resize(void)
{
	static const int halves[] = { -7, 0, 3, 5 };
	uint32_t h, i;

	CASE("repeated loop resizing at pitch, then release");
	for (h = 0; h < sizeof(halves) / sizeof(halves[0]); h++) {
		const uint32_t lo = 61200u;
		uint32_t len = 24000u, seeks0, wraps0;
		char what[48];

		machine_init(900000u);
		set_rate(rate_for_half(halves[h]));
		step(260u);
		loop_on(lo, lo + len);
		for (i = 0; i < 40u; i++) {
			step(90u + i * 7u);
			seeks0 = D.seeks;
			wraps0 = D.wraps + D.backstops;
			len = (i & 1u) ? len * 2u : len / 2u;
			if (len < 1500u) {
				len = 12000u;
			}
			loop_on(lo, lo + len);
			step(1u);
			if (D.wraps + D.backstops == wraps0) {
				CHECK(D.seeks == seeks0, "resize seeked without wrapping");
			}
		}
		snprintf(what, sizeof(what), "resize half=%d", halves[h]);
		check_invariants(what);
		loop_off();
		step(100u);
		check_invariants(what);
		check_all_audible(what);
	}
}

static void test_reverse(void)
{
	static const int halves[] = { -7, 0, 3, 5 };
	uint32_t h;

	CASE("reverse: independent, parks at the start, rejoins the master, inside loops too");
	for (h = 0; h < sizeof(halves) / sizeof(halves[0]); h++) {
		char what[48];
		uint32_t p_rev, guard;

		snprintf(what, sizeof(what), "reverse half=%d", halves[h]);
		machine_init(900000u);
		set_rate(rate_for_half(halves[h]));
		step(300u);

		/* engage on stem 2: it runs backwards, the others stay one tape */
		C.reverse_req = 3u;
		step(1u);
		p_rev = S[2].song_frame;
		step(120u);
		CHECK(S[2].reverse && S[2].song_frame < p_rev, "%s: stem 2 did not run backwards",
		      what);
		CHECK(S[0].song_frame == S[1].song_frame && S[1].song_frame == S[3].song_frame,
		      "%s: the forward stems separated", what);
		check_invariants(what);

		/* switch to stem 0 (the master!): 2 rejoins first, then 0 reverses */
		C.reverse_req = 1u;
		step(1u);
		CHECK(!S[2].reverse && S[0].reverse, "%s: switch did not take", what);
		CHECK(TRANSPORT == 1u, "%s: the master did not move to the lowest forward stem",
		      what);
		CHECK(S[2].song_frame == master(), "%s: the outgoing stem rejoined %u, master %u",
		      what, (unsigned)S[2].song_frame, (unsigned)master());
		step(80u);
		check_invariants(what);

		/* release */
		C.reverse_req = 1u;
		step(1u);
		CHECK(!S[0].reverse && TRANSPORT == 0u, "%s: release did not take", what);
		CHECK(S[0].song_frame == S[1].song_frame, "%s: the released stem is at %u, master "
		      "%u", what, (unsigned)S[0].song_frame, (unsigned)S[1].song_frame);
		{
			const uint32_t indep0 = O.h_indep;

			step(200u);
			CHECK(O.h_indep - indep0 <= 2u, "%s: the shared lane did not re-engage "
			      "after the release (%u per-lane runs in 200 blocks)", what,
			      (unsigned)(O.h_indep - indep0));
		}
		check_invariants(what);
		check_all_audible(what);

		/* inside a pitched loop */
		loop_on(master() + 2000u, master() + 2000u + 12000u);
		guard = 0u;
		while (D.wraps < 2u && guard++ < 20000u) {
			step(1u);
		}
		C.reverse_req = 2u;
		guard = 0u;
		while (D.rev_wraps < 2u && guard++ < 40000u) {
			step(1u);
		}
		CHECK(D.rev_wraps >= 2u, "%s: the reversed stem never wrapped inside the loop",
		      what);
		CHECK(S[1].song_frame >= C.lp_lo && S[1].song_frame < C.lp_hi,
		      "%s: reversed stem at %u left the loop", what, (unsigned)S[1].song_frame);
		check_invariants(what);
		C.reverse_req = 2u;
		step(1u);
		CHECK(S[1].song_frame == master() && master() >= C.lp_lo && master() < C.lp_hi,
		      "%s: release inside the loop did not rejoin the loop master", what);
		step(300u);
		check_invariants(what);
		check_all_audible(what);
		loop_off();

		/* run a reversed stem off the front of the song: parked, silent, safe */
		machine_init(900000u);
		set_rate(rate_for_half(halves[h]));
		step(40u);
		C.reverse_req = 4u;
		step(400u);
		CHECK(S[3].state == ST_STREAM_START_OF_SONG && S[3].song_frame == 0u,
		      "%s: reversed stem did not park at the start", what);
		CHECK(O.runs_max <= 16u, "%s: a parked head pinned the run length (%u runs)", what,
		      (unsigned)O.runs_max);
		C.reverse_req = 4u;
		step(60u);
		CHECK(!S[3].reverse && S[3].song_frame == master(), "%s: parked stem did not "
		      "rejoin the master", what);
		check_invariants(what);
		check_all_audible(what);
	}
}

/* ROOT CAUSE D, CONSTRUCTED. One stem seeks ALONE to a sector that maps to
 * the very slot it still holds, while the other three stay resident. With a
 * release only when all four miss, the producer may never fill that slot. */
static void test_lone_seek_onto_held_slot(void)
{
	uint32_t delta;

	CASE("a stem that seeks alone onto the slot it still holds is refilled");
	for (delta = SLOTS; delta <= 4u * SLOTS; delta += SLOTS) {
		uint32_t guard = 0u;
		char what[48];

		machine_init(900000u);
		step(200u);
		/* reverse stem 1 for exactly `delta`/2 sectors of travel each way,
		 * so the master is `delta` sectors ahead of it at release */
		C.reverse_req = 2u;
		step(1u);
		while (st_stream_required_sector(&S[0]) - st_stream_required_sector(&S[1]) <
		       delta && guard++ < 4000u) {
			step(1u);
		}
		while ((st_stream_required_sector(&S[0]) - st_stream_required_sector(&S[1])) %
		       SLOTS != 0u && guard++ < 4000u) {
			step(1u);
		}
		C.reverse_req = 2u;
		step(60u);
		snprintf(what, sizeof(what), "lone seek delta=%u", (unsigned)delta);
		CHECK(O.silent_blocks_now[1] == 0u && POL.stall_blocks == 0u && !POL.degraded,
		      "%s: stem 1 was never refilled (stall %u, degraded %d)", what,
		      (unsigned)POL.stall_blocks, (int)POL.degraded);
		CHECK(D.stall_max <= ST_XPORT_STALL_PATIENCE_BLOCKS, "%s: stalled %u blocks", what,
		      (unsigned)D.stall_max);
		check_invariants(what);
		check_all_audible(what);
	}
}

static void test_asymmetric_starvation(void)
{
	uint32_t k;

	CASE("one stem late for a moment: a short coherent stall, everyone re-enters together");
	for (k = 0; k < NS; k++) {
		char what[48];

		machine_init(900000u);
		set_rate(rate_for_half(4));
		step(300u);
		/* two worst-case reads back to back on this stem: late, well
		 * inside patience */
		ST.read_us[k] = ST_LAT_READ_WORST_US;
		step(12u);
		ST.read_us[k] = ST_LAT_READ_TYP_US;
		step(400u);
		snprintf(what, sizeof(what), "late stem %u", (unsigned)k);
		check_invariants(what);
		CHECK(D.degraded_runs == 0u, "%s: a transient miss went degraded (%u runs) "
		      "instead of a coherent stall", what, (unsigned)D.degraded_runs);
		CHECK(D.stall_max <= ST_XPORT_STALL_PATIENCE_BLOCKS, "%s: stalled %u blocks", what,
		      (unsigned)D.stall_max);
		check_all_audible(what);
	}

	CASE("one stem's storage dead for 600 ms: the other three play on, it returns in place");
	for (k = 0; k < NS; k++) {
		char what[48];
		uint64_t aud_other0, aud_k0;
		uint32_t indep0;
		const uint32_t other = (k + 1u) & 3u;

		machine_init(900000u);
		set_rate(rate_for_half(3));
		step(300u);
		ST.blackout_us[k] = 600000;
		step(30u);                 /* let the ring drain and patience run out */
		aud_other0 = O.audible[other];
		aud_k0 = O.audible[k];
		indep0 = O.h_indep;
		step(60u);
		snprintf(what, sizeof(what), "dead stem %u", (unsigned)k);
		CHECK(O.audible[other] > aud_other0 + 10000u, "%s: the healthy stems did not keep "
		      "playing (+%llu frames)", what,
		      (unsigned long long)(O.audible[other] - aud_other0));
		CHECK(O.audible[k] == aud_k0, "%s: the dead stem sounded", what);
		CHECK(D.stall_max <= ST_XPORT_STALL_PATIENCE_BLOCKS, "%s: the mix was held %u "
		      "blocks (patience is %u)", what, (unsigned)D.stall_max,
		      (unsigned)ST_XPORT_STALL_PATIENCE_BLOCKS);
		CHECK(O.h_indep - indep0 <= 2u, "%s: a silent stem knocked the others off the "
		      "shared lane (%u per-lane runs in 60 blocks)", what,
		      (unsigned)(O.h_indep - indep0));
		step(200u);                /* storage comes back */
		check_invariants(what);
		check_all_audible(what);
		CHECK(O.silent_blocks_now[k] == 0u, "%s: still silent after recovery", what);
		CHECK(S[k].song_frame == master(), "%s: recovered stem is not at the master", what);
	}

	CASE("every stem starved at once: a stall that moves nothing, then a clean restart");
	{
		uint32_t p0;
		uint64_t src0;

		machine_init(900000u);
		set_rate(rate_for_half(5));
		step(300u);
		for (k = 0; k < NS; k++) {
			ST.blackout_us[k] = 200000;
		}
		step(20u);
		p0 = master();
		src0 = O.master_src;
		step(10u);
		CHECK(master() == p0 && O.master_src == src0, "a total stall moved the tape");
		for (k = 0; k < NS; k++) {
			CHECK(S[k].song_frame == p0, "stem %u moved during a total stall",
			      (unsigned)k);
		}
		step(300u);
		check_invariants("total starvation");
		check_all_audible("total starvation");
	}
}

/* ------------------------------------------------------- st68: pitch x reverse */

/* THE GROUPED CURSOR IS THE PER-LANE WALK, bit for bit -- the production
 * helpers against each other, on constructed specs: three forward lanes that
 * are provably one cursor and one reversed lane, and specs where one forward
 * lane differs in exactly one of the five conditions (which the predicate must
 * then leave out of the group). */
typedef struct {
	uint32_t fig[NS], avail[NS], frac[NS];
	int8_t   dirs[NS];
	bool     pv[NS];
	uint32_t rate, n;
} cspec_t;

typedef struct {
	uint32_t hash, frac_io[NS], used[NS];
	int32_t  pl[NS], pr[NS];
} cres_t;

static uint8_t CG[NS][ST_PL_GROUP_BYTES];

static void cursor_walk(const cspec_t *c, bool grouped, cres_t *out, uint32_t *mask_out)
{
	const uint8_t *grp[NS];
	uint32_t frac[NS], cur[NS], idx[NS], sp, k, lead = 0u, mask = 0u;
	bool pv[NS];
	st11_audio_frame_t prev;

	memset(out, 0, sizeof(*out));
	out->hash = 2166136261u;
	for (sp = 0; sp < NS; sp++) {
		grp[sp] = CG[sp];
		frac[sp] = c->frac[sp];
		cur[sp] = 0u;
		pv[sp] = c->pv[sp];
		prev.stem_l[sp] = 30001;
		prev.stem_r[sp] = -30001;
	}
	if (grouped) {
		mask = st_rs_cursor_group(c->fig, c->dirs, c->avail, frac, pv, &lead);
	}
	*mask_out = mask;
	for (k = 0; k < c->n; k++) {
		st11_audio_frame_t nxt, fr;

		if (mask) {
			st_rs_cursor_index_g(c->fig, c->dirs, c->avail, cur, idx, mask, lead);
		} else {
			st_rs_cursor_index(c->fig, c->dirs, c->avail, cur, idx, false);
		}
		if (mask) {
			st_rs_cursor_fetch_g(grp, idx, &nxt);
		} else {
			st_rs_cursor_fetch(grp, idx, &nxt, false);
		}
		st_rs_cursor_prime(&nxt, &prev, pv, false);
		for (sp = 0; sp < NS; sp++) {
			fr.stem_l[sp] = prev.stem_l[sp] +
				(int32_t)(((int64_t)(nxt.stem_l[sp] - prev.stem_l[sp]) *
					    (int32_t)frac[sp]) >> 16);
			fr.stem_r[sp] = prev.stem_r[sp] +
				(int32_t)(((int64_t)(nxt.stem_r[sp] - prev.stem_r[sp]) *
					    (int32_t)frac[sp]) >> 16);
			out->hash = (out->hash ^ (uint32_t)fr.stem_l[sp]) * 16777619u;
			out->hash = (out->hash ^ (uint32_t)fr.stem_r[sp]) * 16777619u;
			out->hash = (out->hash ^ cur[sp]) * 16777619u;
		}
		if (mask) {
			st_rs_cursor_advance_g(grp, c->fig, c->dirs, c->avail, idx, &nxt, c->rate,
					       frac, cur, &prev, mask, lead);
		} else {
			st_rs_cursor_advance(grp, c->fig, c->dirs, c->avail, idx, &nxt, c->rate,
					     frac, cur, &prev, false);
		}
	}
	if (mask) {
		st_rs_cursor_finish_g(frac, cur, c->avail, out->frac_io, out->used, mask, lead);
	} else {
		st_rs_cursor_finish(frac, cur, c->avail, out->frac_io, out->used, false);
	}
	for (sp = 0; sp < NS; sp++) {
		out->pl[sp] = prev.stem_l[sp];
		out->pr[sp] = prev.stem_r[sp];
	}
}

static void test_grouped_cursor_is_per_lane(void)
{
	uint32_t seed = 0x5eed68u, i, sp, grouped = 0u, refused = 0u, bad = 0u, left_out = 0u;

	CASE("grouped cursor: bit-identical to walking each lane on its own (production helpers)");
	for (sp = 0; sp < NS; sp++) {
		uint32_t f;

		for (f = 0; f < FPS; f++) {
			const uint32_t w = ((uint32_t)(uint16_t)(int16_t)((f * 331u + sp * 977u) %
									    60000u - 30000)) |
					   ((uint32_t)(uint16_t)(int16_t)((f * 811u + sp * 59u) %
									    60000u - 30000) << 16);
			memcpy(CG[sp] + st_pl_frame_off(f), &w, sizeof(w));
		}
	}
	for (i = 0; i < 60000u; i++) {
		cspec_t c;
		cres_t a, b;
		uint32_t ma, mb, rev, fig, avail, frac, lane_off, what;
		int half;

		seed = seed * 1664525u + 1013904223u;
		half = ST_PITCH_MIN_HALF + (int)((seed >> 8) % (uint32_t)(ST_PITCH_MAX_HALF -
								      ST_PITCH_MIN_HALF + 1));
		c.rate = (seed & 0x80000000u) ? rate_for_half(half) : ST_RS_ONE;
		fig = (seed >> 3) % FPS;
		seed = seed * 1664525u + 1013904223u;
		avail = 1u + (seed >> 7) % (FPS - fig);
		frac = (seed & 1u) ? 0u : (seed >> 11) & 0xFFFFu;
		rev = (seed >> 20) % (NS + 1u);             /* NS = none reversed */
		for (sp = 0; sp < NS; sp++) {
			c.fig[sp] = fig;
			c.avail[sp] = avail;
			c.frac[sp] = frac;
			c.dirs[sp] = 1;
			c.pv[sp] = (seed >> 25) & 1u;
		}
		if (rev < NS) {
			c.dirs[rev] = -1;
			c.fig[rev] = (seed >> 9) % FPS;
			c.avail[rev] = c.fig[rev] + 1u;
			c.frac[rev] = (seed >> 13) & 0xFFFFu;
			c.pv[rev] = (seed >> 26) & 1u;
		}
		/* one in three: make one forward lane differ in exactly one
		 * of the five conditions */
		seed = seed * 1664525u + 1013904223u;
		if ((seed >> 4) % 3u == 0u) {
			lane_off = (seed >> 6) % NS;
			if (lane_off == rev) {
				lane_off = (lane_off + 1u) % NS;
			}
			what = (seed >> 10) % 4u;
			if (what == 0u) {
				c.fig[lane_off] = (c.fig[lane_off] + 1u) % FPS;
				if (c.avail[lane_off] > FPS - c.fig[lane_off]) {
					c.avail[lane_off] = FPS - c.fig[lane_off];
				}
			} else if (what == 1u) {
				c.avail[lane_off] = (c.avail[lane_off] > 1u) ? c.avail[lane_off] - 1u : 2u;
				if (c.avail[lane_off] > FPS - c.fig[lane_off]) {
					c.avail[lane_off] = 1u;
				}
			} else if (what == 2u) {
				c.frac[lane_off] = (c.frac[lane_off] + 1u) & 0xFFFFu;
			} else {
				c.pv[lane_off] = !c.pv[lane_off];
			}
		}
		/* one in eight: every forward lane on its own fraction, so no
		 * two lanes are one cursor and the predicate must refuse */
		if ((seed >> 27) % 8u == 0u) {
			for (sp = 0; sp < NS; sp++) {
				c.frac[sp] = (c.frac[sp] + sp * 977u) & 0xFFFFu;
			}
		}
		c.n = 1u + (seed >> 18) % 256u;
		cursor_walk(&c, true, &a, &ma);
		cursor_walk(&c, false, &b, &mb);
		if (ma != 0u) {
			grouped++;
			for (sp = 0; sp < NS; sp++) {
				if (c.dirs[sp] > 0 && !(ma & (1u << sp))) {
					left_out++;
					break;
				}
			}
		} else {
			refused++;
		}
		if (a.hash != b.hash || memcmp(a.frac_io, b.frac_io, sizeof(a.frac_io)) != 0 ||
		    memcmp(a.used, b.used, sizeof(a.used)) != 0 ||
		    memcmp(a.pl, b.pl, sizeof(a.pl)) != 0 || memcmp(a.pr, b.pr, sizeof(a.pr)) != 0) {
			if (bad++ < 3u) {
				printf("    spec %u: grouped (mask %x) != per-lane\n", (unsigned)i,
				       (unsigned)ma);
			}
		}
	}
	CHECK(bad == 0u, "%u of 60000 specs: the grouped walk differed from the per-lane walk",
	      (unsigned)bad);
	CHECK(grouped > 20000u && refused > 3000u && left_out > 10000u, "the sweep did not "
	      "exercise every side (%u grouped, %u with a forward lane left out, %u refused)",
	      (unsigned)grouped, (unsigned)left_out, (unsigned)refused);
	printf("    %u grouped (%u leaving a forward lane out), %u refused, 0 differences\n",
	       (unsigned)grouped, (unsigned)left_out, (unsigned)refused);
}

static void test_pitched_reverse(void)
{
	static const int halves[] = { -24, -12, -5, -1, 0, 1, 3, 5 };
	uint32_t h, k;

	CASE("pitched reverse: every stem, the whole range -- samples, sync, cursor sharing, reads");
	for (h = 0; h < sizeof(halves) / sizeof(halves[0]); h++) {
		for (k = 0; k < NS; k++) {
			char what[48];
			uint32_t p0, p1, rd0, g0, i0, sectors, rev_reads;

			snprintf(what, sizeof(what), "rev stem %u half=%d", (unsigned)k, halves[h]);
			machine_init(3000000u);
			set_rate(rate_for_half(halves[h]));
			step(300u);
			C.reverse_req = k + 1u;
			step(2u);
			p0 = S[k].song_frame;
			rd0 = ST.reads_stem[k];
			g0 = O.h_group;
			i0 = O.h_indep;
			step(600u);
			p1 = S[k].song_frame;
			CHECK(S[k].reverse && p1 < p0, "%s: did not run backwards", what);
			check_invariants(what);
			CHECK(O.rev_checked > 10000u, "%s: the reversed lane was barely rendered (%u)",
			      what, (unsigned)O.rev_checked);
			/* THE FORWARD STEMS STAY ONE CURSOR */
			CHECK(O.h_indep - i0 <= 2u, "%s: %u runs walked all four lanes on their own "
			      "(want the forward group shared)", what, (unsigned)(O.h_indep - i0));
			CHECK(O.h_group - g0 > 100u, "%s: the grouped path was not used (%u runs)", what,
			      (unsigned)(O.h_group - g0));
			/* AND THE REVERSED STEM READS WHOLE BATCHES */
			sectors = (p0 - p1) / FPS + 1u;
			rev_reads = ST.reads_stem[k] - rd0;
			CHECK(rev_reads <= sectors / REFILL + 3u, "%s: %u reads for %u sectors walked "
			      "back (want about one per %u)", what, (unsigned)rev_reads,
			      (unsigned)sectors, (unsigned)REFILL);
			CHECK(O.stalled_blocks <= 3u, "%s: %llu stalled blocks", what,
			      (unsigned long long)O.stalled_blocks);
			/* release: integer AND fraction back on the master */
			C.reverse_req = k + 1u;
			step(1u);
			CHECK(!S[k].reverse && S[k].song_frame == S[TRANSPORT].song_frame &&
			      FRAC[k] == FRAC[TRANSPORT], "%s: release did not rejoin frame and "
			      "fraction", what);
			step(100u);
			check_invariants(what);
			check_all_audible(what);
		}
	}

	CASE("pitched reverse inside short and long loops, switching, and a starved lane");
	for (h = 0; h < sizeof(halves) / sizeof(halves[0]); h++) {
		static const uint32_t lens[] = { 1800u, 9000u, 60000u };
		uint32_t l;

		for (l = 0; l < 3u; l++) {
			char what[64];
			uint32_t guard = 0u;

			snprintf(what, sizeof(what), "loop len %u half=%d", (unsigned)lens[l],
				 halves[h]);
			machine_init(3000000u);
			set_rate(rate_for_half(halves[h]));
			step(200u);
			loop_on(master() + 1000u, master() + 1000u + lens[l]);
			while (D.wraps < 2u && guard++ < 30000u) {
				step(1u);
			}
			C.reverse_req = 2u;                   /* bass reversed */
			step(150u);
			C.reverse_req = 4u;                   /* switch to instrument */
			step(150u);
			CHECK(!S[1].reverse && S[3].reverse, "%s: switch did not take", what);
			CHECK(S[1].song_frame == master(), "%s: outgoing stem not on the master",
			      what);
			ST.blackout_us[3] = 60000;            /* the reversed lane starves */
			step(80u);
			ST.blackout_us[0] = 60000;            /* then the master does */
			step(120u);
			CHECK(S[3].song_frame >= C.lp_lo && S[3].song_frame < C.lp_hi,
			      "%s: reversed lane left the loop", what);
			check_invariants(what);
			C.reverse_req = 4u;
			step(1u);
			CHECK(S[3].song_frame == master() && FRAC[3] == FRAC[TRANSPORT],
			      "%s: release inside the loop did not rejoin frame and fraction", what);
			step(200u);
			check_invariants(what);
			check_all_audible(what);
			loop_off();
			step(100u);
			CHECK(SEAM.phase == ST_SEAM_IDLE, "%s: the seam had not recovered after "
			      "release", what);
		}
	}
}

/* A RELEASE INSIDE THE LAST FADE OF A LAP. The wrap is armed and the gain is
 * on its way down; the loop goes away. The fade must turn round, not finish. */
static void test_release_during_armed_fade(void)
{
	static const int halves[] = { -12, 0, 5 };
	uint32_t h, off;

	CASE("loop released while the wrap fade is running: the gain comes back, it does not dip");
	for (h = 0; h < 3u; h++) {
		for (off = 0; off < 6u; off++) {
			uint32_t guard = 0u, i;
			char what[48];

			snprintf(what, sizeof(what), "armed release half=%d off=%u", halves[h],
				 (unsigned)off);
			machine_init(900000u);
			set_rate(rate_for_half(halves[h]));
			step(200u);
			loop_on(master() + 900u, master() + 900u + 4000u + off * 37u);
			while (JUMP_PEND == 0u && guard++ < 4000u) {
				step(1u);
			}
			CHECK(JUMP_PEND != 0u, "%s: never armed", what);
			loop_off();
			for (i = 0; i < 4u; i++) {
				step(1u);
			}
			check_invariants(what);
			CHECK(SEAM.phase == ST_SEAM_IDLE && st_seam_gain(&SEAM) == ST_SEAM_GAIN_UNITY,
			      "%s: gain not back to unity", what);
		}
	}
}

/* ROOT CAUSE G, CONSTRUCTED: a head turns round and re-enters the sector
 * behind it while the producer is rewriting that very slot. */
static void test_reentry_during_refill(void)
{
	uint32_t off;

	CASE("re-entering a sector whose slot is being refilled never decodes that buffer");
	for (off = 1u; off < 200u; off += 13u) {
		uint32_t guard = 0u;

		machine_init(900000u);
		ST.read_us[2] = 3u * ST_LAT_READ_WORST_US;     /* long reads: a wide window */
		step(300u);
		while ((master() % FPS) > off + 256u && guard++ < 50u) {
			step(1u);
		}
		while ((master() % FPS) < off && guard++ < 50u) {
			step(1u);
		}
		C.reverse_req = 3u;
		step(60u);
		C.reverse_req = 3u;
		step(120u);
		CHECK(O.ring_violations == 0u && O.sample_bad == 0u, "off=%u: decoded a buffer "
		      "mid-rewrite (%u runs, %u bad samples)", (unsigned)off,
		      (unsigned)O.ring_violations, (unsigned)O.sample_bad);
		check_invariants("re-entry");
	}
}

static void test_soak(void)
{
	uint32_t seed = 0xC0FFEEu, i, k;
	uint32_t ops = 0u;

	CASE("soak: random pitch, loops, resizes, reverse, switches and storage faults");
	machine_init(40000000u);
	for (i = 0; i < 60000u; i++) {
		uint32_t r;

		seed = seed * 1664525u + 1013904223u;
		r = (seed >> 9) % 1000u;
		if (r < 60u) {
			set_rate(rate_for_half(ST_PITCH_MIN_HALF +
					       (int)((seed >> 3) %
						     (uint32_t)(ST_PITCH_MAX_HALF -
								ST_PITCH_MIN_HALF + 1))));
			ops++;
		} else if (r < 90u && !C.loop_active) {
			const uint32_t lo = master() + (seed >> 5) % 4000u;
			const uint32_t len = 900u + (seed >> 7) % 60000u;

			if (lo + len + 100000u < SONG_FRAMES) {
				loop_on(lo, lo + len);
				ops++;
			}
		} else if (r < 110u && C.loop_active) {
			const uint32_t len = 900u + (seed >> 7) % 60000u;

			loop_on(C.lp_lo, C.lp_lo + len);
			ops++;
		} else if (r < 135u && C.loop_active) {
			loop_off();
			ops++;
		} else if (r < 175u) {
			C.reverse_req = 1u + (seed >> 11) % NS;
			ops++;
		} else if (r < 185u) {
			ST.blackout_us[(seed >> 13) % NS] = 20000 + (int64_t)((seed >> 4) % 300000u);
			ops++;
		} else if (r < 200u) {
			/* a burst of worst-case reads on one stem, not a card that
			 * is permanently three times too slow to play at all */
			k = (seed >> 13) % NS;
			ST.read_us[k] = ST_LAT_READ_WORST_US;
			ST.slow_us[k] = 30000 + (int64_t)((seed >> 4) % 120000u);
			ops++;
		} else if (r < 205u) {
			ST.pin_enabled = !ST.pin_enabled;
		}
		step(1u + (seed >> 24) % 9u);
		if (S[TRANSPORT].state == ST_STREAM_END_OF_SONG) {
			break;
		}
	}
	check_invariants("soak");
	CHECK(ops > 5000u, "soak did almost nothing (%u ops)", (unsigned)ops);
	CHECK(D.stall_max <= 400u, "soak: one stall lasted %u blocks", (unsigned)D.stall_max);
	/* settle: everything healthy, no reverse, no loop */
	for (k = 0; k < NS; k++) {
		ST.blackout_us[k] = 0;
		ST.read_us[k] = ST_LAT_READ_TYP_US;
		if (S[k].reverse) {
			C.reverse_req = k + 1u;
			step(2u);
		}
	}
	loop_off();
	set_rate(ST_RS_ONE);
	step(400u);
	check_invariants("soak, settled");
	check_all_audible("soak, settled");
	printf("    soak: %llu blocks, %u ops, %u wraps, %u backstops, %u rev wraps, %u seeks, "
	       "%u reads (%u superseded), stalled %llu blocks (max %u), %u degraded runs\n",
	       (unsigned long long)O.blocks, (unsigned)ops, (unsigned)D.wraps,
	       (unsigned)D.backstops, (unsigned)D.rev_wraps, (unsigned)D.seeks, (unsigned)ST.reads,
	       (unsigned)ST.stale, (unsigned long long)O.stalled_blocks, (unsigned)D.stall_max,
	       (unsigned)D.degraded_runs);
}

static void test_storage_demand(void)
{
	static const int halves[] = { 0, 5 };
	uint32_t h;

	CASE("storage demand is what the tape consumed: no amplification in a pitched loop");
	for (h = 0; h < 2u; h++) {
		uint64_t groups, need;

		machine_init(900000u);
		ST.pin_enabled = false;                /* every wrap is a real seek */
		set_rate(rate_for_half(halves[h]));
		step(300u);
		loop_on(master() + 3000u, master() + 3000u + 30000u);
		step(4000u);
		groups = O.master_src / FPS + 1u;
		/* 4 stems, REFILL groups per read; each unpinned wrap may strand
		 * one ring of read-ahead per stem */
		need = (groups * NS) / REFILL + (uint64_t)(D.wraps + 1u) * NS * 3u;
		CHECK(ST.reads <= need, "half=%d: %u reads for %llu groups of tape and %u wraps "
		      "(budget %llu)", halves[h], (unsigned)ST.reads, (unsigned long long)groups,
		      (unsigned)D.wraps, (unsigned long long)need);
		CHECK(D.seeks == 4u * D.wraps, "half=%d: %u seeks for %u wraps", halves[h],
		      (unsigned)D.seeks, (unsigned)D.wraps);
		check_invariants("storage demand");
		printf("    half=%d: %u reads, %u superseded, %u wraps, %u seeks, stalled %llu of "
		       "%llu blocks\n", halves[h], (unsigned)ST.reads, (unsigned)ST.stale,
		       (unsigned)D.wraps, (unsigned)D.seeks,
		       (unsigned long long)O.stalled_blocks, (unsigned long long)O.blocks);
	}
}

int main(void)
{
#ifdef TG_REJOIN_FRAC_ZERO
	rejoin_frac_zero = true;
#endif
	test_converge_repairs_and_counts();
	test_ordinary_playback();
	test_every_pitch();
	test_pitch_changes_and_return();
	test_loops_at_every_rate();
	test_loop_under_a_rising_rate();
	test_loop_resize();
	test_reverse();
	test_lone_seek_onto_held_slot();
	test_asymmetric_starvation();
	test_reentry_during_refill();
	test_grouped_cursor_is_per_lane();
	test_pitched_reverse();
	test_release_during_armed_fade();
	test_storage_demand();
	test_soak();

	printf("\n");
	if (g_failures != 0) {
		printf("TRANSPORT GATE FAILED (%d cases, %d checks, %d failures)\n", g_cases,
		       g_checks, g_failures);
		return 1;
	}
	printf("TRANSPORT GATE PASSED (%d cases, %d checks, 0 failures)\n", g_cases, g_checks);
	printf("most render runs in any one block, all cases: %u\n", (unsigned)g_runs_max_seen);
	printf("NOTE: production transport, stream, mailbox and cursor code against a MODELLED "
	       "streamer and tape.\n      It is not the device and proves nothing about what "
	       "the device sounds like.\n");
	return 0;
}
