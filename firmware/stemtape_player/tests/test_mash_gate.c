/*
 * test_mash_gate.c -- STEM-BASED SONG TRANSITIONS (st83), on the host.
 *
 * WHAT IS REAL HERE AND WHAT IS A MODEL
 *
 *   REAL PRODUCTION CODE, included or linked unchanged: st_mash.h (the tempo
 *   match, the map, the transition's envelope and filter, the lanes of the
 *   other song, the source switch and the clock hand-over), st_mash_gest.h
 *   (the gestures), st_transport.h (every transport rule), st_rs_cursor.h
 *   (the resampler's walk, the many-rates form included), st_stem_stream.c,
 *   st_stem_bufmbox.c (the ring, with its generation key), st_planar.c,
 *   st_seam.h, st_resample.h.
 *
 *   A TRANSCRIPTION: audio_block() below is main.c's stem_audio_block() --
 *   the same calls in the same order, the transition's hooks in the places
 *   main.c has them. main.c cannot be linked on the host, so this can agree
 *   with a main.c that has drifted; the wiring check pins the two against
 *   each other call by call (stemtape_player_stem_playback_wiring_check.py,
 *   "STEM-BASED TRANSITIONS (st83)").
 *
 *   A MODEL: storage. Two (three) songs of synthetic tape whose every sample
 *   says which song, which stem and which frame it is, and a streamer that
 *   reads them into the real ring with a settable latency -- zero by
 *   default, so that what is tested is the transport and not the card. The
 *   loop pins are not modelled; with zero latency the ring is always full
 *   and nothing needs them.
 *
 * IT IS NOT THE DEVICE. Nothing here says what a transition sounds like, how
 * much CPU it takes or whether the card keeps up. Those are measured on
 * hardware, with the MASH / XPORT / STEMIO lines, and only there.
 */
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "st_mash.h"
#include "st_pitch.h"
#include "st_planar.h"
#include "st_rs_cursor.h"
#include "st_stem_scr.h"

#define NS     ST_PL_STEMS
#define FPS    ST11_FRAMES_PER_SECTOR
#define SLOTS  ST_STEM_MBOX_SLOTS
#define REFILL ST_LAT_REFILL_GROUPS
#define BLK    256u
#define SR     48000u
#define JUMP_WRAP 2u            /* main.c: ST_SEAM_JUMP_WRAP */
/* The pitch ceiling main.c hands st_mash_match() and st_mash_rate_limit():
 * st_pitch_ceiling_q16(), +2.5 semitones. */
#define CEIL_Q16 (st_pitch_ceiling_q16())

static int g_cases, g_checks, g_failures, g_printed;

#define CHECK(cond, ...)                                                       \
	do {                                                                   \
		g_checks++;                                                    \
		if (!(cond)) {                                                 \
			if (g_printed++ < 60) {                                \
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

/*
 * Every sample names its source. RIGHT is a constant per (song, stem), so
 * interpolation leaves it exact: 1000 * (song + 1) + 100 * (stem + 1). LEFT is
 * a ramp of 16 per frame over 2000 frames, so an interpolated LEFT gives the
 * place between two frames to a sixteenth of a frame, modulo 2000.
 */
#define TAPE_MOD   2000u
#define TAPE_SLOPE 16

typedef struct {
	st_mash_song_t g;       /* as the library describes it */
} song_t;

#define N_SONGS 3
static song_t SONG[N_SONGS];

static int16_t tape_l(uint32_t frame)
{
	return (int16_t)((int32_t)(frame % TAPE_MOD) * TAPE_SLOPE - 16000);
}

static int16_t tape_r(uint32_t song, uint32_t stem)
{
	return (int16_t)(1000u * (song + 1u) + 100u * (stem + 1u));
}

static void tape_group(uint8_t *buf, uint32_t song, uint32_t stem, uint32_t group)
{
	uint32_t f;

	memset(buf, 0, ST_PL_GROUP_BYTES);
	for (f = 0; f < FPS; f++) {
		const uint32_t fr = group * FPS + f;
		uint32_t w;

		if (fr >= SONG[song].g.frames) {
			break;
		}
		w = ((uint32_t)(uint16_t)tape_l(fr)) |
		    (((uint32_t)(uint16_t)tape_r(song, stem)) << 16);
		memcpy(buf + st_pl_frame_off(f), &w, sizeof(w));
	}
}

static uint32_t song_of_block(uint32_t start_block)
{
	uint32_t i;

	for (i = 0; i < N_SONGS; i++) {
		if (SONG[i].g.song_start_block == start_block) {
			return i;
		}
	}
	return 99u;
}

static void song_make(uint32_t i, uint32_t start_block, uint32_t frames, uint32_t bpm_q8,
		      uint32_t downbeat, uint32_t pos)
{
	SONG[i].g.song_start_block = start_block;
	SONG[i].g.frames = frames;
	SONG[i].g.sector_count = (frames + FPS - 1u) / FPS;
	SONG[i].g.song_block_count = SONG[i].g.sector_count * ST11_BLOCKS_PER_SECTOR;
	SONG[i].g.bpm_q8 = bpm_q8;
	SONG[i].g.downbeat_frame = downbeat;
	SONG[i].g.pos = pos;
}

/* --------------------------------------------------------------- machine */

static st_stream_t        S[NS];
static st_stem_mbox_t     MB[NS];
static uint8_t            RING[NS][SLOTS][ST_PL_GROUP_BYTES];
static uint8_t            SILENT[ST_PL_GROUP_BYTES];
static uint8_t            ACTIVE_SLOT[NS];
static bool               PIN_ADOPTED[NS];
static uint32_t           FRAC[NS];
static bool               PV[NS];
static st11_audio_frame_t PREV;
static st_seam_t          SEAM;
static uint8_t            JUMP_PEND;
static uint32_t           JUMP_TO, SEAM_LO, SEAM_HI;
static uint8_t            TRANSPORT;
static int8_t             XDIR, JUMP_DIR;
static st_xport_lap_t     LAP;
static st_xport_gov_t     GOV;
static st_xport_policy_t  POL;
static st_xport_diag_t    D;
static bool               EOF_SEEN;

/* main.c: s_mash, s_mash_xf, s_mash_rate[], s_mash_multi, s_mash_ctl */
static st_mash_t          M;
static st_mash_xf_prep_t  XF;
static uint32_t           MRATE[NS];
static bool               MULTI;
static uint8_t            CTL;
static uint32_t           ARM_SEEN;
/* main.c: s_sscr -- the one stem under a hand (st77) */
static st_sscr_voice_t    V;
/* main.c: s_stem_pitch, and the fold count the audio thread last acted on (st84) */
static st_pitch_t         PIT;
static uint32_t           FOLD_SEEN;

/* what the control thread publishes */
static struct {
	uint32_t rate_q16;      /* the performer's rate: pitch x slow x inertia, or the hand */
	int      xdir;          /* +1 / -1: the hand's direction */
	bool     hand;          /* a hand is on the tape */
	bool     loop_active;
	uint32_t lp_lo, lp_hi;  /* in the frames of the song the control counts in */
	bool     exit_req;
	uint32_t reverse_req;   /* 0 none, else stem + 1 */
	uint32_t sscr_cmd;      /* st_sscr_cmd(): a hand on ONE stem, by its fader */
	uint32_t pos_req;       /* the transition's position, Q8 */
	uint32_t arm_seq;
	uint32_t finish_req;    /* 0, 1 complete, 2 cancel */
	bool     mul_reset_req;
	uint32_t ctl_deck;
	st_mash_song_t stage_song;
	st_mash_map_t  stage_map;
	uint32_t       stage_mul;
	bool     hooks;         /* false: the st82 sequence, not one st83 call */
} C;

/* storage */
typedef struct {
	bool     active;
	uint32_t gen, song, first, slot, n;
	uint32_t due;
} inflight_t;

static struct {
	inflight_t in[NS];
	uint32_t   delay;       /* blocks a read takes; 0 = it is simply there */
	int32_t    blackout[NS];/* blocks this stem's reads fail for */
	bool       wrong_gen;   /* mutation: publish under the generation it is NOW */
	uint32_t   reads, reads_stem[NS], discarded;
	uint64_t   read_groups;
} ST;

/* what was heard */
static struct {
	uint64_t blocks, out_frames;
	uint64_t heard[NS];             /* frames lane k rendered audio */
	uint64_t heard_song[NS][N_SONGS];
	uint32_t wrong_song;            /* audio from a song the lane is not on */
	uint32_t wrong_stem;
	uint32_t wrong_place;           /* audio not from where the lane's cursor is */
	uint32_t open_silent[NS];       /* frames a lane that should sound was silent */
	uint32_t open_silent_run[NS], open_silent_max[NS];
	uint32_t switch_audible;        /* a lane was switched while it could be heard */
	uint32_t open_waiting;          /* a lane was open while its audio had not arrived */
	uint32_t err_max_q16;           /* worst |lane - map| at a block's end, slaved lanes */
	uint32_t clock_split;           /* a lane of the clock's song not on the master */
	uint32_t win_out[NS];           /* frames rendered outside the lane's loop window */
	uint32_t runs, multi_runs, unity_runs, pair_runs;
	uint32_t stalls, run0;
	uint64_t hash;                  /* of everything rendered */
	uint32_t wraps;
	uint64_t src[NS];               /* source frames each lane consumed */
	/* the stem under a hand (st_stem_scr.h), judged on its own */
	uint64_t scr_heard;             /* frames it sounded at full gain */
	uint64_t scr_heard_song[N_SONGS];
	uint32_t scr_wrong_song;        /* ... that were not its lane's song and stem */
	uint32_t scr_wrong_place;       /* ... that were not the tape under its head */
	uint32_t scr_out;               /* frames its head stood outside where it may */
	/* st84: what a click is made of */
	uint32_t past_end;              /* blocks that ended with a head standing at `frames` */
	uint64_t lost;                  /* output frames a block ended without rendering */
	uint32_t short_blocks;
	uint32_t cont_break[NS];        /* frames whose source position did not follow the last by the rate */
	uint32_t cont_corner[NS];       /* ...of which: exactly one whole frame short (st_resample.h's corner) */
	uint32_t cont_ahead[NS];        /* ...or the one step, of under two frames, on ARRIVING at a rate
					 * of exactly one: the fraction is dropped and the renderer stops
					 * blending (st82's own, on any return of the pitch to zero) */
	int64_t  cont_worst;
} O;

static uint32_t BLOCK_NO;
/* TEST ONLY: render every two-song run with st83's general walk -- the
 * reference the two-cursor walk is compared with, sample for sample. */
static bool     NO_PAIR;
/* The interpolator blends the frame at the cursor with the one it carried.
 * For the few source frames after a lane has been silent, or after the
 * carried frame was dropped, what it carried is not this tape -- it is
 * silence, or nothing -- and a rendered sample is not yet a statement about
 * where the lane is. tests/test_transport_gate.c's own rule, and its number. */
static bool     WAS_SILENT[NS];
static uint32_t SETTLE[NS];
/* st84: WHERE EACH LANE'S AUDIO CAME FROM, frame by frame. A rendered sample
 * is the tape at a position: the frame at the cursor, less what is left of
 * the way to it. From one output frame to the next that position moves by
 * the lane's rate and by nothing else -- a frame repeated, skipped or taken
 * from somewhere new is a click, whatever the samples happen to be. */
static int64_t  CONT_X[NS];
static int64_t  CONT_STEP[NS];  /* what the walk after the last frame moved it by */
static bool     CONT_OK[NS];

static void cont_note(uint32_t sp, uint32_t at, uint32_t frac, int dir, uint32_t rate, bool sounding)
{
	const int64_t x = ((int64_t)at << 16) + ((dir < 0) ? (65536 - (int64_t)frac)
							   : ((int64_t)frac - 65536));

	if (!sounding) {
		CONT_OK[sp] = false;
		return;
	}
	if (CONT_OK[sp]) {
		const int64_t d = (x - CONT_X[sp]) - CONT_STEP[sp];

		if (d != 0) {
			O.cont_break[sp]++;
			if (d * dir == -65536) {
				O.cont_corner[sp]++;    /* one whole frame short */
			} else if (frac == ST_RS_ONE && rate == ST_RS_ONE && d > -131072 && d < 131072) {
				O.cont_ahead[sp]++;     /* arriving at exact unity */
			}
			if ((d < 0 ? -d : d) > O.cont_worst) {
				O.cont_worst = d < 0 ? -d : d;
			}
		}
	}
	CONT_X[sp] = x;
	CONT_STEP[sp] = (int64_t)rate * dir;
	CONT_OK[sp] = true;
}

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

static void machine_init(uint32_t song)
{
	uint32_t k, g;

	memset(&C, 0, sizeof(C));
	memset(&ST, 0, sizeof(ST));
	memset(&O, 0, sizeof(O));
	memset(&D, 0, sizeof(D));
	memset(&POL, 0, sizeof(POL));
	memset(&PREV, 0, sizeof(PREV));
	memset(PIN_ADOPTED, 0, sizeof(PIN_ADOPTED));
	memset(SILENT, 0, sizeof(SILENT));
	C.rate_q16 = ST_RS_ONE;
	C.xdir = 1;
	C.hooks = true;
	st_seam_reset(&SEAM);
	JUMP_PEND = 0u;
	st_xport_lap_reset(&LAP);
	st_xport_gov_reset(&GOV);
	TRANSPORT = 0u;
	XDIR = 1;
	JUMP_DIR = 1;
	EOF_SEEN = false;
	BLOCK_NO = 0u;
	rs_drop();
	for (k = 0; k < NS; k++) {
		const st_mash_song_t *g0 = &SONG[song].g;

		(void)st_stream_init(&S[k], g0->song_start_block, g0->song_block_count,
				      g0->frames, g0->sector_count, false);
		st_stem_mbox_init(&MB[k], 0u);
		for (g = 0; g < SLOTS && g < g0->sector_count; g++) {
			tape_group(RING[k][g % SLOTS], song, k, g);
			if (g > 0u) {
				st_stem_mbox_publish_ready(&MB[k], g, g % SLOTS);
			}
		}
		st_stream_play(&S[k]);
		WAS_SILENT[k] = false;
		SETTLE[k] = 0u;
		CONT_OK[k] = false;
	}
	st_sscr_voice_reset(&V);
	memset(&PIT, 0, sizeof(PIT));
	st_pitch_reset(&PIT);
	FOLD_SEEN = 0u;
	NO_PAIR = false;
	/* main.c: stem_streams_init() -- on a machine that has counted nothing */
	memset(&M, 0, sizeof(M));
	st_mash_set_home(&M, &SONG[song].g);
	XF.mask = 0u;
	MULTI = false;
	CTL = 0u;
	ARM_SEEN = 0u;
#ifdef MG_WRONG_GEN     /* mutation: a late read is filed under the stem's CURRENT source */
	ST.wrong_gen = true;
#endif
}

/* ------------------------------------------------------------- streamer */

static void streamer_publish(uint32_t k)
{
	inflight_t *in = &ST.in[k];
	uint32_t i;

	for (i = 0; i < in->n; i++) {
		tape_group(RING[k][in->slot + i], in->song, k, in->first + i);
		if (ST.wrong_gen) {
			st_stem_mbox_publish_ready(&MB[k], in->first + i,
						   st_stem_mbox_slot_of(in->first + i));
		} else {
			/* main.c: streamer_thread()'s refill */
			st_stem_mbox_publish_ready_gen(&MB[k], in->first + i,
						       st_stem_mbox_slot_of(in->first + i),
						       in->gen);
		}
	}
	if (in->gen != st_stem_mbox_generation(&MB[k])) {
		ST.discarded++;         /* read for a song the stem has left */
	}
	in->active = false;
}

/* One pass of the streamer over stem k. Returns true if it started a read. */
static bool streamer_start(uint32_t k)
{
	/* main.c: streamer_thread() -- the generation, then THIS STEM'S song,
	 * then the generation again. */
	const uint32_t src_gen = st_stem_mbox_generation(&MB[k]);
	const uint32_t src_start = S[k].song_start_block;
	const uint32_t src_secs = S[k].sector_count;
	inflight_t *in = &ST.in[k];
	uint32_t first, slot, n, i;

	if (st_stem_mbox_generation(&MB[k]) != src_gen) {
		return false;
	}
	if (!st_stem_mbox_producer_next_run(&MB[k], src_secs, REFILL, &first, &slot, &n)) {
		return false;
	}
	if (!st_stem_mbox_producer_claim(&MB[k], slot, n)) {
		return false;
	}
	for (i = 0; i < n; i++) {
		memset(RING[k][slot + i], 0x5a, ST_PL_GROUP_BYTES);
	}
	in->active = true;
	in->gen = src_gen;
	in->song = song_of_block(src_start);
	in->first = first;
	in->slot = slot;
	in->n = n;
	in->due = BLOCK_NO + ST.delay;
	ST.reads++;
	ST.reads_stem[k]++;
	ST.read_groups += n;
	return true;
}

static void streamer_run(void)
{
	uint32_t k, guard;

	for (k = 0; k < NS; k++) {
		if (ST.blackout[k] > 0) {
			ST.blackout[k]--;
			continue;
		}
		for (guard = 0; guard < 16u; guard++) {
			if (ST.in[k].active) {
				if (BLOCK_NO < ST.in[k].due) {
					break;
				}
				streamer_publish(k);
			}
			if (!streamer_start(k)) {
				break;
			}
			if (ST.delay != 0u) {
				break;
			}
		}
	}
}

/* --------------------------------------------------------------- render */

static void hash_mix(int32_t v)
{
	O.hash = (O.hash ^ (uint64_t)(uint32_t)v) * 1099511628211ull;
}

/*
 * The stem under a hand, one rendered frame of it. At full gain it is the
 * tape under the voice's head and nothing else: the right channel names the
 * song and the stem, the left lies between the frame at the head and the
 * next. Coming to rest and starting again are ramps and are not judged.
 */
static void observe_voice(uint32_t sp, int32_t l, int32_t r)
{
	const uint32_t song = song_of_block(S[sp].song_start_block);

	if ((int32_t)V.pos < V.lo || (int32_t)V.pos > V.hi + 1) {
		O.scr_out++;
	}
	if (!V.primed || V.gain != 256) {
		return;
	}
	O.scr_heard++;
	if (song < N_SONGS) {
		O.scr_heard_song[song]++;
	}
	if (r != tape_r(song, sp)) {
		O.scr_wrong_song++;
	}
	{
		const int32_t a = tape_l(V.pos);
		const int32_t b = tape_l(V.pos + 1u);
		const int32_t lo = (a < b) ? a : b;
		const int32_t hi = (a < b) ? b : a;

		if (hi - lo <= 2 * TAPE_SLOPE && (l < lo || l > hi)) {
			O.scr_wrong_place++;
		}
	}
}

/*
 * main.c: stem_render_run(), as far as the cursors go -- the same choice of
 * path, the same helpers -- and then what was rendered is LOOKED AT instead
 * of mixed.
 */
static void render_run(const uint8_t *const grp[NS], const uint32_t fig[NS], uint32_t n,
		       uint32_t rate_q16, const uint32_t src_avail[NS], uint32_t used_out[NS],
		       const int8_t dirs[NS], const bool resident[NS], const uint32_t needed[NS])
{
	const bool multi = MULTI;
	const bool sscr_on = st_sscr_busy(&V);
	uint8_t members[NS] = { 0u, 0u, 0u, 0u };
	uint32_t frac[NS], cur[NS], idx[NS];
	uint32_t sp, k;
	bool together = true;

	bool settling[NS];

	for (sp = 0; sp < NS; sp++) {
		frac[sp] = FRAC[sp];
		cur[sp] = 0u;
		if (!PV[sp] || WAS_SILENT[sp]) {
			SETTLE[sp] = 3u;
		}
		if (dirs[sp] < 0 || fig[sp] != fig[0]) {
			together = false;
		}
	}
	if (multi) {
		together = false;
		st_rs_cursor_part(fig, dirs, src_avail, frac, PV, MRATE, members);
	}
	/* main.c (st84): two songs are two cursors */
	st_rs_pair_t pp;
	const bool pair = multi && !NO_PAIR &&
			  st_rs_cursor_pair_begin(&pp, members, fig, dirs, src_avail, frac, MRATE);

	const bool unity = (rate_q16 == ST_RS_ONE) && rs_all_aligned() && together;
	const bool locked = !unity && !multi &&
			     st_rs_cursor_locked(fig, dirs, src_avail, frac, PV);
	uint32_t g_lead = 0u;
	const uint32_t group = (!unity && !locked && !multi)
			       ? st_rs_cursor_group(fig, dirs, src_avail, frac, PV, &g_lead)
			       : 0u;

	for (sp = 0; sp < NS; sp++) {
		settling[sp] = !unity && SETTLE[sp] > 0u;   /* unity blends nothing */
	}
	O.runs++;
	if (unity) {
		O.unity_runs++;
	}
	if (multi) {
		O.multi_runs++;
	}
	if (pair) {
		O.pair_runs++;
	}

	for (k = 0; k < n; k++) {
		st11_audio_frame_t frame;
		uint32_t at[NS];
		uint32_t c_frac[NS], c_rate[NS];
		int      c_dir[NS];
		if (unity) {
			st_pl_decode_frame_shared(grp, fig[0] + k, &frame);
			for (sp = 0; sp < NS; sp++) {
				cur[sp] = k;
				at[sp] = needed[sp] * FPS + fig[0] + k;
				c_frac[sp] = ST_RS_ONE;         /* the frame AT the cursor */
				c_rate[sp] = ST_RS_ONE;
				c_dir[sp] = 1;
			}
		} else if (pair) {
			st11_audio_frame_t nxt;

			st_rs_cursor_pair_fetch(&pp, grp, &nxt);
			for (sp = 0; sp < NS; sp++) {
				at[sp] = needed[sp] * FPS + pp.ix[pp.set[sp]];
				c_frac[sp] = st_rs_cursor_pair_frac(&pp, sp);
				c_rate[sp] = pp.rate[pp.set[sp]];
				c_dir[sp] = (int)pp.dir[pp.set[sp]];
			}
#ifndef MG_PAIR_NEVER_PRIMES     /* mutation: a run begins blending from whatever was carried */
			if (k == 0u) {
				/* main.c: once a run, not once a frame */
				st_rs_cursor_prime(&nxt, &PREV, PV, false);
			}
#endif
			for (sp = 0; sp < NS; sp++) {
				const int32_t pl = PREV.stem_l[sp];
				const int32_t pr = PREV.stem_r[sp];
				const int32_t fr = (int32_t)st_rs_cursor_pair_frac(&pp, sp);

				frame.stem_l[sp] = pl + (int32_t)(((int64_t)(nxt.stem_l[sp] - pl) * fr) >> 16);
				frame.stem_r[sp] = pr + (int32_t)(((int64_t)(nxt.stem_r[sp] - pr) * fr) >> 16);
			}
			st_rs_cursor_pair_advance(&pp, grp, &nxt, &PREV);
		} else {
			st11_audio_frame_t nxt;

			if (multi) {
				st_rs_cursor_index_m(fig, dirs, src_avail, cur, idx, members);
			} else if (group != 0u) {
				st_rs_cursor_index_g(fig, dirs, src_avail, cur, idx, group, g_lead);
			} else {
				st_rs_cursor_index(fig, dirs, src_avail, cur, idx, locked);
			}
			if (multi || group != 0u) {
				st_rs_cursor_fetch_g(grp, idx, &nxt);
			} else {
				st_rs_cursor_fetch(grp, idx, &nxt, locked);
			}
			for (sp = 0; sp < NS; sp++) {
				at[sp] = needed[sp] * FPS + idx[sp];
				c_frac[sp] = frac[sp];
				c_rate[sp] = multi ? MRATE[sp] : rate_q16;
				c_dir[sp] = (int)dirs[sp];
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
			if (multi) {
				st_rs_cursor_advance_m(grp, fig, dirs, src_avail, idx, &nxt, MRATE,
						       frac, cur, &PREV, members);
			} else if (group != 0u) {
				st_rs_cursor_advance_g(grp, fig, dirs, src_avail, idx, &nxt, rate_q16,
						       frac, cur, &PREV, group, g_lead);
			} else {
				st_rs_cursor_advance(grp, fig, dirs, src_avail, idx, &nxt, rate_q16,
						     frac, cur, &PREV, locked);
			}
		}

		/* main.c: the stem under a hand takes its lane's place in the frame,
		 * before the transition's filter and the mixer */
		const uint32_t v_away = st_sscr_absent(&V) | V.in_mask |
					((V.tail_gain > 0) ? (1u << ((uint32_t)V.tail_lane & 3u)) : 0u);
		const int v_lane = (int)V.lane;

		if (sscr_on) {
			st_sscr_frame(&V, MB, (const uint8_t *)RING, sizeof(RING[0]),
				      frame.stem_l, frame.stem_r);
		}

		/* ---- what was that? ---- */
		for (sp = 0; sp < NS; sp++) {
			const int32_t l = frame.stem_l[sp];
			const int32_t r = frame.stem_r[sp];
			const bool should_sound = M.active ? (M.open[sp] != 0u) : true;

			hash_mix(l);
			hash_mix(r);
			cont_note(sp, at[sp], c_frac[sp], c_dir[sp], c_rate[sp],
				  resident[sp] && (int)sp != v_lane && ((v_away >> sp) & 1u) == 0u);
			if ((int)sp == v_lane) {
				observe_voice(sp, l, r);
				continue;
			}
			if ((v_away >> sp) & 1u) {
				/* let go and on its way back to its song, or fading
				 * in: silent or a ramp on purpose (st_stem_scr.h) */
				WAS_SILENT[sp] = true;
				continue;
			}
			if (!resident[sp]) {
				if (M.active && M.lane_wait[sp] != 0u && M.open[sp] != 0u) {
					O.open_waiting++;
				}
				/* (the frame it was carrying fades into the silence over
				 * one source frame; that is not judged) */
				if (should_sound && !(S[sp].foreign && M.lane_off[sp] != 0u) &&
				    S[sp].state != ST_STREAM_START_OF_SONG) {
					O.open_silent[sp]++;
					if (++O.open_silent_run[sp] > O.open_silent_max[sp]) {
						O.open_silent_max[sp] = O.open_silent_run[sp];
					}
				}
				continue;
			}
			O.open_silent_run[sp] = 0u;
			{
				const uint32_t lane_song = song_of_block(S[sp].song_start_block);
				uint32_t s2, k2;

				O.heard[sp]++;
				/* A WHOLE, EXACT tag of some other (song, stem) is that
				 * other tape's audio, settling or not: an interpolation
				 * from silence passes through no other tag exactly --
				 * and if it ever did, for one sample, that is one frame
				 * in a hundred thousand and the settle rule below would
				 * be the place to look. */
				for (s2 = 0; s2 < N_SONGS; s2++) {
					for (k2 = 0; k2 < NS; k2++) {
						if (r == tape_r(s2, k2) && !settling[sp]) {
							if (s2 != lane_song) {
								O.wrong_song++;
							} else if (k2 != sp) {
								O.wrong_stem++;
							}
						}
					}
				}
				if (settling[sp]) {
					continue;
				}
				if (lane_song < N_SONGS) {
					O.heard_song[sp][lane_song]++;
				}
				if (r != tape_r(lane_song, sp)) {
					O.wrong_song++;
				}
				/* The frame AT the cursor is `at`; what was rendered lies
				 * between it and the frame behind it. */
				if (at[sp] < S[sp].frames) {
					const int32_t a = tape_l(at[sp]);
					const uint32_t behind = (dirs[sp] < 0) ? at[sp] + 1u
								: (at[sp] > 0u ? at[sp] - 1u : 0u);
					const int32_t b = (behind < S[sp].frames) ? tape_l(behind) : a;
					const int32_t lo = (a < b) ? a : b;
					const int32_t hi = (a < b) ? b : a;

					if (unity) {
						if (l != a) {
							O.wrong_place++;
						}
					} else if (hi - lo <= 2 * TAPE_SLOPE &&
						   (l < lo - TAPE_SLOPE || l > hi + TAPE_SLOPE)) {
						/* Between the frame at the cursor and the one
						 * behind it -- give or take ONE frame, which is
						 * the resampler's own floored corner where a run
						 * ends on the last frame of a group (st_resample.h)
						 * and not this module's to tighten. A ramp wrap
						 * between the two is not judged. */
						O.wrong_place++;
					}
				}
			}
		}
		st_seam_tick(&SEAM);
	}
	if (unity) {
		for (sp = 0; sp < NS; sp++) {
			FRAC[sp] = 0u;
			used_out[sp] = n;
		}
		/* main.c: the unity path leaves the carried frame invalid */
		for (sp = 0; sp < NS; sp++) {
			PV[sp] = false;
		}
	} else if (pair) {
		st_rs_cursor_pair_finish(&pp, FRAC, used_out);
	} else if (group != 0u) {
		st_rs_cursor_finish_g(frac, cur, src_avail, FRAC, used_out, group, g_lead);
	} else {
		st_rs_cursor_finish(frac, cur, src_avail, FRAC, used_out, locked);
	}
	for (sp = 0; sp < NS; sp++) {
		SETTLE[sp] = (unity || SETTLE[sp] <= used_out[sp]) ? 0u : SETTLE[sp] - used_out[sp];
		WAS_SILENT[sp] = !resident[sp];
	}
	O.out_frames += n;
}

/* -------------------------------------------------------- the audio block */

static void window_to_clock(bool *on, uint32_t *lo, uint32_t *hi)
{
	/* main.c: mash_window_to_clock() */
	if (M.active && M.clock != CTL && *on) {
		uint32_t l = 0u, h = 0u;

		*on = st_mash_window(&M, M.clock, CTL, true, *lo, *hi, &l, &h);
		*lo = l;
		*hi = h;
	}
}

static uint32_t lane_hi(uint32_t k, bool on, uint32_t lo, uint32_t hi, uint32_t clock_hi)
{
	/* main.c: mash_lane_hi() */
	uint32_t l = 0u, h = 0u;

	if (!S[k].foreign) {
		return clock_hi;
	}
	return st_mash_window(&M, M.lane_deck[k], CTL, on, lo, hi, &l, &h) ? h : 0u;
}

static void after_flip(void)
{
	/* main.c: mash_after_flip() */
	st_xport_lap_reset(&LAP);
	st_xport_gov_reset(&GOV);
}

/* main.c: mash_block_begin() */
static void block_begin(int xdir)
{
	uint32_t due, k;

	CTL = (uint8_t)(C.ctl_deck & 1u);
	if (C.mul_reset_req) {
		C.mul_reset_req = false;
		(void)st_mash_mul_reset(&M);
	}
	if (C.arm_seq != ARM_SEEN) {
		ARM_SEEN = C.arm_seq;
		if (!M.active && M.home == CTL &&
		    (S[TRANSPORT].state == ST_STREAM_PLAYING ||
		     S[TRANSPORT].state == ST_STREAM_UNDERRUN)) {
			st_mash_arm(&M, &C.stage_song, C.stage_mul, &C.stage_map);
		}
	}
	if (C.finish_req != 0u) {
		if (!M.active ||
		    st_mash_finish(&M, S, (C.finish_req == 1u) ? st_mash_incoming(&M) : M.home)) {
			C.finish_req = 0u;
		}
	}
	if (!M.active) {
		XF.mask = 0u;
		return;
	}
	due = st_mash_env_step(&M, C.pos_req, &XF);
	for (k = 0u; due != 0u && k < NS; k++) {
		uint32_t tr = TRANSPORT;
		bool flipped = false;

		if ((due & (1u << k)) == 0u) {
			continue;
		}
		if (M.open[k] != 0u) {
			O.switch_audible++;
		}
#ifndef MG_SCR_KEEPS_OLD_TAPE   /* mutation: the hand is left on the song the stem has left */
		if (st_sscr_lane_active(&V, k)) {
			/* main.c: the voice lets go of the old song's tape and
			 * takes the stem up again where the new one is */
			st_sscr_voice_let_go(&V, MB);
			V.tail_gain = 0;
		}
#endif
		if (st_mash_switch_lane(&M, S, MB, k, &tr, FRAC, PV, xdir, &JUMP_PEND, &SEAM,
					&flipped)) {
			PIN_ADOPTED[k] = false;
		}
		TRANSPORT = (uint8_t)tr;
		if (flipped) {
			after_flip();
		}
	}
}

/* main.c: mash_song_over() */
static bool song_over(void)
{
#ifndef MG_CLOCK_END_IS_THE_END /* mutation (st83): the clock's song ending ends playback */
	uint32_t tr = TRANSPORT;

	if (st_mash_song_over(&M, S, &tr, FRAC, PV, &JUMP_PEND, &SEAM)) {
		TRANSPORT = (uint8_t)tr;
		after_flip();
		return true;
	}
#endif
#ifndef MG_END_LEAVES_TWO_SONGS /* mutation (st83): ...and leaves two songs on the lanes */
	if (M.active) {
		st_mash_end(&M, S, MB);
		XF.mask = 0u;
	}
#endif
	return false;
}

static void end_of_song(void)
{
	uint32_t k;

	for (k = 0; k < NS; k++) {
		st_stream_end_of_song(&S[k]);
	}
	rs_drop();
	JUMP_PEND = 0u;
	st_seam_reset(&SEAM);
	EOF_SEEN = true;
}

static void audio_block(void)
{
	const bool hk = C.hooks;
	uint32_t f = 0u;
	uint32_t rate_q16 = C.rate_q16;
	int xdir = (C.hand && C.rate_q16 != 0u) ? C.xdir : (C.hand ? (int)XDIR : 1);
	const bool scr_on = C.hand;
	uint32_t base_q16 = rate_q16;
	uint32_t sk;

	if (EOF_SEEN) {
		return;
	}
	/* main.c (st84): a pitch step that states the song's rate outright takes
	 * the tempo a transition matched it to with it -- on the block the new
	 * rate is first read. */
	if (hk) {
		const uint32_t fold = st_pitch_fold_seq(&PIT);

		if (fold != FOLD_SEEN) {
			FOLD_SEEN = fold;
#ifndef MG_FOLD_KEEPS_MUL       /* mutation: the rate is stated outright and the multiplier stays */
			(void)st_mash_mul_reset(&M);
#endif
		}
	}
	if (hk && (M.active || st_mash_mul_max(&M) != ST_RS_ONE)) {
		/* main.c: mash_base_rate() */
		base_q16 = st_mash_rate_limit(&M, base_q16, scr_on ? ST_RS_RATE_MAX : CEIL_Q16);
		rate_q16 = st_mash_rate_of(base_q16, st_mash_mul_clock(&M));
	}
	const uint32_t seam_src = st_rs_src_for_out(ST_SEAM_FRAMES, rate_q16);

	st_xport_wrap_abandon(&JUMP_PEND, JUMP_WRAP, C.loop_active, &SEAM);

	/* main.c: "back at exact unity, drop what the cursors carry" -- the
	 * pitch at zero, no reel, no half speed; here, the performer's rate at
	 * one. AND EVERY SONG AT ITS OWN SPEED: a lane at 0.95x carries a
	 * fraction on every block. */
	if (!scr_on && C.rate_q16 == ST_RS_ONE && !rs_all_aligned()
#ifndef MG_UNITY_DROP_ALWAYS    /* mutation: the pitch at zero is taken to mean the cursors are */
	    && !M.active && st_mash_mul_max(&M) == ST_RS_ONE
#endif
	    ) {
		rs_drop();
	}

	/* ---- the reverse toggle ---- */
	if (C.reverse_req != 0u) {
		const uint32_t k = C.reverse_req - 1u;

		C.reverse_req = 0u;
		if (k < NS) {
			uint32_t j;
			const bool turning_on = !S[k].reverse;
			const uint32_t master = S[TRANSPORT].song_frame;

			for (j = 0; j < NS; j++) {
				const bool want = turning_on && (j == k);

				if (want || !S[j].reverse) {
					continue;
				}
				st_stream_set_reverse(&S[j], false);
				if (hk && S[j].foreign) {
					M.lane_dir[j] = 0;
					PV[j] = false;
					continue;
				}
				if (S[j].song_frame != master) {
					(void)st_stream_seek(&S[j], master);
					D.seeks++;
				}
				PV[j] = false;
				FRAC[j] = FRAC[TRANSPORT];
			}
			if (turning_on && !S[k].reverse) {
				st_stream_set_reverse(&S[k], true);
				PV[k] = false;
				FRAC[k] = 0u;
			}
			for (j = 0; j < NS; j++) {
				if (!S[j].reverse) {
					TRANSPORT = (uint8_t)j;
					break;
				}
			}
			if (hk && M.active) {
				bool flipped = false;

				TRANSPORT = (uint8_t)st_mash_master(&M, S, TRANSPORT, ST_MASH_STEMS,
								    FRAC, PV, &JUMP_PEND, &SEAM,
								    &flipped);
				if (flipped) {
					after_flip();
				}
			}
		}
	}

	/* ---- a hand on one stem, once per block (st77): main.c ---- */
	{
		const uint32_t sscr_cmd = C.sscr_cmd;
		const st_stream_t *const v_tr = &S[TRANSPORT];
		bool v_on = C.loop_active;
		uint32_t v_lo = v_on ? C.lp_lo : 0u;
		uint32_t v_hi = v_on ? C.lp_hi : 0u;
		uint32_t v_pos = v_tr->song_frame;
		uint32_t v_frames = S[TRANSPORT].frames;
		uint32_t v_secs = S[TRANSPORT].sector_count;
		uint32_t rev = 0u, j;

		for (j = 0; j < NS; j++) {
			rev |= S[j].reverse ? (1u << j) : 0u;
		}
		if (v_on && v_hi <= v_lo) {
			v_on = false;
		}
		if (hk && M.active) {
			const uint32_t vk = (sscr_cmd & ST_SSCR_CMD_STEM_MASK) >> ST_SSCR_CMD_STEM_SHIFT;

#ifdef MG_SCR_CLOCK_TAPE        /* mutation: a hand on the other song's stem is given the clock's tape */
			if (vk >= NS) {
#else
			if (vk < NS && S[vk].foreign) {
#endif
				uint32_t fl = 0u, fh = 0u;

				v_on = st_mash_window(&M, M.lane_deck[vk], CTL, v_on, v_lo, v_hi, &fl, &fh);
				v_lo = fl;
				v_hi = fh;
				v_pos = S[vk].song_frame;
				v_frames = S[vk].frames;
				v_secs = S[vk].sector_count;
			} else {
				window_to_clock(&v_on, &v_lo, &v_hi);
			}
		}
		st_sscr_voice_block(&V, sscr_cmd,
				    !scr_on && (v_tr->state == ST_STREAM_PLAYING ||
						v_tr->state == ST_STREAM_UNDERRUN),
				    rev, v_pos, v_frames, v_on, v_lo, v_hi, MB, v_secs);
	}

	/* ---- the turn ---- */
	if (xdir != (int)XDIR) {
		bool     t_on = C.loop_active;
		uint32_t t_lo = t_on ? C.lp_lo : 0u;
		uint32_t t_hi = t_on ? C.lp_hi : 0u;

		if (t_on && t_hi <= t_lo) {
			t_on = false;
		}
		if (hk) {
			window_to_clock(&t_on, &t_lo, &t_hi);
		}
		st_xport_turn(S, TRANSPORT, FRAC, PV, xdir, t_on, t_lo,
			      st_xport_loop_end(t_on, &S[TRANSPORT], t_lo, t_hi), &D);
		XDIR = (int8_t)xdir;
	}
	if (hk) {
		block_begin(xdir);
	}
	if (scr_on) {
		(void)st_xport_wrap_turned(&JUMP_PEND, JUMP_WRAP, JUMP_DIR, xdir, rate_q16 != 0u,
					   &SEAM);
	}

	while (f < BLK) {
		st_stream_t *const tr = &S[TRANSPORT];
		uint32_t needed[NS], fis[NS], run_k[NS], stem_used[NS];
		bool     resident[NS], from_pin[NS], res_set[NS], res_pol[NS];
		int8_t   dirs[NS];
		uint32_t run, out_n;
		bool     at_edge = false;
		bool     lp_on = C.loop_active;
		uint32_t lp_lo = lp_on ? C.lp_lo : 0u;
		uint32_t lp_hi = lp_on ? C.lp_hi : 0u;

		if (lp_on && lp_hi <= lp_lo) {
			lp_on = false;
		}
		const bool     lpc_on = lp_on;
		const uint32_t lpc_lo = lp_lo;
		const uint32_t lpc_hi = lp_hi;

		if (hk) {
			window_to_clock(&lp_on, &lp_lo, &lp_hi);
		}
		if (st_xport_lap_note(&LAP, lp_on, lp_lo, lp_hi)) {
			st_xport_resize_rev(S, lp_lo, lp_hi, FRAC, PV, &D);
			if (hk) {
				st_mash_lane_resize_rev(&M, S, CTL, lpc_lo, lpc_hi, FRAC, PV);
			}
		}
		if (C.exit_req) {
			C.exit_req = false;
			if (JUMP_PEND == JUMP_WRAP) {
				JUMP_PEND = 0u;
				st_seam_cancel(&SEAM);
			}
		}
		st_xport_converge(S, TRANSPORT, FRAC, &D);

		uint32_t lp_end = st_xport_loop_end(lp_on, tr, lp_lo, lp_hi);

		(void)st_xport_resize_arm(lp_on, LAP.entry_lap, &JUMP_PEND, JUMP_WRAP, &JUMP_TO,
					  &SEAM_LO, &SEAM_HI, &SEAM, tr, lp_lo, lp_hi, lp_end,
					  seam_src, FRAC[TRANSPORT], rate_q16, xdir, &JUMP_DIR, &D);
		(void)st_xport_wrap_arm(lp_on, &JUMP_PEND, JUMP_WRAP, &JUMP_TO, &SEAM_LO, &SEAM_HI,
					&SEAM, tr, lp_lo, lp_end, seam_src, FRAC[TRANSPORT],
					rate_q16, xdir, lp_hi, &JUMP_DIR);
		lp_end = st_xport_pending_end(JUMP_PEND, JUMP_DIR, tr, lp_hi, SEAM_HI, lp_end);
		if (st_xport_wrap_due(JUMP_PEND, &SEAM, tr, SEAM_LO, SEAM_HI, JUMP_DIR)) {
			rs_drop();
			if (st_xport_wrap_jump(S, TRANSPORT, JUMP_TO, &SEAM, &D)) {
				O.wraps++;
			}
			JUMP_PEND = 0u;
			lp_end = st_xport_loop_end(lp_on, tr, lp_lo, lp_hi);
		}
		if (hk) {
			st_mash_lane_converge(&M, S, TRANSPORT, FRAC, PV, xdir);
		}

		for (sk = 0; sk < NS; sk++) {
			needed[sk] = st_stream_required_sector(&S[sk]);
			from_pin[sk] = false;
		}
		for (sk = 0; sk < NS; sk++) {
			if (hk && S[sk].foreign && !S[sk].reverse && M.lane_off[sk] != 0u) {
				resident[sk] = false;
				continue;
			}
			if (st_sscr_lane_active(&V, sk) ||
			    (!S[sk].reverse &&
			     st_sscr_lane_waiting(&V, &MB[sk], sk, needed[sk], S[sk].sector_count))) {
				resident[sk] = false;
				continue;
			}
			(void)st_xport_adopt(&S[sk], &MB[sk], needed[sk], false, &PIN_ADOPTED[sk],
					     &ACTIVE_SLOT[sk]);
			resident[sk] = (S[sk].ready_sector == needed[sk]) &&
				       (S[sk].state != ST_STREAM_START_OF_SONG);
			if (resident[sk]) {
				st_sscr_rejoined(&V, sk);
			}
		}
		st_sscr_residency(&V, S, resident, res_set, res_pol);
		st_xport_settle(S, MB, res_set, from_pin, &D);

		const int cmd_dir = scr_on ? ((C.rate_q16 == 0u) ? 0 : C.xdir) : 1;
		const int want_dir = st_xport_want_dir(tr, xdir, cmd_dir, REFILL);

		for (sk = 0; sk < NS; sk++) {
			st_stem_mbox_set_requested_sector(
				&MB[sk],
				st_sscr_lane_active(&V, sk) ? V.request :
				st_xport_want(&S[sk], needed[sk], resident[sk], from_pin[sk], 0u,
					      S[sk].sector_count, REFILL,
					      S[sk].foreign
					      ? st_xport_want_dir(&S[sk], xdir, cmd_dir, REFILL)
					      : want_dir,
					      (lp_on && from_pin[sk])
					      ? st_xport_back_req(lane_hi(sk, lpc_on, lpc_lo, lpc_hi,
									  lp_hi), REFILL)
					      : ST_XPORT_NO_REQ));
		}

		if (st_xport_policy(&POL, S, TRANSPORT, res_pol, &D) == ST_XPORT_STALL) {
			O.stalls++;
			st_seam_advance(&SEAM, BLK - f);
			break;
		}

		run = st_xport_bounds(S, TRANSPORT, resident, needed, lp_on, lp_lo, lp_end, xdir,
				      scr_on, &at_edge, fis, dirs, run_k);
		const uint32_t run_rate = at_edge ? 0u : rate_q16;

		run = st_xport_arm_clamp(run, lp_on, JUMP_PEND, tr, lp_lo, lp_end, seam_src, xdir);
		if (run == 0u) {
			O.run0++;
			O.lost += BLK - f;
			O.short_blocks++;
			st_seam_advance(&SEAM, BLK - f);
			break;
		}
		{
			uint32_t frac_max = FRAC[0];

			for (sk = 1; sk < NS; sk++) {
				if (FRAC[sk] > frac_max) {
					frac_max = FRAC[sk];
				}
			}
			out_n = (run_rate == 0u) ? (BLK - f)
						 : st_rs_out_frames(run, frac_max, run_rate);
		}
		if (out_n > BLK - f) {
			out_n = BLK - f;
		}
		MULTI = false;
		if (hk && M.active) {
			out_n = st_mash_lane_bounds(&M, S, resident, needed, CTL, lpc_on, lpc_lo,
						    lpc_hi, xdir, at_edge ? 0u : base_q16, run_rate,
						    FRAC, fis, dirs, run_k, MRATE, out_n);
			for (sk = 0; sk < NS; sk++) {
				if (S[sk].foreign) {
					MULTI = true;
				}
			}
		}
		if (JUMP_PEND) {
			const uint32_t to_jump = st_seam_frames_to_jump(&SEAM);

			if (to_jump > 0u && out_n > to_jump) {
				out_n = to_jump;
			}
		}
		if (out_n == 0u) {
			O.lost += BLK - f;
			O.short_blocks++;
			st_seam_advance(&SEAM, BLK - f);
			break;
		}
		{
			const uint8_t *grp[NS];
			uint32_t gk;

			for (gk = 0; gk < NS; gk++) {
				grp[gk] = !resident[gk] ? SILENT : RING[gk][ACTIVE_SLOT[gk]];
			}
			/* the loop window each lane is rendered inside, for the
			 * observer: looked at before the commit moves anything */
			for (gk = 0; gk < NS; gk++) {
				uint32_t wl = lp_lo, wh = lp_end;
				bool won = lp_on;

				if (S[gk].foreign) {
					won = st_mash_window(&M, M.lane_deck[gk], CTL, lpc_on, lpc_lo,
							     lpc_hi, &wl, &wh);
				}
				if (won && resident[gk] && LAP.on && !LAP.entry_lap &&
				    (S[gk].song_frame + 4u < wl || S[gk].song_frame > wh + 4u)) {
					O.win_out[gk] += out_n;
				}
			}
			render_run(grp, fis, out_n, run_rate, run_k, stem_used, dirs, resident,
				   needed);
			f += out_n;
		}
		for (sk = 0; sk < NS; sk++) {
			O.src[sk] += stem_used[sk];
		}

		st_sscr_commit_begin(&V, S);
		const bool eof_seen = st_xport_commit(S, TRANSPORT, stem_used, res_pol, FRAC, PV,
						      &D, xdir);
		if (hk && M.active) {
			bool quiet[NS];

			for (sk = 0; sk < NS; sk++) {
				quiet[sk] = ((st_sscr_absent(&V) >> sk) & 1u) != 0u;
			}
			st_mash_lane_commit(&M, S, stem_used, resident, quiet, FRAC, PV, xdir);
		}
		st_sscr_commit_end(&V, S);
		if (lp_on && lp_end > lp_lo) {
			if (st_xport_backstop(S, TRANSPORT, JUMP_PEND, lp_lo, lp_end, lp_hi, FRAC,
					      PV, &D)) {
				O.wraps++;
			}
		}
		if (hk) {
			st_mash_lane_backstop(&M, S, CTL, lpc_on, lpc_lo, lpc_hi, FRAC, PV);
		}
		if (eof_seen && !lp_on && song_over()) {
			/* main.c (st84): the other song plays on */
		} else
		if (eof_seen && !lp_on) {
			end_of_song();
			break;
		}
	}
	O.blocks++;
}

/* The clock's position as the control thread counts it. main.c:
 * mash_pos_publish(). */
static uint32_t pos_ctl(void)
{
	const uint32_t here = S[TRANSPORT].song_frame;

	if (M.active && CTL != M.clock) {
		return st_mash_map_frame(&M.map, CTL, here, M.song[CTL].frames);
	}
	return here;
}

/* --------------------------------------------------- observing a block */

static void observe_block(void)
{
	uint32_t k;

	if (EOF_SEEN) {
		return;
	}
	for (k = 0; k < NS; k++) {
		/* main.c: stem_streams_at_song_end() -- a head at `frames` at the
		 * top of a block IS "the song has ended", and all four are rewound */
		if (S[k].song_frame >= S[k].frames) {
			O.past_end++;
		}
	}
	for (k = 0; k < NS; k++) {
		if (!M.active) {
			if (S[k].foreign) {
				O.clock_split++;        /* nothing is foreign with no transition */
			}
			continue;
		}
		if (S[k].reverse) {
			continue;
		}
		if (!S[k].foreign) {
			if (k != TRANSPORT && (S[k].song_frame != S[TRANSPORT].song_frame ||
					       FRAC[k] != FRAC[TRANSPORT])) {
				O.clock_split++;
			}
			continue;
		}
		if (M.lane_off[k] != 0u || M.lane_dir[k] == 0) {
			continue;
		}
		{
			const int64_t xm = st_mash_spell(S[TRANSPORT].song_frame, FRAC[TRANSPORT],
							 (int)XDIR);
			const int64_t want = st_mash_map_q16(&M.map, M.lane_deck[k], xm);
			const int64_t have = st_mash_spell(S[k].song_frame, FRAC[k],
							   (int)M.lane_dir[k]);
			const int64_t e = (want > have) ? (want - have) : (have - want);

			if ((int)M.lane_dir[k] == (int)XDIR && (uint64_t)e > O.err_max_q16) {
				O.err_max_q16 = (uint32_t)((e > 0x7FFFFFFF) ? 0x7FFFFFFF : e);
			}
		}
	}
}

static void step(uint32_t blocks)
{
	while (blocks--) {
		streamer_run();
		audio_block();
		observe_block();
		BLOCK_NO++;
	}
}

/* ------------------------------------------------------ the control side */

/* main.c: mash_arm(), as far as the audio thread is concerned. */
static st_mash_refusal_t arm(uint32_t next_song)
{
	const uint32_t home_deck = M.home;
	st_mash_song_t home = M.song[M.home];
	st_mash_match_t match;
	st_mash_refusal_t r;
	uint32_t home_song = song_of_block(home.song_start_block);

	home.bpm_q8 = SONG[home_song].g.bpm_q8;
	home.downbeat_frame = SONG[home_song].g.downbeat_frame;
	if (M.active) {
		return ST_MASH_BUSY;
	}
	{
		/* main.c (st84): the envelope is on what the tape will be read at */
		const uint32_t rate = st_pitch_ratio_q16(&PIT);
#ifdef MG_ARM_CEIL_IGNORES_PITCH        /* mutation (st83): the match is made as if the pitch were at zero */
		const uint32_t ceil = (rate != 0u) ? CEIL_Q16 : 0u;
#else
		const uint32_t ceil = (rate > ST_PITCH_ONE)
			? (uint32_t)(((uint64_t)CEIL_Q16 << 16) / rate) : CEIL_Q16;
#endif

		r = st_mash_match(&home, &SONG[next_song].g, M.mul_q16[M.home], ceil, &match);
	}
	if (r != ST_MASH_OK) {
		return r;
	}
	st_mash_map_begin(&C.stage_map, home_deck, &home, &SONG[next_song].g, pos_ctl(), SR,
			  &match);
	C.stage_song = SONG[next_song].g;
	C.stage_mul = match.mul_q16;
	C.pos_req = 0u;
	C.finish_req = 0u;
	C.arm_seq++;
	return ST_MASH_OK;
}

/* Walk the position to `to` at the rocker's own speed, a block at a time. */
static void move_to(uint32_t to)
{
	/* 256 per ST_MASH_STEM_MS; a block is 5.333 ms */
	uint32_t acc = C.pos_req << 16;
	const uint32_t per_block = (uint32_t)(((uint64_t)ST_MASH_POS_ONE << 16) * 5333u /
					      (ST_MASH_STEM_MS * 1000u));

	while (C.pos_req != to && !EOF_SEEN) {
		if (to > C.pos_req) {
			acc += per_block;
			if ((acc >> 16) > to) {
				acc = to << 16;
			}
		} else {
			acc = (acc > per_block) ? (acc - per_block) : 0u;
			if ((acc >> 16) < to) {
				acc = to << 16;
			}
		}
		C.pos_req = acc >> 16;
		step(1u);
	}
}

/* Let whatever is in motion come to rest. */
static void settle(void)
{
	uint32_t i, k;

	for (i = 0; i < 400u; i++) {
		bool moving = false;

		step(1u);
		for (k = 0; k < NS; k++) {
			const uint32_t ph = st_mash_phase(M.pos_q8, k);
			const uint32_t want = st_mash_phase_incoming(ph) ? st_mash_incoming(&M)
									 : M.home;

			if (M.active && (M.lane_deck[k] != want || M.lane_wait[k] != 0u ||
					 M.open[k] != st_mash_phase_open(ph))) {
				moving = true;
			}
		}
		if (!moving) {
			return;
		}
	}
}

static uint32_t lanes_on(uint32_t deck)
{
	uint32_t k, m = 0u;

	for (k = 0; k < NS; k++) {
		if (M.lane_deck[k] == deck) {
			m |= 1u << k;
		}
	}
	return m;
}

static void check_clean(const char *what)
{
	CHECK(O.wrong_song == 0u, "%s: %u frames of audio from a song the lane was not on", what,
	      O.wrong_song);
	CHECK(O.wrong_stem == 0u, "%s: %u frames of another stem's audio", what, O.wrong_stem);
	CHECK(O.wrong_place == 0u, "%s: %u frames not from where the lane's cursor was", what,
	      O.wrong_place);
	CHECK(O.clock_split == 0u, "%s: a lane of the clock's song left the master %u time(s)",
	      what, O.clock_split);
	CHECK(O.switch_audible == 0u, "%s: %u lane(s) switched while they could be heard", what,
	      O.switch_audible);
	CHECK(O.open_waiting == 0u, "%s: a lane was open for %u frames before its audio had arrived",
	      what, O.open_waiting);
	/* UNDER TWO FRAMES, not under one. Off unity, a lane whose rate is above
	 * 1x gives up one whole source frame when a run ends on the last frame
	 * of its group with two steps due (the floored corner st_resample.h
	 * documents). The clock's lanes do it too, all together; a slaved lane
	 * does it at ITS group ends, so for the block it takes the servo to
	 * close it the lane is one frame -- 21 microseconds -- off the map. Two
	 * frames is where st_mash_lane_converge() stops steering and re-places
	 * (ST_MASH_TOL_Q16), which the resync counts below would show. */
	CHECK(O.err_max_q16 < 2u * 65536u, "%s: a slaved lane was %u/65536 frame from the map", what,
	      O.err_max_q16);
}

static void check_no_dropouts(const char *what)
{
	uint32_t k;

	for (k = 0; k < NS; k++) {
		CHECK(O.open_silent[k] == 0u, "%s: lane %u was silent for %u frames it should "
		      "have sounded", what, k, O.open_silent[k]);
	}
}

/*
 * Where the tape is turned round or a stem is sent somewhere new, the sector
 * it needs next may not be in the ring, and THIS MODEL's storage answers once
 * a block: the lane is silent for what is left of that block. (The clock's
 * own lanes do the same thing as a stall of the whole mix, and always have.)
 * That is the model's granularity, not a finding; what is asserted is that it
 * is never longer than that.
 */
static void check_dropouts_brief(const char *what)
{
	uint32_t k;

	for (k = 0; k < NS; k++) {
		CHECK(O.open_silent_max[k] <= 2u * BLK, "%s: lane %u was silent for %u frames in a row",
		      what, k, O.open_silent_max[k]);
	}
}

/* ============================================================== the cases */

#define BPMQ(b) ((uint32_t)((b) * 256.0 + 0.5))

static void songs_default(void)
{
	/* A: 120 BPM, downbeat at 4800. B: 126 BPM, downbeat at 12345.
	 * C: 100 BPM. Two minutes each. */
	song_make(0u, 1000u,    5760000u, BPMQ(120.0), 4800u,  0u);
	song_make(1u, 400000u,  5760000u, BPMQ(126.0), 12345u, 1u);
	song_make(2u, 800000u,  5760000u, BPMQ(100.0), 777u,   2u);
}

static void test_match(void)
{
	st_mash_song_t a, b;
	st_mash_match_t m;

	CASE("the tempo match: the ratio, the octaves, the envelope, and what is refused");
	songs_default();
	a = SONG[0].g;
	b = SONG[1].g;
	CHECK(st_mash_match(&a, &b, ST_RS_ONE, CEIL_Q16, &m) == ST_MASH_OK, "120 -> 126 matches");
	CHECK(m.octave == 0, "at the same octave (%d)", m.octave);
	CHECK(m.mul_q16 == (uint32_t)(((uint64_t)ST_RS_ONE * BPMQ(120.0)) / BPMQ(126.0)),
	      "the incoming song runs at 120/126 of its speed (%u)", m.mul_q16);
	CHECK(((uint64_t)m.k_to_q28 * m.k_from_q28) >> 28 <= (1u << 28) &&
	      ((uint64_t)m.k_to_q28 * m.k_from_q28) >> 28 >= (1u << 28) - 4u,
	      "the two ratios are each other's inverse");

	/* the same tempo is no change at all */
	b.bpm_q8 = a.bpm_q8;
	CHECK(st_mash_match(&a, &b, ST_RS_ONE, CEIL_Q16, &m) == ST_MASH_OK &&
	      m.mul_q16 == ST_RS_ONE && m.k_to_q28 == (1u << 28) && m.octave == 0,
	      "equal tempos: speed one, ratio one");

	/* double and half time */
	a.bpm_q8 = BPMQ(70.0);
	b.bpm_q8 = BPMQ(140.0);
	CHECK(st_mash_match(&a, &b, ST_RS_ONE, CEIL_Q16, &m) == ST_MASH_OK && m.octave == 1 &&
	      m.mul_q16 == ST_RS_ONE, "70 -> 140: the incoming song in double time, at its own speed");
	a.bpm_q8 = BPMQ(140.0);
	b.bpm_q8 = BPMQ(70.0);
	CHECK(st_mash_match(&a, &b, ST_RS_ONE, CEIL_Q16, &m) == ST_MASH_OK && m.octave == -1 &&
	      m.mul_q16 == ST_RS_ONE, "140 -> 70: in half time, at its own speed");
	a.bpm_q8 = BPMQ(128.0);
	b.bpm_q8 = BPMQ(100.0);
	CHECK(st_mash_match(&a, &b, ST_RS_ONE, CEIL_Q16, &m) == ST_MASH_OK && m.octave == -1,
	      "128 -> 100: x1.28 is over the ceiling, so half time (octave %d)", m.octave);
	CHECK(m.mul_q16 >= ST_MASH_MUL_MIN_Q16 && m.mul_q16 <= CEIL_Q16,
	      "and inside the envelope (%u)", m.mul_q16);

	/* nearest its own speed wins when two octaves fit */
	a.bpm_q8 = BPMQ(100.0);
	b.bpm_q8 = BPMQ(90.0);
	CHECK(st_mash_match(&a, &b, ST_RS_ONE, CEIL_Q16, &m) == ST_MASH_OK && m.octave == 0,
	      "100 -> 90: x1.11 fits and is nearer one than x0.56 (octave %d)", m.octave);

	/* the outgoing song's own speed counts */
	a.bpm_q8 = BPMQ(120.0);
	b.bpm_q8 = BPMQ(110.0);
	CHECK(st_mash_match(&a, &b, ST_RS_ONE, CEIL_Q16, &m) == ST_MASH_OK && m.octave == 0,
	      "120 -> 110 from speed one: x1.09");
	CHECK(st_mash_match(&a, &b, 72000u, CEIL_Q16, &m) == ST_MASH_OK && m.octave == -1,
	      "the same pair with the outgoing song already at x1.10: x1.20 does not fit; half time");

	/* refusals */
	a = SONG[0].g;
	b = SONG[1].g;
	b.bpm_q8 = 0u;
	CHECK(st_mash_match(&a, &b, ST_RS_ONE, CEIL_Q16, &m) == ST_MASH_NO_TEMPO, "no tempo on the incoming song");
	b = SONG[1].g;
	a.bpm_q8 = BPMQ(20.0);
	CHECK(st_mash_match(&a, &b, ST_RS_ONE, CEIL_Q16, &m) == ST_MASH_NO_TEMPO, "an absurd tempo on the outgoing song");
	a = SONG[0].g;
	b.downbeat_frame = b.frames;
	CHECK(st_mash_match(&a, &b, ST_RS_ONE, CEIL_Q16, &m) == ST_MASH_NO_DOWNBEAT, "a downbeat outside the song");
	b = SONG[1].g;
	a.bpm_q8 = BPMQ(120.0);
	b.bpm_q8 = BPMQ(96.0);
	/* 1.25 over; 0.625 fits (half time) -- so make the floor bite instead */
	CHECK(st_mash_match(&a, &b, ST_RS_ONE, CEIL_Q16, &m) == ST_MASH_OK, "120 -> 96 fits in half time");
	CHECK(st_mash_match(&a, &b, ST_RS_ONE, 70000u, &m) == ST_MASH_OK, "and still with a lower ceiling");
	/* x0.95 is over a ceiling of x0.90, x1.90 more so, and x0.475 is under
	 * the floor */
	a.bpm_q8 = BPMQ(114.0);
	b.bpm_q8 = BPMQ(120.0);
	CHECK(st_mash_match(&a, &b, ST_RS_ONE, 58982u, &m) == ST_MASH_OUT_OF_RANGE,
	      "no octave inside the envelope: refused, and nothing is asked of the tape");
}

static void test_map(void)
{
	st_mash_map_t mp;
	st_mash_match_t m;
	uint32_t i;
	int64_t prev = INT64_MIN;
	uint32_t bad_mono = 0u, bad_inv = 0u, bad_spell = 0u;

	CASE("the map: bar on bar, monotonic, and its own inverse to a frame");
	songs_default();
	CHECK(st_mash_match(&SONG[0].g, &SONG[1].g, ST_RS_ONE, CEIL_Q16, &m) == ST_MASH_OK, "match");
	/* armed 10.3 bars in: a bar of A is 96000 frames */
	st_mash_map_begin(&mp, 0u, &SONG[0].g, &SONG[1].g, 4800u + 10u * 96000u + 30000u, SR, &m);
	CHECK(mp.anchor[0] == (int32_t)(4800u + 10u * 96000u), "the outgoing song's anchor is the bar line "
	      "at or before where it was armed (%d)", mp.anchor[0]);
	CHECK(mp.anchor[1] == 12345, "the incoming song's is its first downbeat (%d)", mp.anchor[1]);
	CHECK(st_mash_map_q16(&mp, 1u, (int64_t)mp.anchor[0] * 65536) == (int64_t)12345 * 65536,
	      "and the one lands on the other exactly");
	{
		/* one bar of A later is one bar of B later: 4 * 48000*60/126 frames */
		const int64_t b1 = st_mash_map_q16(&mp, 1u, ((int64_t)mp.anchor[0] + 96000) * 65536);
		const int64_t want = ((int64_t)12345 * 65536) +
				     (int64_t)((4.0 * 48000.0 * 60.0 / 126.0) * 65536.0);
		const int64_t e = (b1 > want) ? (b1 - want) : (want - b1);

		CHECK(e < 65536 / 4, "a bar of the outgoing song is a bar of the incoming one "
		      "(off by %d/65536 frame)", (int)e);
	}
	/* armed before the downbeat: the bar line is BEHIND the downbeat */
	{
		st_mash_map_t m2;

		st_mash_map_begin(&m2, 0u, &SONG[0].g, &SONG[1].g, 100u, SR, &m);
		CHECK(m2.anchor[0] == 4800 - 96000, "armed before the first downbeat: the bar line "
		      "before it (%d)", m2.anchor[0]);
	}
	for (i = 0; i < 400000u; i += 37u) {
		const int64_t x = ((int64_t)(mp.anchor[0] - 200000) + (int64_t)i) * 65536 + (i * 977u) % 65536;
		const int64_t y = st_mash_map_q16(&mp, 1u, x);
		const int64_t back = st_mash_map_q16(&mp, 0u, y);
		const int64_t e = (back > x) ? (back - x) : (x - back);
		int64_t p;
		uint32_t fr;

		if (y < prev) {
			bad_mono++;
		}
		prev = y;
		if (e > 65536) {
			bad_inv++;
		}
		st_mash_unspell(x, 1, &p, &fr);
		if (st_mash_spell((uint32_t)p, fr, 1) != x && p >= 0) {
			bad_spell++;
		}
		st_mash_unspell(x, -1, &p, &fr);
		if (p >= 0 && st_mash_spell((uint32_t)p, fr, -1) != x) {
			bad_spell++;
		}
	}
	CHECK(bad_mono == 0u, "the map never goes backwards (%u)", bad_mono);
	CHECK(bad_inv == 0u, "there and back is within a frame (%u)", bad_inv);
	CHECK(bad_spell == 0u, "a cursor spelled either way reads back as itself (%u)", bad_spell);
	CHECK(st_mash_map_frame(&mp, 1u, 0u, SONG[1].g.frames) == 0u, "a window edge before the song is clamped to its start");
	CHECK(st_mash_map_frame(&mp, 1u, 0x7FFFFF00u, SONG[1].g.frames) == SONG[1].g.frames,
	      "and one after it to its end");
}

/*
 * ONE POINT OF THE ENVELOPE, THROUGH A CALL THE COMPILER CANNOT SEE THROUGH.
 *
 * gcc 15.2 (the host compiler of the ubuntu-26.04 runner) compiles the loop
 * below wrongly at -O2 when these three helpers are inlined into it: it
 * reports "opening != 0" at phase 128 while the opening it then prints is 0.
 * The same forty lines of unsigned arithmetic, with no project header, go
 * wrong the same way; gcc 13, clang 18 and gcc 15 at -O1 or with
 * -fno-tree-pre all compute them correctly, and so do the sanitizers. That
 * is the host compiler, not st_mash.h -- and not the firmware, which
 * arm-zephyr-eabi-gcc 12.2 builds. The helpers are the production ones
 * either way; only where they are evaluated moves.
 */
static __attribute__((noinline, noclone)) void env_point(uint32_t pos, uint32_t lane, uint32_t *ph,
							 uint32_t *op, int32_t *gain, bool *incoming)
{
	*ph = st_mash_phase(pos, lane);
	*op = st_mash_phase_open(*ph);
	*gain = st_mash_gain_q15(*op);
	*incoming = st_mash_phase_incoming(*ph);
}

static void test_envelope(void)
{
	static const uint8_t order[4] = ST_MASH_ORDER_INIT;
	uint32_t p, k, bad = 0u, two = 0u;
	uint32_t bad_end = 0u, bad_mid = 0u, bad_side = 0u;
	uint32_t first_p = 0u, first_k = 0u, first_op = 0u;
	int32_t first_gain = 0;
	st_mash_xf_t x;
	st_mash_xf_prep_t pr;
	int32_t l, r;

	CASE("the transition's shape: drums, bass, instruments, vocals; silent at the middle; open at the ends");
	CHECK(order[0] == ST11_STEM_DRUMS && order[1] == ST11_STEM_BASS &&
	      order[2] == ST11_STEM_INSTRUMENT && order[3] == ST11_STEM_VOCAL, "the order");
	for (k = 0; k < 4u; k++) {
		CHECK(st_mash_lane_of(st_mash_step_of(k)) == k, "lane %u is its own step's lane", k);
	}
	for (p = 0; p <= ST_MASH_POS_MAX; p++) {
		uint32_t moving = 0u;

		for (k = 0; k < 4u; k++) {
			uint32_t ph, op;
			int32_t gain;
			bool incoming;

			env_point(p, k, &ph, &op, &gain, &incoming);
			if (ph != 0u && ph != ST_MASH_POS_ONE) {
				moving++;
			}
			if ((ph == 0u || ph == ST_MASH_POS_ONE) && op != ST_MASH_OPEN_FULL) {
				bad_end++;
			}
			if (ph == ST_MASH_POS_ONE / 2u && (op != 0u || gain != 0)) {
				if (bad_mid == 0u) {
					first_p = p;
					first_k = k;
					first_op = op;
					first_gain = gain;
				}
				bad_mid++;
			}
			if (incoming != (ph >= ST_MASH_POS_ONE / 2u)) {
				bad_side++;
			}
		}
		if (moving > 1u) {
			two++;
		}
	}
	CHECK(bad_end == 0u, "open at both ends of a stem's unit (%u)", bad_end);
	CHECK(bad_mid == 0u, "silent at its middle (%u; first at position %u, lane %u: opening %u, gain %d)",
	      bad_mid, first_p, first_k, first_op, (int)first_gain);
	CHECK(bad_side == 0u, "the incoming song's from the middle on (%u)", bad_side);
	CHECK(two == 0u, "never two stems crossing at once (%u)", two);
	CHECK(st_mash_coef_q15(ST_MASH_OPEN_FULL) == 32768 && st_mash_gain_q15(ST_MASH_OPEN_FULL) == 32768,
	      "fully open is a coefficient and a gain of exactly one");
	for (p = 1; p <= ST_MASH_OPEN_FULL; p++) {
		if (st_mash_coef_q15(p) < st_mash_coef_q15(p - 1u) ||
		    st_mash_gain_q15(p) < st_mash_gain_q15(p - 1u)) {
			bad++;
		}
	}
	CHECK(bad == 0u, "the filter and the gain only ever open as the opening does (%u)", bad);
	bad = 0u;

	/* fully open, the filter is its input */
	memset(&x, 0, sizeof(x));
	memset(&pr, 0, sizeof(pr));
	pr.a_q15[1] = 32768;
	pr.g0_q15[1] = 32768;
	pr.dg_q15[1] = 0;
	for (p = 0; p < 256u; p++) {
		l = (int32_t)(p * 97u % 30000u) - 15000;
		r = -l / 3;
		{
			const int32_t wl = l, wr = r;

			st_mash_xf_frame(&x, &pr, 1u, p, &l, &r);
			if (l != wl || r != wr) {
				bad++;
			}
		}
	}
	CHECK(bad == 0u, "at full opening the filter passes its input unchanged, sample for sample (%u)", bad);
	/* the gain ramp lands on the next block's start exactly */
	pr.g0_q15[1] = 32768;
	pr.dg_q15[1] = st_mash_gain_q15(80u) - 32768;
	CHECK(pr.g0_q15[1] * 256 + pr.dg_q15[1] * 256 == st_mash_gain_q15(80u) * 256,
	      "a block's gain ramp ends where the next block's begins");
	/* closed: silence */
	pr.a_q15[1] = st_mash_coef_q15(0u);
	pr.g0_q15[1] = 0;
	pr.dg_q15[1] = 0;
	l = 12345;
	r = -12345;
	st_mash_xf_frame(&x, &pr, 1u, 7u, &l, &r);
	CHECK(l == 0 && r == 0, "at the middle the stem is silent");
}

/* Hold the rocker `dir` for `ms`, from time `*t`, reading it every 5 ms as the
 * control pass does; returns the position at the end. */
static uint32_t gest_hold(st_mash_gest_t *g, int dir, uint32_t ms, uint32_t *t)
{
	uint32_t i, pos = 0u;

	for (i = 0; i <= ms; i += 5u) {
		(void)st_mash_gest_rocker(g, dir, *t + i);
		pos = st_mash_gest_pos(g, *t + i);
	}
	*t += ms + 5u;
	(void)st_mash_gest_rocker(g, 0, *t);
	return pos;
}

/* Nobody touches anything for `ms`. */
static uint32_t gest_rest(st_mash_gest_t *g, uint32_t ms, uint32_t *t)
{
	uint32_t i, pos = 0u;

	for (i = 0; i <= ms; i += 5u) {
		(void)st_mash_gest_rocker(g, 0, *t + i);
		pos = st_mash_gest_pos(g, *t + i);
	}
	*t += ms + 5u;
	return pos;
}

static void test_gestures(void)
{
	st_mash_gest_t g;
	uint32_t t, pos = 0u, now = 5000u, seed = 99u, i;
	bool hold = false;

	CASE("the rocker: a click is not a move, a hold is; let go and the stem in flight finishes; cancel walks it home");
	st_mash_gest_reset(&g);
	/* a 150 ms click */
	for (t = 0; t < 150u; t += 5u) {
		hold |= st_mash_gest_rocker(&g, 1, 1000u + t);
		pos = st_mash_gest_pos(&g, 1000u + t);
	}
	(void)st_mash_gest_rocker(&g, 0, 1155u);
	CHECK(!hold && pos == 0u && st_mash_gest_pos(&g, 1200u) == 0u, "a 150 ms click moved nothing");
	/* a 2.3 s hold: 300 ms to become one, then 2 s of travel = one stem */
	hold = false;
	for (t = 0; t <= 2300u; t += 5u) {
		const bool h = st_mash_gest_rocker(&g, 1, 5000u + t);

		if (h) {
			CHECK(!hold && t >= ST_MASH_ROCKER_HOLD_MS && t < ST_MASH_ROCKER_HOLD_MS + 10u,
			      "it became a hold once, %u ms in", t);
			hold = true;
		}
		pos = st_mash_gest_pos(&g, 5000u + t);
	}
	CHECK(hold, "a held rocker is a hold");
	CHECK(pos >= 254u && pos <= 258u, "two seconds held is one stem (%u)", pos);
	(void)st_mash_gest_rocker(&g, 0, 7305u);
	now = 7310u;
	CHECK(gest_rest(&g, 1700u, &now) == ST_MASH_POS_ONE,
	      "let go a hair early or a hair late: it rests on the stem's own boundary, exactly");

	/* ---- st84: THE STEM IN FLIGHT FINISHES ---- */
	/* let go a third of the way into the second stem: it goes on, alone */
	pos = gest_hold(&g, 1, 300u + 700u, &now);
	CHECK(pos >= 256u + 85u && pos <= 256u + 94u, "0.7 s into the second stem (%u)", pos);
	{
		uint32_t last = pos, back = 0u, p2;

		for (i = 0; i < 400u; i++) {
			p2 = gest_rest(&g, 0u, &now);
			if (p2 < last) {
				back++;
			}
			last = p2;
		}
		CHECK(back == 0u && last == 2u * ST_MASH_POS_ONE,
		      "let go there: the stem finishes its crossing at the same pace and stops (%u)", last);
		CHECK(gest_rest(&g, 3000u, &now) == 2u * ST_MASH_POS_ONE, "and stays");
	}
	/* a stem only just started goes back */
	pos = gest_hold(&g, 1, 300u + 250u, &now);
	CHECK(pos > 512u && pos < 512u + ST_MASH_COMMIT, "a quarter of a second into the third stem (%u)", pos);
	CHECK(gest_rest(&g, 1000u, &now) == 2u * ST_MASH_POS_ONE,
	      "let go that soon: the stem goes back to where it was");
	/* down: the same, the other way */
	pos = gest_hold(&g, -1, 300u + 1000u, &now);
	CHECK(pos + 120u <= 512u && pos + 136u >= 512u, "the rocker down moves it back (%u from 512)", pos);
	CHECK(gest_rest(&g, 2000u, &now) == ST_MASH_POS_ONE, "let go half way back: that stem finishes going BACK (256)");
	/* held across a boundary it does not stop at it */
	pos = gest_hold(&g, 1, 300u + 3000u, &now);
	CHECK(pos > 256u + 370u && pos < 256u + 400u, "held for three seconds it is half way through the next stem but one (%u)", pos);
	CHECK(gest_rest(&g, 2000u, &now) == 3u * ST_MASH_POS_ONE, "and finishes that one");
	/* turned round in mid-stem */
	(void)gest_hold(&g, 1, 300u + 1000u, &now);             /* 768 + 128 */
	pos = gest_hold(&g, -1, 300u + 500u, &now);             /* ...and back 64, after coasting up 300 ms */
	CHECK(gest_rest(&g, 2500u, &now) == 3u * ST_MASH_POS_ONE,
	      "turned round in the middle of a stem and let go: it finishes the way it was last going (%u)", pos);
	/* wherever it is let go, it comes to rest on a whole number of stems */
	{
		uint32_t bad = 0u;

		st_mash_gest_reset(&g);
		for (i = 0; i < 300u; i++) {
			seed = seed * 1664525u + 1013904223u;
			(void)gest_hold(&g, ((seed >> 16) & 1u) ? 1 : -1, (seed >> 8) % 2600u, &now);
			seed = seed * 1664525u + 1013904223u;
			if (((seed >> 20) & 3u) == 0u) {
				continue;       /* the next press comes before it has come to rest */
			}
			if (gest_rest(&g, 2100u, &now) % ST_MASH_POS_ONE != 0u) {
				bad++;
			}
		}
		CHECK(bad == 0u, "300 presses of every length: it never rests with a stem part way across (%u)", bad);
	}

	/* nobody looks at the rocker (FUNCTION went down): the hold is over */
	st_mash_gest_reset(&g);
	(void)gest_hold(&g, 1, 2300u, &now);
	(void)gest_rest(&g, 500u, &now);
	for (t = 0; t <= 400u; t += 5u) {
		(void)st_mash_gest_rocker(&g, 1, now + t);
		(void)st_mash_gest_pos(&g, now + t);
	}
	pos = st_mash_gest_pos(&g, now + 400u);
	for (t = 405u; t <= 1400u; t += 5u) {
		(void)st_mash_gest_pos(&g, now + t);     /* the housekeeping goes on; the rocker is not read */
	}
	CHECK(pos > 256u && st_mash_gest_pos(&g, now + 1400u) == ST_MASH_POS_ONE,
	      "a rocker nobody is watching does not keep moving it (%u -> %u)",
	      pos, st_mash_gest_pos(&g, now + 1400u));
	now += 2000u;
	/* cancel */
	(void)gest_hold(&g, 1, 300u + 900u, &now);
	st_mash_gest_cancel(&g, now);
	for (t = 0; t <= 9000u; t += 5u) {
		pos = st_mash_gest_pos(&g, now + t);
	}
	CHECK(pos == 0u, "a cancel walks it all the way home, whatever was in flight (%u)", pos);
	/* never past the ends */
	st_mash_gest_reset(&g);
	for (t = 0; t <= 12000u; t += 5u) {
		(void)st_mash_gest_rocker(&g, 1, 40000u + t);
		pos = st_mash_gest_pos(&g, 40000u + t);
	}
	CHECK(pos == ST_MASH_POS_MAX, "held up for ever: the end, and no further (%u)", pos);
}

static void test_ring_generation(void)
{
	st_stem_mbox_t mb;
	uint32_t slot, s, seen = 0u;
	uint32_t first, n;

	CASE("the ring's generation: nothing read for one song is ever a sector of another");
	st_stem_mbox_init(&mb, 0u);
	for (s = 1; s < SLOTS; s++) {
		st_stem_mbox_publish_ready(&mb, s, s % SLOTS);
	}
	CHECK(st_stem_mbox_generation(&mb) == 0u, "a ring starts at generation zero");
	CHECK(st_stem_mbox_peek(&mb, 3u) && st_stem_mbox_try_acquire(&mb, 3u, &slot), "and holds what it was given");
	{
		const uint32_t old = st_stem_mbox_generation(&mb);

		st_stem_mbox_switch_source(&mb, 40u);
		CHECK(st_stem_mbox_generation(&mb) != old, "a switch moves the generation");
		for (s = 0; s < 4u * SLOTS; s++) {
			if (st_stem_mbox_peek(&mb, s) || st_stem_mbox_try_acquire(&mb, s, &slot)) {
				seen++;
			}
		}
		CHECK(seen == 0u, "after it nothing the ring held can be seen or acquired (%u)", seen);
		CHECK(st_stem_mbox_producer_requested_sector(&mb) == 40u, "and the new place is what is asked for");
		/* a read that was in flight for the old song lands late */
		st_stem_mbox_publish_ready_gen(&mb, 40u, 40u % SLOTS, old);
		CHECK(!st_stem_mbox_peek(&mb, 40u) && !st_stem_mbox_try_acquire(&mb, 40u, &slot),
		      "a read made for the old song, published late, is NOT sector 40 of the new one");
		CHECK(st_stem_mbox_producer_next_run(&mb, 1000u, REFILL, &first, &slot, &n) && first == 40u,
		      "and the producer still sees sector 40 as missing, and fetches it");
		st_stem_mbox_publish_ready_gen(&mb, 40u, 40u % SLOTS, st_stem_mbox_generation(&mb));
		CHECK(st_stem_mbox_peek(&mb, 40u) && st_stem_mbox_try_acquire(&mb, 40u, &slot),
		      "read for the new song, it is");
	}
	/* generations do not collide for as long as a slot can live */
	{
		uint32_t g0 = st_stem_mbox_generation(&mb), i, same = 0u;

		for (i = 0; i < ST_STEM_MBOX_GENS - 1u; i++) {
			st_stem_mbox_switch_source(&mb, 0u);
			if (st_stem_mbox_generation(&mb) == g0) {
				same++;
			}
		}
		CHECK(same == 0u, "%u switches never come back to a generation", ST_STEM_MBOX_GENS - 1u);
	}
}

/* The st82 sequence and the st83 one, with nothing armed, are the same
 * machine: every sample, every position, every request. */
static uint64_t run_plain(bool hooks, uint32_t *pos_out, uint32_t *reads_out)
{
	uint32_t i;

	songs_default();
	machine_init(0u);
	C.hooks = hooks;
	step(400u);
	C.rate_q16 = 69433u;                     /* +1 st */
	step(300u);
	C.loop_active = true;
	C.lp_lo = S[TRANSPORT].song_frame + 3000u;
	C.lp_hi = C.lp_lo + 24000u;
	step(900u);
	C.reverse_req = 2u + 1u;
	step(200u);
	C.lp_hi = C.lp_lo + 12000u;              /* resize */
	step(300u);
	C.rate_q16 = 32768u;                     /* half speed */
	step(300u);
	C.reverse_req = 2u + 1u;
	step(100u);
	C.hand = true;                           /* a hand: back, rest, forward */
	C.xdir = -1;
	C.rate_q16 = 90000u;
	step(120u);
	C.rate_q16 = 0u;
	step(20u);
	C.xdir = 1;
	C.rate_q16 = 110000u;
	step(150u);
	C.hand = false;
	C.rate_q16 = ST_RS_ONE;
	C.loop_active = false;
	C.exit_req = true;
	step(400u);
	for (i = 0; i < NS; i++) {
		pos_out[i] = S[i].song_frame;
	}
	*reads_out = ST.reads;
	return O.hash;
}

static void test_inactive_is_identical(void)
{
	uint32_t p0[NS], p1[NS], r0, r1, k;
	const uint64_t h0 = run_plain(false, p0, &r0);
	const uint64_t out0 = O.out_frames;
	const uint64_t h1 = run_plain(true, p1, &r1);

	CASE("with no transition armed the st83 machine IS the st82 machine: every sample, every head, every read");
	CHECK(h0 == h1, "pitch, a loop, a resize, a reversed stem, half speed and a hand on the tape: "
	      "the rendered audio is bit-identical (%llx vs %llx)", (unsigned long long)h0,
	      (unsigned long long)h1);
	CHECK(O.out_frames == out0 && out0 > 500000u, "over the same %llu frames", (unsigned long long)out0);
	for (k = 0; k < NS; k++) {
		CHECK(p0[k] == p1[k], "head %u ends on the same frame (%u vs %u)", k, p0[k], p1[k]);
	}
	CHECK(r0 == r1, "and storage was asked for the same reads (%u vs %u)", r0, r1);
	CHECK(O.multi_runs == 0u, "the many-rates walk never ran (%u)", O.multi_runs);
	CHECK(!M.active && XF.mask == 0u, "and no stem went near the transition filter");
	check_clean("plain");
}

static void test_forward(void)
{
	static const uint8_t order[4] = ST_MASH_ORDER_INIT;
	uint32_t i, k;
	uint32_t rate_clock_before, rate_after;

	CASE("forward: one stem at a time onto the incoming song, each switched in silence, each on the map");
	songs_default();
	machine_init(0u);
	step(2000u);                             /* 10.7 s in */
	CHECK(arm(1u) == ST_MASH_OK, "armed");
	step(2u);
	CHECK(M.active && lanes_on(M.home) == 0xFu && M.d.arms == 1u, "armed: every lane still on the outgoing song");
	CHECK(O.multi_runs == 0u && ST.reads_stem[0] > 0u, "and arming read nothing and rendered nothing new");
	{
		const uint32_t reads0 = ST.reads;

		step(200u);
		CHECK(O.heard_song[0][1] + O.heard_song[1][1] + O.heard_song[2][1] + O.heard_song[3][1] == 0u,
		      "nothing of the incoming song is heard until a stem is moved");
		(void)reads0;
	}
	for (i = 0; i < 4u; i++) {
		const uint32_t lane = order[i];
		const uint32_t sw0 = M.d.switches;

		move_to(i * 256u + 127u);
		CHECK(M.lane_deck[lane] == M.home && M.d.switches == sw0,
		      "step %u: up to the middle, lane %u is still on the outgoing song", i, lane);
		move_to(i * 256u + 256u);
		settle();
		CHECK(M.lane_deck[lane] == st_mash_incoming(&M) && M.d.switches == sw0 + 1u,
		      "step %u: past it, lane %u -- and only lane %u -- is on the incoming song (%x)",
		      i, lane, lane, lanes_on(st_mash_incoming(&M)));
		CHECK(M.open[lane] == ST_MASH_OPEN_FULL, "and open again (%u)", M.open[lane]);
		for (k = 0; k < NS; k++) {
			const bool should = st_mash_step_of(k) <= i;

			CHECK((M.lane_deck[k] == st_mash_incoming(&M)) == should,
			      "step %u: lane %u is on the %s song", i, k, should ? "incoming" : "outgoing");
		}
		step(300u);                      /* and stay there a while */
	}
	check_clean("forward");
	check_no_dropouts("forward");
	CHECK(M.d.resyncs == 0u, "every lane landed ON the map when it was switched: none had to be put there afterwards (%u)", M.d.resyncs);
	CHECK(D.pos_repairs == 0u, "and no lane of the clock's song ever had to be pulled back to the master (%u)", D.pos_repairs);
	CHECK(M.clock == st_mash_incoming(&M) && M.d.flips == 1u,
	      "when the last stem crossed, the clock went with it (%u flip)", M.d.flips);
	CHECK(st_mash_settled_on(&M, st_mash_incoming(&M)), "settled on the incoming song");
	for (k = 0; k < NS; k++) {
		CHECK(O.heard_song[k][0] > 0u && O.heard_song[k][1] > 0u, "lane %u was heard from both songs", k);
	}

	/* completion: nothing moves, nothing changes speed */
	rate_clock_before = st_mash_rate_of(ST_RS_ONE, st_mash_mul_clock(&M));
	{
		uint32_t p_before = S[TRANSPORT].song_frame;
		const uint64_t src0 = O.src[TRANSPORT];

		C.ctl_deck = st_mash_incoming(&M);
		C.finish_req = 1u;
		step(1u);
		CHECK(!M.active && M.d.completes == 1u, "completed");
		CHECK(M.home == 1u && song_of_block(S[0].song_start_block) == 1u, "the incoming song is the song");
		rate_after = st_mash_rate_of(ST_RS_ONE, st_mash_mul_clock(&M));
		CHECK(rate_after == rate_clock_before && M.mul_q16[M.home] != ST_RS_ONE,
		      "at the speed the match gave it -- no jump of tempo or pitch (%u -> %u)",
		      rate_clock_before, rate_after);
		CHECK(S[TRANSPORT].song_frame - p_before == (uint32_t)(O.src[TRANSPORT] - src0),
		      "and the head went on from where it was");
		for (k = 0; k < NS; k++) {
			CHECK(!S[k].foreign, "lane %u is an ordinary lane again", k);
		}
	}
	step(1000u);
	check_clean("after completion");
	check_no_dropouts("after completion");
	CHECK(O.unity_runs < O.runs, "the matched song plays off unity, as a pitched song does");
	/* the performer's reset */
	C.mul_reset_req = true;
	step(2u);
	CHECK(M.mul_q16[M.home] == ST_RS_ONE, "the performer's reset puts the song back at its own tempo");
	step(300u);
	check_clean("after the reset");
}

static void test_backward_and_cancel(void)
{
	uint32_t k;

	CASE("backward: a stem that goes back, goes back to where its song has got to");
	songs_default();
	machine_init(0u);
	step(1500u);
	CHECK(arm(1u) == ST_MASH_OK, "armed");
	move_to(512u);                           /* drums and bass across */
	settle();
	CHECK(lanes_on(st_mash_incoming(&M)) == ((1u << 1) | (1u << 2)), "drums and bass on the incoming song (%x)",
	      lanes_on(st_mash_incoming(&M)));
	step(4000u);                             /* 21 s of mashup */
	{
		const uint32_t clock_before = S[TRANSPORT].song_frame;

		move_to(256u);                   /* bass comes back */
		settle();
		CHECK(M.lane_deck[2] == M.home, "bass is back on the outgoing song");
		CHECK(S[2].song_frame == S[TRANSPORT].song_frame && FRAC[2] == FRAC[TRANSPORT],
		      "at the master's own frame -- where the song is NOW (%u), not where bass left it",
		      S[2].song_frame);
		CHECK(S[TRANSPORT].song_frame > clock_before, "and the song has not stopped for it");
	}
	step(500u);
	move_to(512u);                           /* and across again */
	settle();
	{
		const int64_t xm = st_mash_spell(S[TRANSPORT].song_frame, FRAC[TRANSPORT], 1);
		const int64_t want = st_mash_map_q16(&M.map, M.lane_deck[2], xm);
		const int64_t have = st_mash_spell(S[2].song_frame, FRAC[2], 1);
		const int64_t e = (want > have) ? (want - have) : (have - want);

		CHECK(M.lane_deck[2] == st_mash_incoming(&M) && e < 65536,
		      "bass crosses again and lands where the incoming song has got to (%d/65536)", (int)e);
		CHECK(S[2].song_frame == S[1].song_frame && FRAC[2] == FRAC[1],
		      "which is exactly where the drums are");
	}
	check_clean("backward");
	check_no_dropouts("backward");
	CHECK(D.pos_repairs == 0u && M.d.resyncs == 0u, "going back and across again, every landing was exact: "
	      "nothing repaired (%u), nothing re-placed (%u)", D.pos_repairs, M.d.resyncs);

	CASE("cancel: all the way home, every stem back on the outgoing song, nothing changed hands");
	move_to(700u);                           /* part way into instruments */
	step(200u);
	move_to(0u);                             /* the cancel's walk */
	settle();
	CHECK(lanes_on(M.home) == 0xFu, "every lane is back on the outgoing song (%x)", lanes_on(M.home));
	CHECK(st_mash_settled_on(&M, M.home), "open, and the clock is the outgoing song's");
	C.finish_req = 2u;
	step(1u);
	CHECK(!M.active && M.d.cancels == 1u && M.d.completes == 0u, "cancelled");
	CHECK(M.home == 0u && M.mul_q16[0] == ST_RS_ONE, "the song and its tempo are what they were");
	for (k = 0; k < NS; k++) {
		CHECK(song_of_block(S[k].song_start_block) == 0u && !S[k].foreign &&
		      S[k].song_frame == S[TRANSPORT].song_frame, "lane %u: the outgoing song, on the master", k);
	}
	step(600u);
	CHECK(O.unity_runs > 0u, "and ordinary playback is back on its unity path");
	check_clean("cancel");
	check_no_dropouts("cancel");
	/* A POSITION THAT IS THROWN, not walked: the engine does not trust the
	 * performer's hand to be slow. The stem closes at its own pace, is
	 * silent for a block, and only then is switched. */
	CHECK(arm(1u) == ST_MASH_OK, "armed again");
	C.pos_req = 256u;
	step(1u);
	CHECK(M.lane_deck[1] == M.home && M.open[1] != 0u, "a position thrown across a stem: the drums are not switched while they sound (%u)",
	      M.open[1]);
	step(40u);
	settle();
	CHECK(M.lane_deck[1] == st_mash_incoming(&M) && O.switch_audible == 0u, "they close first, and are switched silent");
	C.pos_req = 0u;
	step(1u);
	CHECK(M.lane_deck[1] != M.home, "and thrown back: the same");
	step(40u);
	settle();
	CHECK(lanes_on(M.home) == 0xFu && O.switch_audible == 0u, "home, never switched where it could be heard");
	C.finish_req = 2u;
	step(2u);
	CHECK(!M.active, "cancelled again");
	check_clean("a thrown position");
	/* a finish that is asked for too early is not done */
	CHECK(arm(1u) == ST_MASH_OK, "armed a third time");
	move_to(300u);
	C.finish_req = 1u;
	step(5u);
	CHECK(M.active && C.finish_req == 1u, "a completion asked for part way across waits");
	C.finish_req = 0u;
}

static void test_sustained(void)
{
	uint32_t half;
	static const uint32_t rates[4] = { 65536u, 69433u, 58386u, 32768u };

	CASE("a sustained mashup: two stems of each song for minutes, at four speeds, and not a frame of drift");
	for (half = 0; half < 4u; half++) {
		songs_default();
		/* long songs: 6 minutes */
		SONG[0].g.frames = SONG[1].g.frames = 17280000u;
		song_make(0u, 1000u, 17280000u, BPMQ(120.0), 4800u, 0u);
		song_make(1u, 400000u, 17280000u, BPMQ(126.0), 12345u, 1u);
		machine_init(0u);
		C.rate_q16 = rates[half];
		step(800u);
		CHECK(arm(1u) == ST_MASH_OK, "armed");
		move_to(512u);
		settle();
		{
			const uint32_t rs0 = M.d.resyncs;
			uint32_t k;

			memset(O.cont_break, 0, sizeof(O.cont_break));
			memset(O.cont_corner, 0, sizeof(O.cont_corner));
			O.cont_worst = 0;
			O.multi_runs = O.pair_runs = 0u;
			step(30000u);            /* 160 s */
			CHECK(M.d.resyncs == rs0, "rate %u: 160 s and no lane was ever re-placed (%u)",
			      rates[half], M.d.resyncs - rs0);
			/* st84: what a click is made of */
			CHECK(O.lost == 0u && O.short_blocks == 0u && O.stalls == 0u && !EOF_SEEN,
			      "rate %u: every block rendered all of its 256 frames (%llu lost in %u blocks, %u stalls)",
			      rates[half], (unsigned long long)O.lost, O.short_blocks, O.stalls);
			for (k = 0; k < NS; k++) {
				const uint32_t r = st_mash_rate_of(rates[half], M.mul_q16[M.lane_deck[k]]);

				if (r <= ST_RS_ONE) {
					CHECK(O.cont_break[k] == 0u,
					      "rate %u, lane %u: 7.7 million frames, each from exactly one rate-step after the last (%u were not, worst %lld/65536)",
					      rates[half], k, O.cont_break[k], (long long)O.cont_worst);
				} else {
					/* above 1x st82's own resampler comes up one
					 * source frame short at some sector ends (a
					 * run that ends on the last frame of a group
					 * with two steps due takes one), for any
					 * song, about once a second: st_resample.h.
					 * Nothing else. */
					CHECK(O.cont_break[k] == O.cont_corner[k],
					      "rate %u, lane %u: above 1x, nothing but the resampler's own one-frame corner (%u steps, %u of them that)",
					      rates[half], k, O.cont_break[k], O.cont_corner[k]);
				}
			}
			CHECK(O.multi_runs > 50000u && O.pair_runs == O.multi_runs,
			      "rate %u: every one of %u two-song runs took the two-cursor walk (%u)",
			      rates[half], O.multi_runs, O.pair_runs);
		}
		if (st_mash_rate_of(rates[half], M.mul_q16[0]) <= ST_RS_ONE &&
		    st_mash_rate_of(rates[half], M.mul_q16[1]) <= ST_RS_ONE) {
			CHECK(O.err_max_q16 < 6554u, "rate %u: no lane above 1x, and the slaved lanes stayed "
			      "within a tenth of a frame of the map (%u/65536)", rates[half], O.err_max_q16);
		} else {
			CHECK(O.err_max_q16 < 65536u + 6554u, "rate %u: above 1x, never more than the resampler's "
			      "one-frame corner from the map (%u/65536)", rates[half], O.err_max_q16);
		}
		{
			/* the two songs' beats are still together: the incoming
			 * lane is where the map of the clock is, and the map is
			 * bar on bar */
			const double bars_a = ((double)S[TRANSPORT].song_frame - M.map.anchor[0]) / 96000.0;
			const double bars_b = ((double)S[1].song_frame - M.map.anchor[1]) /
					      (4.0 * 48000.0 * 60.0 / 126.0);

			CHECK(bars_a - bars_b < 0.0005 && bars_b - bars_a < 0.0005,
			      "rate %u: %.4f bars of one song, %.4f of the other", rates[half], bars_a, bars_b);
		}
		check_clean("sustained");
		check_no_dropouts("sustained");
	}
}

static void test_loops(void)
{
	static const uint32_t rates[3] = { 65536u, 69433u, 46341u };
	uint32_t r, k;

	CASE("a loop in a mashup: every lane inside its own window, lap after lap, and the anchor does not move");
	for (r = 0; r < 3u; r++) {
		uint32_t lo, hi, lo_b, hi_b, laps0;

		songs_default();
		machine_init(0u);
		C.rate_q16 = rates[r];
		step(1200u);
		CHECK(arm(1u) == ST_MASH_OK, "armed");
		move_to(512u);
		settle();
		lo = S[TRANSPORT].song_frame + 5000u;
		hi = lo + 96000u;                /* a bar */
		C.loop_active = true;
		C.lp_lo = lo;
		C.lp_hi = hi;
		lo_b = st_mash_map_frame(&M.map, 1u, lo, SONG[1].g.frames);
		hi_b = st_mash_map_frame(&M.map, 1u, hi, SONG[1].g.frames);
		step(600u);                      /* into it */
		memset(O.win_out, 0, sizeof(O.win_out));
		laps0 = O.wraps;
		step(8000u);
		CHECK(O.wraps - laps0 >= 8u, "rate %u: it lapped (%u)", rates[r], O.wraps - laps0);
		for (k = 0; k < NS; k++) {
			CHECK(O.win_out[k] == 0u, "rate %u: lane %u rendered %u frames outside its window",
			      rates[r], k, O.win_out[k]);
		}
		CHECK(S[TRANSPORT].song_frame >= lo && S[TRANSPORT].song_frame < hi,
		      "rate %u: the clock is in [%u, %u) (%u)", rates[r], lo, hi, S[TRANSPORT].song_frame);
		CHECK(S[1].song_frame + 2u >= lo_b && S[1].song_frame < hi_b + 2u,
		      "rate %u: the incoming drums are in the same bar of THEIR song, [%u, %u) (%u)",
		      rates[r], lo_b, hi_b, S[1].song_frame);
		/* the resize walk of st82: 1 -> 1/2 -> 1/4 -> 1/8 -> 1/4 -> 1/2 -> 1 */
		{
			static const uint32_t lens[7] = { 96000u, 48000u, 24000u, 12000u, 24000u, 48000u, 96000u };
			uint32_t i;

			for (i = 0; i < 7u; i++) {
				C.lp_hi = lo + lens[i];
				step(700u);
				CHECK(S[TRANSPORT].song_frame >= lo && S[TRANSPORT].song_frame < lo + lens[i],
				      "rate %u, %u frames: the clock is inside, from the SAME start (%u)",
				      rates[r], lens[i], S[TRANSPORT].song_frame);
				CHECK(S[1].song_frame + 2u >= lo_b &&
				      S[1].song_frame < st_mash_map_frame(&M.map, 1u, lo + lens[i], SONG[1].g.frames) + 2u,
				      "rate %u, %u frames: and so are the incoming drums, from THEIR same start (%u)",
				      rates[r], lens[i], S[1].song_frame);
			}
		}
		/* a stem of the incoming song, reversed, inside the loop: it goes
		 * round ITS OWN window, in its own song */
		C.lp_hi = lo + 24000u;
		step(600u);
		memset(O.win_out, 0, sizeof(O.win_out));
		const uint32_t silent_before = O.open_silent[1];

		C.reverse_req = 1u + 1u;
		step(2500u);
		{
			const uint32_t hb = st_mash_map_frame(&M.map, 1u, lo + 24000u, SONG[1].g.frames);

			CHECK(S[1].reverse && S[1].foreign && S[1].song_frame + 2u >= lo_b && S[1].song_frame < hb + 2u,
			      "rate %u: the incoming drums, reversed, lap inside their own window [%u, %u) (%u)",
			      rates[r], lo_b, hb, S[1].song_frame);
			CHECK(O.win_out[1] == 0u, "rate %u: and never left it (%u frames)", rates[r], O.win_out[1]);
			CHECK(song_of_block(S[1].song_start_block) == 1u, "still their own song");
		}
		C.reverse_req = 1u + 1u;
		step(300u);
		/* Each time it goes round, the top of its window is not in the ring
		 * -- this model has no loop pins, and its storage answers once a
		 * block -- so it is silent for what is left of that block. On the
		 * device that landing is what the stem's own pins are for
		 * (main.c: mash_pin_service()), and whether they do it is a thing
		 * to listen for, not something this gate shows. */
		CHECK(O.open_silent_max[1] <= 2u * BLK, "rate %u: never silent for longer than the model's own "
		      "storage takes to answer (%u frames)", rates[r], O.open_silent_max[1]);
		O.open_silent[1] = silent_before;
		O.open_silent_max[1] = 0u;
		C.lp_hi = lo + 96000u;
		step(800u);
		/* move the transition INSIDE the loop */
		move_to(768u);
		settle();
		step(1500u);
		CHECK(lanes_on(1u) == ((1u << 1) | (1u << 2) | (1u << 3)), "a third stem crossed while looping (%x)", lanes_on(1u));
		move_to(256u);
		settle();
		step(1500u);
		/* and out */
		C.loop_active = false;
		C.exit_req = true;
		step(600u);
		CHECK(S[TRANSPORT].song_frame >= hi, "rate %u: released, the song goes on past the loop", rates[r]);
		check_clean("loops");
		check_no_dropouts("loops");
	}
}

static void test_reverse(void)
{
	uint32_t k;

	CASE("a reversed stem in a mashup: of either song; and the last forward stem of the clock's song hands the clock on");
	songs_default();
	machine_init(0u);
	step(3000u);
	CHECK(arm(1u) == ST_MASH_OK, "armed");
	move_to(512u);                           /* drums, bass on B */
	settle();
	step(300u);
	/* reverse a stem of the incoming song */
	{
		const uint32_t p0 = S[1].song_frame;

		C.reverse_req = 1u + 1u;
		step(400u);
		CHECK(S[1].reverse && S[1].foreign && S[1].song_frame < p0,
		      "the incoming drums play backward through THEIR song (%u -> %u)", p0, S[1].song_frame);
		CHECK(song_of_block(S[1].song_start_block) == 1u, "still the incoming song");
		C.reverse_req = 1u + 1u;
		step(3u);
		CHECK(!S[1].reverse && S[1].song_frame == S[2].song_frame && FRAC[1] == FRAC[2],
		      "released, they are back with the bass -- on the map, not where they backed to");
	}
	/* reverse a stem of the outgoing song */
	{
		const uint32_t p0 = S[3].song_frame;

		C.reverse_req = 3u + 1u;
		step(400u);
		CHECK(S[3].reverse && !S[3].foreign && S[3].song_frame < p0, "the outgoing instruments play backward");
		C.reverse_req = 3u + 1u;
		step(3u);
		CHECK(!S[3].reverse && S[3].song_frame == S[TRANSPORT].song_frame, "released, back on the master");
	}
	check_clean("reverse");
	/* a reversed lane crosses with its place carried over */
	C.reverse_req = 3u + 1u;
	step(100u);
	{
		const uint32_t before = S[3].song_frame;

		move_to(768u);
		settle();
		CHECK(S[3].reverse && M.lane_deck[3] == 1u, "a reversed stem can cross: instruments, backward, on the incoming song");
		CHECK(S[3].song_frame < SONG[1].g.frames && before != 0u, "inside it");
		C.reverse_req = 3u + 1u;
		step(3u);
		CHECK(!S[3].reverse && S[3].song_frame == S[1].song_frame, "and released, with the other incoming stems");
	}
	/* three stems on B, vocals on A: reverse the vocals */
	CHECK(TRANSPORT == 0u && M.clock == 0u, "the vocals are the clock's last forward stem");
	{
		const uint32_t ctl_before = pos_ctl();

		C.reverse_req = 0u + 1u;
		step(1u);
		CHECK(M.clock == 1u && M.d.flips == 1u && TRANSPORT == 1u,
		      "reversed: the clock goes to the incoming song, with the drums as master");
		CHECK(S[0].reverse && S[0].foreign, "and the vocals are now the other song's lane");
		{
			const uint32_t ctl_after = pos_ctl();

			CHECK(ctl_after >= ctl_before && ctl_after - ctl_before < 600u,
			      "the place the control counts did not jump (%u -> %u)", ctl_before, ctl_after);
		}
		step(600u);
		C.reverse_req = 0u + 1u;
		step(3u);
		CHECK(!S[0].reverse && S[0].foreign, "released: the vocals are a slaved lane of the outgoing song");
		{
			const int64_t xm = st_mash_spell(S[TRANSPORT].song_frame, FRAC[TRANSPORT], 1);
			const int64_t want = st_mash_map_q16(&M.map, 0u, xm);
			const int64_t have = st_mash_spell(S[0].song_frame, FRAC[0], 1);
			const int64_t e = (want > have) ? (want - have) : (have - want);

			CHECK(e < 65536, "on the map (%d/65536)", (int)e);
		}
	}
	step(800u);
	/* a loop with the clock on the song the control is NOT counting in */
	{
		const uint32_t lo = pos_ctl() + 4000u;
		const uint32_t hi = lo + 48000u;
		uint32_t w0;

		C.loop_active = true;
		C.lp_lo = lo;
		C.lp_hi = hi;
		step(500u);
		w0 = O.wraps;
		memset(O.win_out, 0, sizeof(O.win_out));
		step(4000u);
		CHECK(O.wraps - w0 >= 4u, "a loop set in the outgoing song's frames laps with the clock on the incoming song (%u)",
		      O.wraps - w0);
		CHECK(pos_ctl() + 2u >= lo && pos_ctl() < hi + 2u, "and the control sees its position inside its own window (%u in [%u, %u))",
		      pos_ctl(), lo, hi);
		for (k = 0; k < NS; k++) {
			CHECK(O.win_out[k] == 0u, "lane %u stayed in its window (%u)", k, O.win_out[k]);
		}
		C.loop_active = false;
		C.exit_req = true;
		step(300u);
	}
	/* and all the way back: the clock comes home */
	move_to(0u);
	settle();
	CHECK(M.clock == M.home && lanes_on(M.home) == 0xFu && M.d.flips == 2u,
	      "walked home, the clock is the outgoing song's again (%u flips)", M.d.flips);
	check_clean("reverse and flip");
	check_dropouts_brief("reverse and flip");
}

static void test_hand(void)
{
	uint32_t i, k;
	uint32_t seed = 12345u;

	CASE("a hand on the tape in a mashup: backward, at rest, fast forward -- both songs under it, both on the map");
	songs_default();
	machine_init(0u);
	step(6000u);
	CHECK(arm(1u) == ST_MASH_OK, "armed");
	move_to(512u);
	settle();
	C.hand = true;
	{
		const uint32_t a0 = S[TRANSPORT].song_frame, b0 = S[1].song_frame;

		C.xdir = -1;
		C.rate_q16 = 98304u;             /* 1.5x back */
		step(600u);
		CHECK(S[TRANSPORT].song_frame < a0 && S[1].song_frame < b0,
		      "the shuttle backward takes both songs back (%u, %u)", a0 - S[TRANSPORT].song_frame,
		      b0 - S[1].song_frame);
		CHECK(M.d.turns >= 1u, "the incoming lanes turned with the clock (%u)", M.d.turns);
		{
			const double da = (double)(a0 - S[TRANSPORT].song_frame);
			const double db = (double)(b0 - S[1].song_frame);

			CHECK(db / da > 0.951 && db / da < 0.954, "in the ratio of their tempos (%.4f, want %.4f)",
			      db / da, 120.0 / 126.0);
		}
		C.rate_q16 = 0u;                 /* at rest */
		{
			const uint32_t ra = S[TRANSPORT].song_frame, rb = S[1].song_frame;

			step(100u);
			CHECK(S[TRANSPORT].song_frame == ra && S[1].song_frame == rb, "at rest neither song moves");
		}
		C.xdir = 1;
		C.rate_q16 = 131072u;            /* 2x forward */
		step(400u);
		CHECK(S[TRANSPORT].song_frame > a0 - 1000u || S[TRANSPORT].song_frame > 0u, "forward again");
	}
	/* strokes */
	for (i = 0; i < 400u; i++) {
		seed = seed * 1664525u + 1013904223u;
		C.xdir = ((seed >> 16) & 1u) ? 1 : -1;
		C.rate_q16 = (seed >> 8) % 131072u;
		if (((seed >> 20) & 7u) == 0u) {
			C.rate_q16 = 0u;
		}
		step(1u + ((seed >> 24) & 15u));
	}
	C.hand = false;
	C.rate_q16 = ST_RS_ONE;
	C.xdir = 1;
	step(400u);
	check_clean("hand");
	check_dropouts_brief("hand");
	CHECK(O.open_silent[1] + O.open_silent[2] < O.out_frames / 100u,
	      "and all told the incoming stems were silent for under 1%% of it (%u of %llu frames)",
	      O.open_silent[1] + O.open_silent[2], (unsigned long long)O.out_frames);
	/* a hand inside a loop, in a mashup */
	{
		const uint32_t lo = S[TRANSPORT].song_frame + 3000u, hi = lo + 24000u;

		C.loop_active = true;
		C.lp_lo = lo;
		C.lp_hi = hi;
		step(400u);
		memset(O.win_out, 0, sizeof(O.win_out));
		C.hand = true;
		for (i = 0; i < 300u; i++) {
			seed = seed * 1664525u + 1013904223u;
			C.xdir = ((seed >> 16) & 1u) ? 1 : -1;
			C.rate_q16 = 20000u + (seed >> 8) % 100000u;
			step(2u + ((seed >> 24) & 31u));
		}
		C.hand = false;
		C.rate_q16 = ST_RS_ONE;
		C.xdir = 1;
		step(300u);
		CHECK(S[TRANSPORT].song_frame >= lo && S[TRANSPORT].song_frame < hi, "a hand in a loop in a mashup: the clock is still in the loop");
		for (k = 0; k < NS; k++) {
			CHECK(O.win_out[k] == 0u, "lane %u stayed in its window under the hand (%u)", k, O.win_out[k]);
		}
		C.loop_active = false;
		C.exit_req = true;
		step(100u);
	}
	check_clean("hand in a loop");
}

/* st_sscr_cmd(), as the control thread would have built it. */
static uint32_t sscr_word(uint32_t stem, uint32_t seq, int32_t disp)
{
	return ST_SSCR_CMD_ON | ((stem << ST_SSCR_CMD_STEM_SHIFT) & ST_SSCR_CMD_STEM_MASK) |
	       ((seq << ST_SSCR_CMD_SEQ_SHIFT) & ST_SSCR_CMD_SEQ_MASK) |
	       ((uint32_t)(uint16_t)(int16_t)disp << ST_SSCR_CMD_DISP_SHIFT);
}

/* A fader worked back and forth: `amp` counts either side of where it was
 * taken, once every `period` blocks. */
static void strokes(uint32_t stem, uint32_t seq, uint32_t blocks, int32_t amp, uint32_t period)
{
	uint32_t i;

	for (i = 0; i < blocks && !EOF_SEEN; i++) {
		const uint32_t ph = (i % period) * 4u;
		const int32_t q = (int32_t)(ph / period);                /* 0..3 */
		const int32_t t = (int32_t)(ph % period);                /* 0..period-1 */
		const int32_t up = (amp * t) / (int32_t)period;
		const int32_t disp = (q == 0) ? up : (q == 1) ? (amp - up) : (q == 2) ? -up
										      : (up - amp);

		C.sscr_cmd = sscr_word(stem, seq, disp);
		step(1u);
	}
}

static void scr_fresh(void)
{
	memset(&O, 0, sizeof(O));
}

static void check_voice(const char *what, uint32_t song)
{
	CHECK(O.scr_heard > 20000u, "%s: the stem was heard under the hand (%llu frames)", what,
	      (unsigned long long)O.scr_heard);
	CHECK(O.scr_wrong_song == 0u && O.scr_heard_song[song] == O.scr_heard,
	      "%s: and every frame of it was song %u's tape of that stem (%u were not)", what, song,
	      O.scr_wrong_song);
	CHECK(O.scr_wrong_place == 0u, "%s: from under the head (%u were not)", what,
	      O.scr_wrong_place);
	CHECK(O.scr_out == 0u, "%s: and the head never left where it may stand (%u)", what, O.scr_out);
}

static void check_others(const char *what, uint32_t under)
{
	uint32_t k;

	check_clean(what);
	for (k = 0; k < NS; k++) {
		if (k != under) {
			CHECK(O.open_silent[k] == 0u, "%s: lane %u went on playing (%u silent frames)",
			      what, k, O.open_silent[k]);
		}
	}
}

static void let_go(const char *what)
{
	C.sscr_cmd = 0u;
	step(300u);
	CHECK(!st_sscr_busy(&V) && st_sscr_absent(&V) == 0u, "%s: let go, the stem is back with its song",
	      what);
	scr_fresh();
	step(400u);
	check_clean(what);
	check_no_dropouts(what);
}

static void test_stem_hand(void)
{
	CASE("a hand on ONE stem in a mashup: its own song's tape under it, the others untouched, back on the map when let go");
	songs_default();
	machine_init(0u);
	step(6000u);
	CHECK(arm(1u) == ST_MASH_OK, "armed");
	move_to(512u);
	settle();
	step(200u);
	CHECK(lanes_on(1u) == 0x6u && S[1].foreign && S[2].foreign && !S[0].foreign && !S[3].foreign,
	      "drums and bass are the incoming song's, vocals and instruments the outgoing one's");

	/* ---- a stem of the INCOMING song ---- */
	{
		const uint32_t there = S[1].song_frame, clock = S[TRANSPORT].song_frame;
		const uint32_t far = (there > clock) ? (there - clock) : (clock - there);

		scr_fresh();
		C.sscr_cmd = sscr_word(1u, 1u, 0);
		step(1u);
		CHECK(far > 500000u, "(the two songs are %u frames apart, so which tape it is can be told)", far);
		CHECK(V.lane == 1, "the drums are under the hand");
		CHECK(V.pos + 2u * BLK > there && V.pos < there + 2u * BLK,
		      "the hand comes down where the INCOMING song is (%u; that song is at %u, the clock at %u)",
		      V.pos, there, clock);
		strokes(1u, 1u, 600u, 300, 40u);
		check_voice("drums, incoming", 1u);
		CHECK(V.pos + 4000u > there && V.pos < there + 4000u,
		      "it is still where the hand took it, give or take the stroke (%u, taken at %u)", V.pos, there);
		check_others("drums under the hand", 1u);
		CHECK(O.heard_song[2][1] > 0u && O.heard_song[0][0] > 0u && O.heard_song[3][0] > 0u,
		      "bass from the incoming song, vocals and instruments from the outgoing one, all the while");
		let_go("drums let go");
		CHECK(O.heard_song[1][1] > 90000u, "and the drums are the incoming song's again (%llu frames)",
		      (unsigned long long)O.heard_song[1][1]);
	}

	/* ---- a stem of the OUTGOING song ---- */
	{
		const uint32_t clock = S[TRANSPORT].song_frame;

		scr_fresh();
		C.sscr_cmd = sscr_word(0u, 2u, 0);
		step(1u);
		CHECK(V.lane == 0 && V.pos + 2u * BLK > clock && V.pos < clock + 2u * BLK,
		      "the vocals are taken where the outgoing song is (%u, clock %u)", V.pos, clock);
		strokes(0u, 2u, 600u, 300, 40u);
		check_voice("vocals, outgoing", 0u);
		check_others("vocals under the hand", 0u);
		let_go("vocals let go");
	}

	/* ---- inside a loop: the hand stays inside ITS song's copy of it ---- */
	{
		const uint32_t lo = S[TRANSPORT].song_frame + 3000u, hi = lo + 24000u;
		uint32_t fl = 0u, fh = 0u, i, pmin = UINT32_MAX, pmax = 0u;

		C.loop_active = true;
		C.lp_lo = lo;
		C.lp_hi = hi;
		step(600u);
		CHECK(st_mash_window(&M, M.lane_deck[2], CTL, true, lo, hi, &fl, &fh) && fh > fl + 20000u,
		      "(the loop, in the incoming song's frames: %u..%u)", fl, fh);
		CHECK(S[2].song_frame >= fl && S[2].song_frame < fh, "the bass is inside it");
		scr_fresh();
		/* thrown forward by more than the loop is long, then back by twice that */
		for (i = 0; i < 500u; i++) {
			const int32_t d = (i < 250u) ? (int32_t)(i * 24u) : (int32_t)(6000 - (int32_t)(i - 250u) * 48);

			C.sscr_cmd = sscr_word(2u, 3u, d);
			step(1u);
			if (V.lane == 2) {
				pmin = (V.pos < pmin) ? V.pos : pmin;
				pmax = (V.pos > pmax) ? V.pos : pmax;
			}
		}
		CHECK(pmin >= fl && pmax + 2u <= fh, "thrown past both ends, the head stays in the incoming song's loop (%u..%u in %u..%u)",
		      pmin, pmax, fl, fh);
		CHECK(pmax + 4u >= fh && pmin == fl, "and it reached both ends of it (%u..%u in %u..%u)", pmin, pmax, fl, fh);
		check_voice("bass in a loop", 1u);
		check_others("bass under the hand in a loop", 2u);
		let_go("bass let go in the loop");
		CHECK(S[2].song_frame >= fl && S[2].song_frame < fh && S[TRANSPORT].song_frame >= lo &&
		      S[TRANSPORT].song_frame < hi, "both songs are still going round the loop");
		C.loop_active = false;
		C.exit_req = true;
		step(200u);
	}

	/* ---- the stem changes song UNDER the hand ---- */
	{
		C.sscr_cmd = sscr_word(3u, 4u, 0);
		step(1u);
		CHECK(V.lane == 3 && !S[3].foreign, "the instruments, still the outgoing song's, are taken");
		strokes(3u, 4u, 200u, 300, 40u);
		C.sscr_cmd = sscr_word(3u, 4u, 0);
		scr_fresh();
		move_to(768u);
		settle();
		CHECK(M.lane_deck[3] == 1u && S[3].foreign, "moved across under the hand: the instruments are the incoming song's");
		CHECK(O.switch_audible == 0u, "the change was made in silence");
		CHECK(V.lane == 3, "and the hand still has them");
		CHECK(M.lane_wait[3] == 0u && M.open[3] == ST_MASH_OPEN_FULL,
		      "the stem opens again under the hand (waiting %u, opening %u)", M.lane_wait[3], M.open[3]);
		{
			const uint32_t there = S[3].song_frame;
			const uint32_t d = (V.pos > there) ? (V.pos - there) : (there - V.pos);

			CHECK(d < 200000u, "the hand is on the INCOMING song's tape now (%u; that song is at %u)", V.pos, there);
		}
		scr_fresh();
		strokes(3u, 4u, 600u, 300, 40u);
		check_voice("instruments, after the change", 1u);
		check_others("instruments changed song under the hand", 3u);
		/* ... and back again, still held */
		C.sscr_cmd = sscr_word(3u, 4u, 0);
		scr_fresh();
		move_to(512u);
		settle();
		CHECK(M.lane_deck[3] == 0u && !S[3].foreign && V.lane == 3 && M.open[3] == ST_MASH_OPEN_FULL,
		      "taken back to the outgoing song under the hand, and open (deck %u, opening %u)",
		      M.lane_deck[3], M.open[3]);
		scr_fresh();
		strokes(3u, 4u, 600u, 300, 40u);
		check_voice("instruments, back again", 0u);
		check_others("instruments back under the hand", 3u);
		let_go("instruments let go");
	}

	/* ---- and the transition is finished as usual ---- */
	move_to(ST_MASH_POS_MAX);
	settle();
	C.finish_req = 1u;
	step(100u);
	CHECK(!M.active, "completed");
	scr_fresh();
	C.sscr_cmd = sscr_word(1u, 5u, 0);
	strokes(1u, 5u, 300u, 300, 40u);
	check_voice("drums, after completion", 1u);
	let_go("after completion");
}


/* ================================================= st84: the two-cursor walk */

static uint32_t xr_state = 0x1234567u;
static uint32_t xr(void)
{
	xr_state ^= xr_state << 13;
	xr_state ^= xr_state >> 17;
	xr_state ^= xr_state << 5;
	return xr_state;
}

/* A whole performance, rendered with one walk or the other. */
static uint64_t pair_story(bool reference, uint32_t *pos_out, uint32_t *reads_out, uint32_t *pairs_out)
{
	uint32_t i, seed = 4242u;
	static const uint32_t rates[5] = { 65536u, 69433u, 58386u, 75717u, 40110u };

	songs_default();
	machine_init(0u);
	NO_PAIR = reference;
	step(900u);
	(void)arm(1u);
	for (i = 0; i < 5u; i++) {
		C.rate_q16 = rates[i];
		move_to(256u * (i % 4u) + 256u);
		settle();
		step(700u);
	}
	move_to(512u);
	settle();
	/* a loop, a resize, a hand on the tape, a hand on one stem */
	C.rate_q16 = ST_RS_ONE;
	C.loop_active = true;
	C.lp_lo = S[TRANSPORT].song_frame + 3000u;
	C.lp_hi = C.lp_lo + 24000u;
	step(900u);
	C.lp_hi = C.lp_lo + 6000u;
	step(400u);
	C.loop_active = false;
	C.exit_req = true;
	step(200u);
	C.hand = true;
	for (i = 0; i < 80u; i++) {
		seed = seed * 1664525u + 1013904223u;
		C.xdir = ((seed >> 16) & 1u) ? 1 : -1;
		C.rate_q16 = (seed >> 8) % 131072u;
		step(1u + ((seed >> 24) & 15u));
	}
	C.hand = false;
	C.rate_q16 = 71468u;
	C.xdir = 1;
	step(300u);
	strokes(1u, 9u, 200u, 300, 40u);
	C.sscr_cmd = 0u;
	step(300u);
	C.reverse_req = 3u;                      /* a reversed stem: three cursors, the general walk */
	step(400u);
	C.reverse_req = 3u;
	step(300u);
	move_to(ST_MASH_POS_MAX);
	settle();
	C.ctl_deck = 1u;
	C.finish_req = 1u;
	step(300u);
	*pos_out = S[TRANSPORT].song_frame;
	*reads_out = ST.reads;
	*pairs_out = O.pair_runs;
	NO_PAIR = false;
	return O.hash;
}

static void test_pair_walk(void)
{
	uint32_t spec, bad = 0u, not_pair = 0u, pairs = 0u;
	static uint8_t G[NS][ST_PL_GROUP_BYTES];
	uint32_t i, j;

	CASE("two songs are two cursors: the two-cursor walk renders the general walk's samples, every one");
	for (i = 0; i < NS; i++) {
		for (j = 0; j < ST_PL_GROUP_BYTES; j++) {
			G[i][j] = (uint8_t)(xr() >> 9);
		}
	}
	for (spec = 0; spec < 60000u; spec++) {
		const uint8_t *grp[NS] = { G[0], G[1], G[2], G[3] };
		uint32_t fig[NS], avail[NS], frac[NS], rate[NS], cur[NS], idx[NS], used_a[NS], used_b[NS];
		uint32_t frac_a[NS], frac_b[NS];
		int8_t dirs[NS];
		bool pv_a[NS], pv_b[NS];
		uint8_t members[NS];
		st11_audio_frame_t prev_a, prev_b;
		st_rs_pair_t pp;
		const uint32_t n = 1u + xr() % 300u;
		const uint32_t split = xr() % 8u;        /* which lanes ride the second cursor */
		uint32_t cfg[2][5], k, sp;
		bool same = true;

		for (k = 0; k < 2u; k++) {
			cfg[k][0] = (xr() & 1u) ? 1u : 0u;                       /* backward? */
			cfg[k][2] = 1u + xr() % FPS;                             /* available */
			cfg[k][1] = cfg[k][0] ? (cfg[k][2] - 1u + xr() % (FPS - cfg[k][2] + 1u))
					      : (xr() % (FPS - cfg[k][2] + 1u));     /* frame in group */
			cfg[k][3] = xr() & 0xFFFFu;                              /* fraction */
			cfg[k][4] = (xr() % 16u == 0u) ? 0u : (xr() % 200000u);  /* rate, to 3x */
		}
		for (sp = 0; sp < NS; sp++) {
			const uint32_t c = (sp != 0u && ((split >> (sp - 1u)) & 1u)) ? 1u : 0u;

			dirs[sp] = cfg[c][0] ? -1 : 1;
			fig[sp] = cfg[c][1];
			avail[sp] = cfg[c][2];
			frac[sp] = cfg[c][3];
			rate[sp] = cfg[c][4];
			pv_a[sp] = pv_b[sp] = (xr() & 3u) != 0u && c == 0u;
			cur[sp] = 0u;
			prev_a.stem_l[sp] = prev_b.stem_l[sp] = (int32_t)(xr() >> 16) - 32768;
			prev_a.stem_r[sp] = prev_b.stem_r[sp] = (int32_t)(xr() >> 16) - 32768;
		}
		/* (the carried frame is valid per CURSOR, as the transport leaves it) */
		for (sp = 0; sp < NS; sp++) {
			const uint32_t c = (sp != 0u && ((split >> (sp - 1u)) & 1u)) ? 1u : 0u;

			if (c == 1u) {
				pv_a[sp] = pv_b[sp] = (split & 8u) == 0u ? ((spec & 1u) != 0u) : false;
			} else {
				pv_a[sp] = pv_b[sp] = pv_a[0];
			}
		}
		st_rs_cursor_part(fig, dirs, avail, frac, pv_a, rate, members);
		if (!st_rs_cursor_pair_begin(&pp, members, fig, dirs, avail, frac, rate)) {
			not_pair++;
			continue;
		}
		pairs++;
		memcpy(frac_a, frac, sizeof(frac));
		for (k = 0; k < n && same; k++) {
			st11_audio_frame_t na, nb;

			/* the general walk (st83) */
			st_rs_cursor_index_m(fig, dirs, avail, cur, idx, members);
			st_rs_cursor_fetch_g(grp, idx, &na);
			st_rs_cursor_prime(&na, &prev_a, pv_a, false);
			/* the two-cursor walk, primed once a run as main.c primes it */
			st_rs_cursor_pair_fetch(&pp, grp, &nb);
			if (k == 0u) {
				st_rs_cursor_prime(&nb, &prev_b, pv_b, false);
			}
			for (sp = 0; sp < NS; sp++) {
				const int32_t fa = (int32_t)frac_a[sp];
				const int32_t fb = (int32_t)st_rs_cursor_pair_frac(&pp, sp);
				const int32_t la = prev_a.stem_l[sp] +
					(int32_t)(((int64_t)(na.stem_l[sp] - prev_a.stem_l[sp]) * fa) >> 16);
				const int32_t lb = prev_b.stem_l[sp] +
					(int32_t)(((int64_t)(nb.stem_l[sp] - prev_b.stem_l[sp]) * fb) >> 16);
				const int32_t ra = prev_a.stem_r[sp] +
					(int32_t)(((int64_t)(na.stem_r[sp] - prev_a.stem_r[sp]) * fa) >> 16);
				const int32_t rb = prev_b.stem_r[sp] +
					(int32_t)(((int64_t)(nb.stem_r[sp] - prev_b.stem_r[sp]) * fb) >> 16);

				if (la != lb || ra != rb || fa != fb || idx[sp] != pp.ix[pp.set[sp]]) {
					same = false;
				}
			}
			st_rs_cursor_advance_m(grp, fig, dirs, avail, idx, &na, rate, frac_a, cur, &prev_a,
					       members);
			st_rs_cursor_pair_advance(&pp, grp, &nb, &prev_b);
		}
		st_rs_cursor_finish(frac_a, cur, avail, frac_a, used_a, false);
		st_rs_cursor_pair_finish(&pp, frac_b, used_b);
		for (sp = 0; sp < NS; sp++) {
			if (frac_a[sp] != frac_b[sp] || used_a[sp] != used_b[sp] ||
			    prev_a.stem_l[sp] != prev_b.stem_l[sp] || prev_a.stem_r[sp] != prev_b.stem_r[sp] ||
			    pv_a[sp] != pv_b[sp]) {
				same = false;
			}
		}
		if (!same) {
			bad++;
		}
	}
	CHECK(pairs > 40000u, "(%u random runs were one or two cursors; %u had more and are not this walk's)",
	      pairs, not_pair);
	CHECK(bad == 0u, "every blended sample, read index, fraction, source count and carried frame is the general walk's (%u runs differ)", bad);
	{
		/* three or four cursors is not a pair, and says so */
		const uint8_t three[NS] = { 0x1u, 0x2u, 0xCu, 0x0u }, four[NS] = { 1u, 2u, 4u, 8u };
		const uint8_t two[NS] = { 0x9u, 0x6u, 0u, 0u }, one[NS] = { 0xFu, 0u, 0u, 0u };
		const uint32_t z[NS] = { 5u, 5u, 5u, 5u };
		const int8_t d[NS] = { 1, 1, 1, 1 };
		st_rs_pair_t pp;

		CHECK(!st_rs_cursor_pair_begin(&pp, three, z, d, z, z, z) &&
		      !st_rs_cursor_pair_begin(&pp, four, z, d, z, z, z),
		      "three cursors, or four, are refused: the caller takes the general walk");
		CHECK(st_rs_cursor_pair_begin(&pp, two, z, d, z, z, z) && pp.n[0] == 2u && pp.n[1] == 2u &&
		      pp.set[0] == 0u && pp.set[3] == 0u && pp.set[1] == 1u && pp.set[2] == 1u,
		      "two are a pair: lanes 0 and 3 on one cursor, 1 and 2 on the other");
		CHECK(st_rs_cursor_pair_begin(&pp, one, z, d, z, z, z) && pp.n[0] == 4u && pp.n[1] == 0u,
		      "and one cursor is a pair whose second is nobody's");
	}
	{
		/* a whole performance, both ways */
		uint32_t pa = 0u, pb = 0u, ra = 0u, rb = 0u, na = 0u, nb = 0u;
		const uint64_t ha = pair_story(false, &pa, &ra, &na);
		const uint64_t hb = pair_story(true, &pb, &rb, &nb);

		CHECK(ha == hb && pa == pb && ra == rb,
		      "a whole performance -- five speeds, a loop, a resize, both hands, a reversed stem -- hashes the same either way (%016llx / %016llx)",
		      (unsigned long long)ha, (unsigned long long)hb);
		CHECK(na > 10000u && nb == 0u, "(%u runs took the two-cursor walk in one, none in the reference)", na);
	}
}

/* ============================== st84: a stem that has crossed is all there */

static void test_completed_stems(void)
{
	uint32_t n, k;

	CASE("a stem that has completed its crossing is at full opening: no filter, no gain, either way");
	songs_default();
	machine_init(0u);
	step(1000u);
	CHECK(arm(1u) == ST_MASH_OK, "armed");
	for (n = 0; n <= 8u; n++) {
		const uint32_t stems = (n <= 4u) ? n : (8u - n);         /* 0 1 2 3 4 3 2 1 0 */
		uint32_t bad_open = 0u, bad_mask = 0u, bad_wait = 0u, b;

		move_to(stems * ST_MASH_POS_ONE);
		settle();
		for (b = 0; b < 300u; b++) {
			step(1u);
			for (k = 0; k < NS; k++) {
				bad_open += (M.open[k] != ST_MASH_OPEN_FULL) ? 1u : 0u;
				bad_wait += (M.lane_wait[k] != 0u) ? 1u : 0u;
			}
			bad_mask += (XF.mask != 0u) ? 1u : 0u;
		}
		CHECK(bad_open == 0u && bad_wait == 0u,
		      "%u stem(s) across, at rest: every stem fully open, none waiting (%u, %u)", stems, bad_open, bad_wait);
		CHECK(bad_mask == 0u,
		      "%u stem(s) across, at rest: the transition filter touches no stem at all (%u blocks it did)",
		      stems, bad_mask);
		CHECK(lanes_on(1u) == ((stems >= 1u ? 2u : 0u) | (stems >= 2u ? 4u : 0u) |
				       (stems >= 3u ? 8u : 0u) | (stems >= 4u ? 1u : 0u)),
		      "%u stem(s) across: drums, bass, instruments, vocals, in that order (%x)", stems, lanes_on(1u));
	}
	check_clean("stem by stem, there and back");
	/* the filter, asked directly: fully open in, fully open out, is not in the mask */
	{
		st_mash_t m;
		st_mash_xf_prep_t xf;
		uint32_t p, in_mask = 0u;

		memset(&m, 0, sizeof(m));
		st_mash_set_home(&m, &SONG[0].g);
		st_mash_arm(&m, &SONG[1].g, ST_RS_ONE, &C.stage_map);
		for (p = 0; p <= ST_MASH_POS_MAX; p += ST_MASH_POS_ONE) {
			for (k = 0; k < NS; k++) {
				const uint32_t ph = st_mash_phase(p, k);

				m.lane_deck[k] = st_mash_phase_incoming(ph) ? 1u : 0u;
				m.open[k] = (uint16_t)ST_MASH_OPEN_FULL;
				m.lane_wait[k] = 0u;
			}
			(void)st_mash_env_step(&m, p, &xf);
			in_mask += (xf.mask != 0u) ? 1u : 0u;
		}
		CHECK(in_mask == 0u, "at every whole number of stems the envelope asks for no filter and no gain on any stem");
	}
}

/* ================================== st84: the pitch, after a song was matched */

/* main.c: mash_pitch_ctx() */
static void pitch_ctx(st_pitch_ctx_t *cx)
{
	const uint32_t mul_home = M.mul_q16[M.home];

	cx->mul_q16 = mul_home;
	cx->mul_max_q16 = mul_home;
	cx->fold = true;
	if (M.active) {
		const uint32_t mul_in = M.mul_q16[st_mash_incoming(&M)];

		cx->mul_q16 = (CTL == M.home) ? mul_home : mul_in;
		cx->mul_max_q16 = (mul_in > mul_home) ? mul_in : mul_home;
		cx->fold = false;
	}
}

static uint32_t PIT_NOW = 100000u;

/* One click (or a double), committed, and the rate handed to the transport. */
static void pitch_step(int dir, bool twice)
{
	st_pitch_ctx_t cx;

	pitch_ctx(&cx);
	(void)st_pitch_click_x(&PIT, dir, PIT_NOW, &cx);
	if (twice) {
		(void)st_pitch_click_x(&PIT, dir, PIT_NOW + 100u, &cx);
	}
	PIT_NOW += 1000u;
	(void)st_pitch_tick_x(&PIT, PIT_NOW, &cx);
	PIT_NOW += 1000u;
	C.rate_q16 = st_pitch_ratio_q16(&PIT);
	step(2u);
}

/* The speed lane `k` is actually read at, over a stretch: source frames per
 * output frame, x 65536. */
static uint32_t speed_of(uint32_t k, uint32_t blocks)
{
	const uint64_t s0 = O.src[k], o0 = O.out_frames;

	step(blocks);
	return (uint32_t)(((O.src[k] - s0) << 16) / (O.out_frames - o0));
}

static double semis(uint32_t rate_q16)
{
	return 12.0 * log((double)rate_q16 / 65536.0) / log(2.0);
}

/* The song's effective rate, as the pitch states it. */
static uint32_t song_rate(void)
{
	return st_pitch_song_q16(&PIT, M.mul_q16[M.active ? CTL : M.home]);
}

static void complete(uint32_t deck)
{
	move_to(ST_MASH_POS_MAX);
	settle();
	C.ctl_deck = deck;
	C.finish_req = 1u;
	step(4u);
}

static void test_pitch_after(void)
{
	static const int32_t grid[30] = {
		32768, 33728, 34716, 35734, 36781, 37859, 38968, 40110, 41285, 42495, 43740, 45022,
		46341, 47699, 49097, 50535, 52016, 53540, 55109, 56724, 58386, 60097, 61858, 63670,
		65536, 67456, 69433, 71468, 73562, 75717
	};
	uint32_t i;

	CASE("the pitch after a transition: the matched tempo is where it starts, the range is the song's own, and it steps back to native");
	songs_default();
	song_make(1u, 400000u, 5760000u, BPMQ(150.0), 12345u, 1u);       /* 120 -> 150: x0.8, 3.86 semitones down */
	machine_init(0u);
	step(800u);
	CHECK(arm(1u) == ST_MASH_OK && C.stage_mul == 52428u, "120 -> 150 BPM: the incoming song is matched at x0.800 (%u)", C.stage_mul);
	move_to(ST_MASH_POS_MAX);
	settle();
	{
		const uint32_t before = speed_of(1u, 300u);
		uint32_t after;

		C.ctl_deck = 1u;
		C.finish_req = 1u;
		step(4u);
		CHECK(!M.active && M.home == 1u, "completed: the incoming song is the song");
		after = speed_of(1u, 300u);
		CHECK(before == after && before >= 52427u && before <= 52429u,
		      "its speed is the same after completion as before (%u, %u): nothing moves at the hand-over", before, after);
		CHECK(M.mul_q16[1] == 52428u && st_pitch_ratio_q16(&PIT) == ST_RS_ONE && st_pitch_fold_seq(&PIT) == 0u,
		      "the matched tempo is kept, and the pitch control has not been touched");
		CHECK(semis(song_rate()) < -3.85 && semis(song_rate()) > -3.87,
		      "the song stands at its matched pitch, %.2f semitones, off the half-semitone grid", semis(song_rate()));
	}
	memset(&O, 0, sizeof(O));
	/* up, a half semitone at a time: -3.5, -3.0 ... 0.0 ... +2.5 */
	{
		uint32_t bad_grid = 0u, bad_speed = 0u, bad_mul = 0u, n = 0u;
		int want = 17;                           /* index of -3.5 */

		for (i = 0; i < 20u; i++) {
			const uint32_t r0 = st_pitch_ratio_q16(&PIT);
			uint32_t sp;

			pitch_step(+1, false);
			if (st_pitch_ratio_q16(&PIT) == r0) {
				break;                  /* the ceiling */
			}
			n++;
			sp = speed_of(TRANSPORT, 60u);
			bad_grid += (song_rate() != (uint32_t)grid[want]) ? 1u : 0u;
			/* (to a part in a thousand: above 1x the resampler's corner
			 * costs a frame now and then) */
			bad_speed += (sp + (uint32_t)grid[want] / 1000u + 2u < (uint32_t)grid[want] ||
				      sp > (uint32_t)grid[want] + (uint32_t)grid[want] / 1000u + 2u) ? 1u : 0u;
			bad_mul += (M.mul_q16[M.home] != ST_RS_ONE) ? 1u : 0u;
			if (want == 24) {
				const uint32_t u0 = O.unity_runs;

				step(200u);
				CHECK(st_pitch_is_unity(&PIT) && C.rate_q16 == ST_RS_ONE && O.unity_runs > u0 + 150u,
				      "eight steps up it is at its OWN tempo, exactly: rate 1.0 and the bit-identical unity path (%u runs)",
				      O.unity_runs - u0);
			}
			want++;
		}
		CHECK(n == 13u && want == 30, "thirteen steps: -3.5, -3.0 ... 0.0 ... +2.5, and the fourteenth is refused (%u)", n);
		CHECK(bad_grid == 0u, "every one lands on the half-semitone grid of the song's own tempo (%u did not)", bad_grid);
		CHECK(bad_speed == 0u, "and that is the speed the tape is actually read at (%u were not)", bad_speed);
		CHECK(bad_mul == 0u, "the matched tempo was folded into the pitch at the first step, and stayed folded");
		CHECK(song_rate() == CEIL_Q16, "the top is +2.5 semitones of the SONG's tempo -- the same ceiling as ever (%u)", song_rate());
	}
	CHECK(O.cont_break[0] == O.cont_corner[0] + O.cont_ahead[0] && O.cont_ahead[0] <= 1u &&
	      O.lost == 0u && O.stalls == 0u && O.clock_split == 0u,
	      "through all of it: a change of speed is never a change of place -- no step in the audio but the resampler's own, no dropped frame, four stems together (%u = %u + %u)",
	      O.cont_break[0], O.cont_corner[0], O.cont_ahead[0]);
	/* a double click is a whole semitone; down to the floor */
	pitch_step(-1, true);
	CHECK(song_rate() == (uint32_t)grid[27], "a double click down from +2.5 is +1.5 (%.2f)", semis(song_rate()));
	for (i = 0; i < 40u; i++) {
		pitch_step(-1, true);
	}
	CHECK(song_rate() == 32768u, "and the floor is an octave below the song's own tempo (%u)", song_rate());
	for (i = 0; i < 12u; i++) {
		pitch_step(+1, true);
	}
	CHECK(st_pitch_is_unity(&PIT), "twelve doubles up: native again");
	check_clean("pitch after a transition");

	/* ---- a second transition, from a song that is itself pitched ---- */
	pitch_step(-1, true);                            /* B at -1.0 */
	CHECK(arm(2u) == ST_MASH_OK, "B (at -1 semitone) -> C, 100 BPM: armed");
	step(2u);
	{
		const uint32_t mul_c = M.mul_q16[st_mash_incoming(&M)];

		CHECK(mul_c == 49152u, "150 -> 100 needs x1.5, more than the tape allows: matched in half time, x0.75 (%u)", mul_c);
		move_to(512u);
		settle();
		/* up while both songs are on the mixer: the steps are B's, the multipliers stay */
		pitch_step(+1, true);
		CHECK(song_rate() + 2u >= ST_RS_ONE && song_rate() <= ST_RS_ONE + 2u && M.mul_q16[st_mash_incoming(&M)] == mul_c &&
		      st_pitch_fold_seq(&PIT) == FOLD_SEEN,
		      "a step during the transition is on the outgoing song's grid, and both songs keep their multipliers (%u)", song_rate());
		{
			const uint32_t sb = speed_of(TRANSPORT, 200u);
			const uint32_t sc = speed_of(1u, 200u);

			CHECK(sb + 3u >= ST_RS_ONE && sb <= ST_RS_ONE + 3u && sc + 4u >= 49152u && sc <= 49152u + 4u,
			      "B is read at its own tempo, C at three quarters of its own (%u, %u)", sb, sc);
		}
	}
	complete(0u);
	CHECK(!M.active && M.home == 0u, "C is the song");
	CHECK(semis(song_rate()) < -4.97 && semis(song_rate()) > -4.99, "at %.2f semitones: where the match left it", semis(song_rate()));
	{
		uint32_t n = 0u;

		for (i = 0; i < 20u && song_rate() != ST_RS_ONE; i++) {
			pitch_step(+1, false);
			n++;
		}
		CHECK(st_pitch_is_unity(&PIT) && n == 10u && M.mul_q16[0] == ST_RS_ONE,
		      "ten half-semitone steps bring it up to its own tempo, exactly (%u)", n);
	}
	check_clean("the second pitched transition");

	/* ---- with the pitch UP, the match has less room -- and the outgoing song is not slowed to make it ---- */
	songs_default();                                 /* A 120, B 126, C 100 */
	song_make(1u, 400000u, 5760000u, BPMQ(110.0), 12345u, 1u);       /* 120 -> 110 needs x1.0909 */
	machine_init(0u);
	step(600u);
	for (i = 0; i < 5u; i++) {
		pitch_step(+1, false);                   /* A at +2.5: the ceiling */
	}
	{
		const uint32_t a0 = speed_of(TRANSPORT, 200u);
		uint32_t a1, mx = 0u, k;

		CHECK(a0 + 80u >= CEIL_Q16 && a0 <= CEIL_Q16, "the outgoing song is at +2.5 (%u)", a0);
		CHECK(arm(1u) == ST_MASH_OK, "armed");
		step(2u);
		CHECK(M.mul_q16[1] == 35746u,
		      "x1.09 on top of +2.5 would be past the ceiling: the incoming song is matched in half time instead (%u)", M.mul_q16[1]);
		move_to(512u);
		settle();
		a1 = speed_of(TRANSPORT, 200u);
		for (k = 0; k < NS; k++) {
			mx = (MRATE[k] > mx) ? MRATE[k] : mx;
		}
		CHECK(a1 + 40u >= a0 && a1 <= a0 + 40u, "arming it did not move the outgoing song's speed (%u -> %u)", a0, a1);
		CHECK(mx <= CEIL_Q16 + (CEIL_Q16 >> 5) + 1u, "and no lane is read past the ceiling (%u)", mx);
	}
	/* ...and with the incoming song the FASTER one, the ceiling binds on it */
	songs_default();
	song_make(1u, 400000u, 5760000u, BPMQ(110.0), 12345u, 1u);
	machine_init(0u);
	step(600u);
	CHECK(arm(1u) == ST_MASH_OK && C.stage_mul == 71493u, "pitch at zero, 120 -> 110: x1.0909 (%u)", C.stage_mul);
	move_to(512u);
	settle();
	for (i = 0; i < 6u; i++) {
		pitch_step(+1, false);
	}
	{
		const uint32_t sa = speed_of(TRANSPORT, 200u), sb = speed_of(1u, 200u);

		CHECK(song_rate() + 2u >= 67456u && song_rate() <= 67456u + 2u,
		      "six clicks up with the faster song on the mixer: the outgoing song stops at +0.5 (%.2f)", semis(song_rate()));
		CHECK(sb <= CEIL_Q16 + 4u && sb + 2500u > CEIL_Q16 && sa + 4u >= 67456u && sa <= 67456u + 4u,
		      "because that is where the incoming one reaches the ceiling (%u of %u)", sb, CEIL_Q16);
		CHECK(st_mash_rate_limit(&M, C.rate_q16, CEIL_Q16) == C.rate_q16,
		      "and the transport never had to hold the performer's rate back: the pitch control already knew");
	}
	complete(1u);
	CHECK(semis(song_rate()) > 2.0 && semis(song_rate()) < 2.02, "completed: the song stands at %.2f semitones", semis(song_rate()));
	pitch_step(+1, false);
	CHECK(song_rate() == CEIL_Q16, "one click up is +2.5, its ceiling");
	pitch_step(+1, false);
	CHECK(song_rate() == CEIL_Q16, "and no further");
	check_clean("the ceiling with two songs");
}

static void test_envelope_limit(void)
{
	CASE("the envelope: the performer's rate is held to what the tape may be read at for the faster song");
	songs_default();
	/* incoming faster: 126 -> 120 needs x1.05 */
	machine_init(1u);
	step(500u);
	CHECK(arm(0u) == ST_MASH_OK && C.stage_mul > ST_RS_ONE, "126 -> 120: the incoming song runs fast (%u)", C.stage_mul);
	C.rate_q16 = CEIL_Q16;                   /* the pitch at its ceiling */
	move_to(512u);
	settle();
	step(50u);
	{
		uint32_t k, mx = 0u;

		for (k = 0; k < NS; k++) {
			if (MRATE[k] > mx) {
				mx = MRATE[k];
			}
		}
		CHECK(mx <= CEIL_Q16 + (CEIL_Q16 >> 5) + 1u, "no lane is read faster than the ceiling (%u, ceiling %u)", mx, CEIL_Q16);
		CHECK(MRATE[TRANSPORT] < CEIL_Q16, "so the outgoing song gives way (%u)", MRATE[TRANSPORT]);
		{
			/* (over a stretch, not at an instant: a slaved lane's rate
			 * carries its servo's correction from run to run) */
			const uint64_t a0 = O.src[TRANSPORT], b0 = O.src[1];
			uint64_t ra;

			step(2000u);
			ra = (O.src[1] - b0) * 10000u / (O.src[TRANSPORT] - a0);
			CHECK(ra >= 10495u && ra <= 10505u, "and the two stay in ratio (%llu/10000)",
			      (unsigned long long)ra);
		}
	}
	step(3000u);
	check_clean("at the ceiling");
	check_no_dropouts("at the ceiling");
	/* half speed and low pitch are not limited */
	C.rate_q16 = 16384u;
	step(600u);
	CHECK(MRATE[TRANSPORT] == 16384u, "a slow rate is passed through untouched (%u)", MRATE[TRANSPORT]);
	check_clean("slow");
}

static void test_storage(void)
{
	uint32_t k;

	CASE("storage that is late: a switched stem waits in silence, is never the wrong song, and nothing else waits for it");
	songs_default();
	machine_init(0u);
	step(2000u);
	CHECK(arm(1u) == ST_MASH_OK, "armed");
	ST.delay = 3u;                           /* a read takes 16 ms */
	step(50u);
	{
		const uint64_t heard0 = O.heard[0];
		const uint32_t stalls0 = O.stalls;

		move_to(256u);
		settle();
		CHECK(M.lane_deck[1] == 1u && M.d.lat_last >= 3u && M.d.lat_last <= 12u,
		      "the drums waited %u blocks for their audio (reads take 3)", M.d.lat_last);
		CHECK(O.switch_audible == 0u, "and were silent throughout");
		CHECK(O.open_waiting == 0u, "never opened on audio that had not arrived (%u frames)", O.open_waiting);
		CHECK(O.heard[0] - heard0 >= (uint64_t)(BLOCK_NO - 2050u) * 200u, "the vocals never stopped");
		(void)stalls0;
	}
	CHECK(ST.discarded >= 1u, "a read made for the old song landed after the switch (%u) -- and was not played", ST.discarded);
	move_to(512u);
	settle();
	step(2000u);
	check_clean("late storage");
	CHECK(O.wrong_song == 0u, "not one frame of the wrong song");
	/* a stem's storage goes away */
	{
		const uint32_t p_before = S[1].song_frame;
		const uint64_t h0 = O.heard[0], h3 = O.heard[3];
		const uint32_t st0 = O.stalls;

		ST.blackout[1] = 200;            /* a second with no reads for the drums */
		step(200u);
		CHECK(O.open_silent[1] > 20000u, "the drums fell silent (%u frames)", O.open_silent[1]);
		CHECK(S[1].song_frame > p_before + 40000u, "but kept their place on the map (%u -> %u)", p_before, S[1].song_frame);
		CHECK(O.heard[0] - h0 > 45000u && O.heard[3] - h3 > 45000u && O.stalls == st0,
		      "and the outgoing song played on without them");
		step(100u);
		memset(O.open_silent, 0, sizeof(O.open_silent));
		step(500u);
		CHECK(O.open_silent[1] == 0u, "storage back: the drums are back, where the song now is");
		CHECK(M.d.silent_runs > 0u, "and the starvation was counted (%u runs)", M.d.silent_runs);
	}
	check_clean("starved");
	/*
	 * THE CASE THE GENERATION EXISTS FOR. Two songs at one tempo, the
	 * incoming one's downbeat on the outgoing one's bar line: a stem that
	 * crosses needs, of the new song, the very sector NUMBERS the streamer is
	 * in the middle of reading for the old one. Those reads land after the
	 * switch. Filed by number alone they ARE the sectors the stem is waiting
	 * for, and the old song plays on in the new one's place.
	 */
	song_make(0u, 1000u, 5760000u, BPMQ(120.0), 4800u, 0u);
	song_make(1u, 400000u, 5760000u, BPMQ(120.0), 4800u + 20u * 96000u, 1u);
	machine_init(0u);
	step(7520u);                             /* just into bar 20: frame 1,925,120 */
	ST.delay = 4u;
	CHECK(arm(1u) == ST_MASH_OK && C.stage_map.anchor[0] == C.stage_map.anchor[1],
	      "the incoming song's frames are the outgoing song's, number for number");
	move_to(1024u);
	settle();
	step(600u);
	CHECK(ST.discarded >= 2u, "reads for the old song landed after their stems had gone (%u)", ST.discarded);
	check_clean("the same sector numbers in both songs");
	for (k = 0; k < NS; k++) {
		CHECK(ST.reads_stem[k] > 0u, "stem %u was read", k);
	}
}

static void test_song_ends(void)
{
	CASE("the ends of the songs: a song that runs out is silent and waits; the other plays on; the end is when nothing is left");
	songs_default();
	/* B is short: 30 s. A is 2 minutes. */
	song_make(1u, 400000u, 1440000u, BPMQ(126.0), 12345u, 1u);
	machine_init(0u);
	step(1000u);
	CHECK(arm(1u) == ST_MASH_OK, "armed");
	move_to(512u);
	settle();
	step(7000u);                             /* past the end of B */
	CHECK(M.lane_off[1] != 0u && M.lane_off[2] != 0u && M.d.parks >= 2u, "the incoming song ran out: its lanes are parked (%u)", M.d.parks);
	CHECK(S[TRANSPORT].state == ST_STREAM_PLAYING && !EOF_SEEN, "the outgoing song plays on");
	{
		const uint64_t h1 = O.heard[1], h0 = O.heard[0];

		step(500u);
		CHECK(O.heard[1] == h1 && O.heard[0] > h0, "silent, and nobody waits for them");
	}
	check_clean("past the incoming song's end");
	/* a hand takes the tape back inside it: they come back */
	C.hand = true;
	C.xdir = -1;
	C.rate_q16 = 131072u;
	step(2500u);
	C.hand = false;
	C.xdir = 1;
	C.rate_q16 = ST_RS_ONE;
	step(300u);
	CHECK(M.lane_off[1] == 0u && M.lane_off[2] == 0u, "wound back inside it, the lanes are back");
	{
		const uint64_t h1 = O.heard[1];

		step(300u);
		CHECK(O.heard[1] > h1, "and sounding");
	}
	check_clean("back inside");
	/* they can still go home from a park */
	step(6000u);
	move_to(0u);
	settle();
	CHECK(lanes_on(0u) == 0xFu, "from the end of the incoming song every stem still comes home (%x)", lanes_on(0u));
	check_clean("home from a park");

	/* armed in the first bar: the incoming song starts BEFORE its own frame 0 */
	songs_default();
	song_make(1u, 400000u, 5760000u, BPMQ(126.0), 0u, 1u);
	machine_init(0u);
	step(200u);                              /* 1 s in: A's bar line is BEHIND its downbeat */
	CHECK(arm(1u) == ST_MASH_OK, "armed in the first bar");
	move_to(256u);
	settle();
	step(4000u);
	CHECK(M.lane_deck[1] == 1u && O.heard_song[1][1] > 0u, "the drums crossed and were heard");
	check_clean("an early arm");

	/* ---- st84: THE OUTGOING SONG RUNS OUT IN A MASHUP. THE INCOMING ONE PLAYS ON. ---- */
	songs_default();
	song_make(0u, 1000u, 1440000u, BPMQ(120.0), 4800u, 0u);         /* A: 30 s */
	machine_init(0u);
	step(1000u);
	CHECK(arm(1u) == ST_MASH_OK, "armed, five seconds into a thirty-second song");
	move_to(512u);
	settle();
	memset(&O, 0, sizeof(O));
	step(6000u);                             /* well past the end of A */
	CHECK(!EOF_SEEN, "the outgoing song ran out with two stems of the incoming one playing: PLAYBACK DID NOT STOP");
	CHECK(M.active && M.clock == 1u && M.over == 1u && M.d.overs == 1u,
	      "the incoming song has the clock (clock %u, over %u, hand-overs %u)", M.clock, M.over, M.d.overs);
	CHECK((TRANSPORT == 1u || TRANSPORT == 2u) && !S[1].foreign && !S[2].foreign,
	      "and one of its stems is the transport (lane %u)", TRANSPORT);
	CHECK(M.lane_deck[0] == 0u && M.lane_deck[3] == 0u && M.lane_off[0] != 0u && M.lane_off[3] != 0u,
	      "vocals and instruments are still the old song's -- nobody sent them across -- and silent at its end");
	CHECK(S[0].song_frame < S[0].frames && S[3].song_frame < S[3].frames && O.past_end == 0u,
	      "no head was left standing PAST the end of a song, not for one block: that is what 'the song has ended' means to the transport (%u blocks)",
	      O.past_end);
	CHECK(M.pos_q8 == 512u, "the transition is where the performer left it");
	CHECK(O.lost == 0u && O.stalls == 0u && O.short_blocks == 0u,
	      "not an output frame was dropped at the hand-over (%llu lost, %u stalls)",
	      (unsigned long long)O.lost, O.stalls);
	CHECK(O.open_silent[1] == 0u && O.open_silent[2] == 0u && O.cont_break[1] == 0u && O.cont_break[2] == 0u,
	      "the incoming drums and bass ran straight through it: no silence, no step in their audio (%u, %u)",
	      O.open_silent[1], O.cont_break[1]);
	{
		const uint64_t h1 = O.heard[1], h0 = O.heard[0];

		step(500u);
		CHECK(O.heard[1] == h1 + 500u * BLK && O.heard[0] == h0, "and go on; the old song's stems stay silent");
	}
	check_clean("past the outgoing song's end");
	/* the tape wound back inside the old song brings its stems back */
	C.hand = true;
	C.xdir = -1;
	C.rate_q16 = 131072u;
	step(1500u);
	C.hand = false;
	C.xdir = 1;
	C.rate_q16 = ST_RS_ONE;
	step(300u);
	CHECK(M.lane_off[0] == 0u && M.lane_off[3] == 0u, "wound back inside the old song, its stems are back");
	{
		const uint64_t h0 = O.heard[0];

		step(200u);
		CHECK(O.heard[0] > h0, "and sounding");
	}
	step(4000u);                             /* ...and it runs out again */
	CHECK(!EOF_SEEN && M.lane_off[0] != 0u, "and when it runs out a second time playback still goes on");
	/* the rest are sent across, and it completes as any transition does */
	move_to(ST_MASH_POS_MAX);
	settle();
	CHECK(lanes_on(1u) == 0xFu, "the stems that were left are sent across (%x)", lanes_on(1u));
	C.ctl_deck = 1u;
	C.finish_req = 1u;
	step(4u);
	CHECK(!M.active && M.home == 1u && M.over == 0u, "and the incoming song is the song");
	memset(&O, 0, sizeof(O));
	step(400u);
	check_clean("after the outgoing song's end, completed");
	check_no_dropouts("after the outgoing song's end, completed");

	/* ---- BOTH RUN OUT: the end, and ONE song ---- */
	songs_default();
	song_make(0u, 1000u, 1440000u, BPMQ(120.0), 4800u, 0u);         /* A: 30 s */
	song_make(1u, 400000u, 1920000u, BPMQ(126.0), 12345u, 1u);      /* B: 40 s */
	machine_init(0u);
	step(1000u);
	CHECK(arm(1u) == ST_MASH_OK, "armed");
	move_to(512u);
	settle();
	step(5500u);
	CHECK(!EOF_SEEN && M.over == 1u, "A is over, B plays on");
	step(4000u);
	CHECK(EOF_SEEN, "B runs out too: that is the end of playback");
	CHECK(!M.active && M.home == 1u && M.d.ends == 1u, "and the end of the transition: the song is the one that played last");
	{
		uint32_t k, bad = 0u;

		for (k = 0; k < NS; k++) {
			if (song_of_block(S[k].song_start_block) != 1u || S[k].foreign ||
			    S[k].song_frame != S[k].frames) {
				bad++;
			}
		}
		CHECK(bad == 0u, "ONE song on all four lanes, parked at its end -- what a PLAY restarts is one song (%u lanes are not)", bad);
	}

	/* ---- armed and nothing sent across: the song's end is simply its end ---- */
	songs_default();
	song_make(0u, 1000u, 1440000u, BPMQ(120.0), 4800u, 0u);
	machine_init(0u);
	step(1000u);
	CHECK(arm(1u) == ST_MASH_OK, "armed");
	step(6000u);
	CHECK(EOF_SEEN && !M.active && M.home == 0u, "armed, no stem across: the song ended, and the transition with it");
	{
		uint32_t k, bad = 0u;

		for (k = 0; k < NS; k++) {
			bad += (song_of_block(S[k].song_start_block) != 0u || S[k].foreign) ? 1u : 0u;
		}
		CHECK(bad == 0u, "every lane is the song's");
	}
}

static void test_second_transition(void)
{
	uint32_t k;

	CASE("one transition after another: the decks change roles, the matched tempo carries, and it all still holds");
	songs_default();
	machine_init(0u);
	step(1500u);
	CHECK(arm(1u) == ST_MASH_OK, "A -> B armed");
	move_to(1000u);
	/* every stem is on the incoming song; the last is still opening when
	 * the position is put at the end and the completion asked for */
	C.pos_req = 1024u;
	C.finish_req = 1u;
	step(1u);
	CHECK(M.active && lanes_on(1u) == 0xFu && M.open[0] != ST_MASH_OPEN_FULL,
	      "a completion asked for while the last stem is still opening waits for it (%u)", M.open[0]);
	C.finish_req = 0u;
	settle();
	C.ctl_deck = 1u;
	C.finish_req = 1u;
	step(2u);
	CHECK(!M.active && M.home == 1u, "B is the song");
	step(800u);
	{
		const uint32_t mul_b = M.mul_q16[1];
		st_mash_match_t m;

		CHECK(arm(2u) == ST_MASH_OK, "B -> C armed, from the other deck");
		step(2u);
		CHECK(M.active && st_mash_incoming(&M) == 0u, "the incoming song takes the deck the first song had");
		CHECK(st_mash_match(&SONG[1].g, &SONG[2].g, mul_b, CEIL_Q16, &m) == ST_MASH_OK &&
		      M.mul_q16[0] == m.mul_q16, "its speed is matched to B AS B IS BEING PLAYED (%u)", M.mul_q16[0]);
	}
	move_to(512u);
	settle();
	step(3000u);
	CHECK(lanes_on(0u) == ((1u << 1) | (1u << 2)), "drums and bass on C (%x)", lanes_on(0u));
	CHECK(song_of_block(S[1].song_start_block) == 2u && song_of_block(S[0].song_start_block) == 1u,
	      "C's drums over B's vocals");
	check_clean("the second transition");
	check_no_dropouts("the second transition");
	move_to(1024u);
	settle();
	C.ctl_deck = 0u;
	C.finish_req = 1u;
	step(2u);
	CHECK(!M.active && M.home == 0u && M.d.completes == 2u, "C is the song");
	for (k = 0; k < NS; k++) {
		CHECK(song_of_block(S[k].song_start_block) == 2u, "lane %u plays C", k);
	}
	step(600u);
	check_clean("after two");
	CHECK(O.heard_song[0][0] > 0u && O.heard_song[0][1] > 0u && O.heard_song[0][2] > 0u,
	      "the vocals lane played all three songs");
}

static void test_storage_demand(void)
{
	uint64_t plain, mash;

	CASE("what a mashup asks of storage: no more than four stems at the pitch ceiling already do");
	songs_default();
	song_make(1u, 400000u, 5760000u, BPMQ(110.0), 12345u, 1u);     /* incoming runs at x1.09 */
	machine_init(0u);
	C.rate_q16 = CEIL_Q16;
	step(200u);
	{
		const uint64_t g0 = ST.read_groups;

		step(6000u);
		plain = ST.read_groups - g0;
	}
	machine_init(0u);
	step(500u);
	CHECK(arm(1u) == ST_MASH_OK, "armed");
	C.rate_q16 = CEIL_Q16;
	move_to(512u);
	settle();
	{
		const uint64_t g0 = ST.read_groups;

		step(6000u);
		mash = ST.read_groups - g0;
	}
	printf("  groups read in 32 s: one song at the pitch ceiling %llu, a two-and-two mashup at the same setting %llu\n",
	       (unsigned long long)plain, (unsigned long long)mash);
	CHECK(mash <= plain + plain / 50u, "the mashup read no more than the ceiling already asks (%llu vs %llu)",
	      (unsigned long long)mash, (unsigned long long)plain);
	check_clean("demand");
}

int main(void)
{
	test_match();
	test_map();
	test_envelope();
	test_gestures();
	test_ring_generation();
	test_inactive_is_identical();
	test_forward();
	test_backward_and_cancel();
	test_sustained();
	test_loops();
	test_reverse();
	test_hand();
	test_stem_hand();
	test_pair_walk();
	test_completed_stems();
	test_pitch_after();
	test_envelope_limit();
	test_storage();
	test_song_ends();
	test_second_transition();
	test_storage_demand();

	printf("\n%d cases, %d checks, %d failures\n", g_cases, g_checks, g_failures);
	if (g_failures == 0) {
		printf("MASH GATE PASSED (%d cases, %d checks, 0 failures)\n", g_cases, g_checks);
		printf("      The audio block here is a transcription of main.c's and storage is a model.\n");
		printf("      It is not the device and proves nothing about what the device sounds like.\n");
	}
	return g_failures ? 1 : 0;
}
