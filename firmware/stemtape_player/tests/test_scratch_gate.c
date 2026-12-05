/*
 * test_scratch_gate.c -- MASTER SCRATCH, on the production code (st72).
 *
 * WHAT IS REAL AND WHAT IS MODELLED -- the same line test_transport_gate.c
 * draws, because this is that machine with a hand on it:
 *
 *   REAL PRODUCTION CODE
 *     st_scratch.h        the gesture (FUNCTION + rocker -> a command) and the
 *                         audio thread's signed velocity
 *     st_ctl_pass.h       the one control pass: Volume route, scratch, FX
 *                         overlay, loop, reverse, in main.c's order
 *     st_transport.h      everything the velocity DOES: the group going
 *                         backwards, the turn, the wrap both ways, what is
 *                         asked of storage
 *     st_stem_stream.c, st_stem_bufmbox.c, st_rs_cursor.h, st_seam.h,
 *     st_ctl.c, st_fx_ctl.c, st_loop.c, st_ladder.c, st_pitch.c,
 *     st_pwr_hold.c (the power hold, for case 15)
 *
 *   TRANSCRIBED from main.c (pinned by the wiring checks)
 *     audio_block()       test_transport_gate.c's, which carries the hand
 *                         exactly where stem_audio_block() does
 *     control_pass()      test_reverse_compose_gate.c's hand-off of the
 *                         pass's outputs, and the FUNCTION branch's cadence
 *
 *   MODELLED
 *     the streamer, the loop pin, the tape, time. See test_transport_gate.c.
 *
 * So a green run says the LOGIC moves one tape, exactly, in both directions,
 * through loops, reverse, starvation and the ends of the song, and that the
 * gesture reaches it and leaves it cleanly. It says nothing about how a
 * scratch sounds, what the rocker feels like, or whether the real eMMC keeps
 * up -- those are hardware questions and docs/stem-tape-scratch-st72.md lists
 * them as such.
 */

#define RCG_NO_MAIN
#include "test_reverse_compose_gate.c"

#include "st_pwr_hold.h"

#define A_VDOWN 737
#define A_VUP   1825

/* PLAY held past the threshold, FUNCTION added: a latched loop. */
static uint32_t latch_loop_from_buttons(void)
{
	R.ain0 = T_PLAY;
	run_ms(700u);
	R.fn = true;
	run_ms(120u);
	R.fn = false;
	run_ms(80u);
	R.ain0 = T_IDLE;
	run_ms(200u);
	return R.ctl.loop.start_frame;
}

/* The master's audible position, in Q16 frames, in whichever spelling the
 * cursor is currently in (st_xport_turn()'s own definition). */
static int64_t xq16(void)
{
	const int64_t p = (int64_t)master();
	const int64_t f = (int64_t)FRAC[TRANSPORT];

	return (XDIR < 0) ? (((p + 1) << 16) - f) : (((p - 1) << 16) + f);
}

/* Drive the audio thread's command directly, for whole blocks. */
static void cmd_blocks(uint32_t cmd, uint32_t blocks)
{
	C.scr_cmd = cmd;
	step(blocks);
}

#define CMD_REST (ST_SCR_CMD_ON)
#define CMD_FWD  (ST_SCR_CMD_ON | ST_SCR_CMD_FWD)
#define CMD_BACK (ST_SCR_CMD_ON | ST_SCR_CMD_BACK)
#define CMD_FWDS (ST_SCR_CMD_ON | ST_SCR_CMD_FWD | ST_SCR_CMD_SCRUB)
#define CMD_BAKS (ST_SCR_CMD_ON | ST_SCR_CMD_BACK | ST_SCR_CMD_SCRUB)

/* Two minutes of tape, so that nothing here runs into the end of the song
 * unless the case is about the end of the song. */
#define SCG_SONG 5760000u

static void machine(int half, uint32_t start_ms)
{
	rig_init(half);
	machine_init(SCG_SONG);
	set_rate(rate_for_half(half));
	step((start_ms * 1000u) / BLOCK_US);
}

/* Storage that is never the limit: reads complete inside the block that asks
 * for them. For the cases whose subject is arithmetic, not storage. */
static void instant_storage(void)
{
	ST.avail_us = 400000u;
}

static uint32_t g_jumps;

/* One audio block, with whatever control passes are due before it. */
static void run_block(void)
{
	while (R.next_pass_us <= R.t_us) {
		control_pass();
	}
	step(1u);
	R.t_us += BLOCK_US;
}

/* ====================================================================== */
/* A. THE GESTURE                                                          */
/* ====================================================================== */

typedef struct {
	st_scr_ctl_t c;
	st_scr_out_t o;
	uint32_t     now;
	int          engages, releases, turns, scrubs, conflicts, consumed;
} gest_t;

static void gest_pass(gest_t *g, bool fn, enum vol_btn raw, enum vol_btn deb, bool playing)
{
	st_scr_in_t in;

	memset(&in, 0, sizeof(in));
	in.function_down = fn;
	in.stem_song     = true;
	in.playing       = playing;
	in.vraw          = raw;
	in.vdeb          = deb;
	in.now_ms        = g->now;
	st_scr_ctl_service(&g->c, &in, &g->o);
	g->now += 8u;
	g->engages   += g->o.engaged ? 1 : 0;
	g->releases  += g->o.released ? 1 : 0;
	g->turns     += g->o.turned ? 1 : 0;
	g->scrubs    += g->o.scrub_edge ? 1 : 0;
	g->conflicts += g->o.conflict ? 1 : 0;
	g->consumed  += g->o.rocker_consumed ? 1 : 0;
}
static void gest_run(gest_t *g, bool fn, enum vol_btn b, uint32_t ms)
{
	uint32_t t;

	for (t = 0; t < ms; t += 8u) {
		gest_pass(g, fn, b, b, true);
	}
}

static void case_gesture(void)
{
	gest_t g;
	st_scr_out_t first;
	uint32_t i, diff = 0;

	CASE("the gesture: FUNCTION alone is nothing; FUNCTION + rocker is a session; "
	     "it ends with FUNCTION; scrub needs one direction held four seconds");

	/* FUNCTION alone, a thousand passes */
	memset(&g, 0, sizeof(g));
	st_scr_ctl_reset(&g.c);
	gest_pass(&g, true, VOL_NONE, VOL_NONE, true);
	first = g.o;
	for (i = 0; i < 1000u; i++) {
		gest_pass(&g, true, VOL_NONE, VOL_NONE, true);
		if (memcmp(&first, &g.o, sizeof(first)) != 0) {
			diff++;
		}
	}
	CHECK(diff == 0u, "FUNCTION alone: the output changed on %u of 1000 passes",
	      (unsigned)diff);
	CHECK(!g.o.session && !g.o.function_consumed && !g.o.rocker_consumed &&
	      st_scr_cmd(&g.o) == 0u && g.engages == 0,
	      "FUNCTION alone: no session, nothing consumed, no command");
	/* the Volume buttons under FUNCTION are not the tape's */
	gest_run(&g, true, VOL_UP, 200u);
	gest_run(&g, true, VOL_DOWN, 200u);
	gest_run(&g, true, VOL_BOTH, 200u);
	CHECK(g.engages == 0 && g.consumed == 0,
	      "FUNCTION + a Volume button is not a scratch and is not withheld");
	gest_run(&g, false, VOL_NONE, 100u);

	/* the session */
	memset(&g, 0, sizeof(g));
	st_scr_ctl_reset(&g.c);
	gest_run(&g, true, VOL_NONE, 100u);
	gest_pass(&g, true, VOL_TEMPO_DOWN, VOL_NONE, true);   /* raw, not yet debounced */
	CHECK(!g.o.session && g.o.rocker_consumed,
	      "the first raw rocker sample under FUNCTION is withheld before any session");
	gest_pass(&g, true, VOL_TEMPO_DOWN, VOL_NONE, true);
	gest_pass(&g, true, VOL_TEMPO_DOWN, VOL_TEMPO_DOWN, true);
	CHECK(g.o.session && g.o.engaged && g.o.dir == -1 && g.o.function_consumed,
	      "the debounced rocker under FUNCTION opens a session, direction -1");
	CHECK(st_scr_cmd(&g.o) == CMD_BACK, "and the command is ON|BACK (0x%x)",
	      (unsigned)st_scr_cmd(&g.o));
	gest_run(&g, true, VOL_NONE, 40u);
	CHECK(g.o.session && g.o.dir == 0 && st_scr_cmd(&g.o) == CMD_REST,
	      "rocker at rest, FUNCTION held: still a session, at rest");
	gest_run(&g, true, VOL_TEMPO_UP, 40u);
	CHECK(g.o.dir == 1 && g.turns == 1, "the other way is a turn (turns=%d)", g.turns);
	gest_run(&g, true, VOL_TEMPO_UP, 40u);
	gest_run(&g, true, VOL_NONE, 40u);
	gest_run(&g, true, VOL_TEMPO_UP, 40u);
	CHECK(g.turns == 1, "the same way again is not a turn (turns=%d)", g.turns);
	/* FUNCTION up with the rocker still down */
	gest_pass(&g, false, VOL_TEMPO_UP, VOL_TEMPO_UP, true);
	CHECK(!g.o.session && g.o.released && st_scr_cmd(&g.o) == 0u,
	      "FUNCTION up ends the session on that pass");
	CHECK(g.o.rocker_consumed, "the rest of that rocker press is still withheld");
	gest_run(&g, false, VOL_TEMPO_UP, 300u);
	CHECK(g.o.rocker_consumed && !g.o.session, "for as long as it stays down");
	gest_run(&g, false, VOL_NONE, 40u);
	gest_pass(&g, false, VOL_TEMPO_UP, VOL_TEMPO_UP, true);
	CHECK(!g.o.rocker_consumed && !g.o.rocker_owned,
	      "and a fresh rocker press with FUNCTION up is nobody's but the pitch control's");
	CHECK(g.engages == 1 && g.releases == 1, "one session in all (%d/%d)", g.engages,
	      g.releases);

	/* the rocker first */
	memset(&g, 0, sizeof(g));
	st_scr_ctl_reset(&g.c);
	gest_run(&g, false, VOL_TEMPO_UP, 100u);
	gest_run(&g, true, VOL_TEMPO_UP, 600u);
	CHECK(g.engages == 0 && g.conflicts == 1,
	      "rocker down BEFORE FUNCTION is not a scratch (engages=%d conflicts=%d)",
	      g.engages, g.conflicts);
	gest_run(&g, true, VOL_NONE, 40u);
	gest_run(&g, true, VOL_TEMPO_UP, 40u);
	CHECK(g.engages == 1, "released and pressed again under the same FUNCTION hold, it is");
	gest_run(&g, false, VOL_NONE, 40u);

	/* nothing turning */
	memset(&g, 0, sizeof(g));
	st_scr_ctl_reset(&g.c);
	for (i = 0; i < 10u; i++) {
		gest_pass(&g, true, VOL_NONE, VOL_NONE, false);
	}
	for (i = 0; i < 40u; i++) {
		gest_pass(&g, true, VOL_TEMPO_DOWN, VOL_TEMPO_DOWN, false);
	}
	CHECK(g.engages == 0 && g.conflicts == 1 && g.consumed == 40,
	      "stopped: no session, counted once, and the rocker still withheld "
	      "(engages=%d conflicts=%d consumed=%d)", g.engages, g.conflicts, g.consumed);
	/* the song stops under a session */
	memset(&g, 0, sizeof(g));
	st_scr_ctl_reset(&g.c);
	gest_run(&g, true, VOL_NONE, 40u);
	gest_run(&g, true, VOL_TEMPO_DOWN, 80u);
	gest_pass(&g, true, VOL_TEMPO_DOWN, VOL_TEMPO_DOWN, false);
	CHECK(g.releases == 1 && !g.o.session,
	      "playback stopping ends the session with FUNCTION still down");

	/* scrub */
	memset(&g, 0, sizeof(g));
	st_scr_ctl_reset(&g.c);
	gest_run(&g, true, VOL_NONE, 40u);
	gest_run(&g, true, VOL_TEMPO_UP, ST_SCR_SCRUB_HOLD_MS - 16u);
	CHECK(!g.o.scrub && g.scrubs == 0, "not scrub before %u ms", ST_SCR_SCRUB_HOLD_MS);
	gest_run(&g, true, VOL_TEMPO_UP, 40u);
	CHECK(g.o.scrub && g.scrubs == 1 && st_scr_cmd(&g.o) == CMD_FWDS,
	      "one direction held %u ms: scrub", ST_SCR_SCRUB_HOLD_MS);
	gest_run(&g, true, VOL_TEMPO_UP, 3000u);
	CHECK(g.scrubs == 1, "and it is reported once");
	gest_run(&g, true, VOL_TEMPO_DOWN, 40u);
	CHECK(!g.o.scrub && st_scr_cmd(&g.o) == CMD_BACK,
	      "a change of direction is scratch speed again");
	gest_run(&g, true, VOL_TEMPO_DOWN, ST_SCR_SCRUB_HOLD_MS - 200u);
	gest_run(&g, true, VOL_NONE, 40u);
	gest_run(&g, true, VOL_TEMPO_DOWN, ST_SCR_SCRUB_HOLD_MS - 200u);
	CHECK(g.scrubs == 1, "coming to rest restarts the count (scrubs=%d)", g.scrubs);
	for (i = 0; i < 40u; i++) {
		gest_run(&g, true, (i & 1u) ? VOL_TEMPO_DOWN : VOL_TEMPO_UP,
			 ST_SCR_SCRUB_HOLD_MS - 104u);
	}
	CHECK(g.scrubs == 1, "forty alternations, each just short of the hold: never scrub "
	      "(scrubs=%d)", g.scrubs);
	gest_run(&g, false, VOL_NONE, 40u);
	CHECK(!g.o.scrub && !g.o.session, "FUNCTION up leaves scrub too");
}

/* A.2 -- through the whole control pass and the audio machine */
static void case_function_alone_is_inaudible(void)
{
	uint32_t pos_plain, frac_plain, reads_plain;

	CASE("FUNCTION held alone for three seconds: the tape, the fraction and the "
	     "storage are bit for bit what they are without it");
	machine(-3, 500u);
	run_ms(3000u);
	pos_plain = master();
	frac_plain = FRAC[TRANSPORT];
	reads_plain = ST.reads;

	machine(-3, 500u);
	R.fn = true;
	run_ms(3000u);
	CHECK(master() == pos_plain && FRAC[TRANSPORT] == frac_plain,
	      "position %u.%05u with FUNCTION held, %u.%05u without", (unsigned)master(),
	      (unsigned)FRAC[TRANSPORT], (unsigned)pos_plain, (unsigned)frac_plain);
	CHECK(ST.reads == reads_plain, "reads %u against %u", (unsigned)ST.reads,
	      (unsigned)reads_plain);
	CHECK(O.scr_blocks == 0u && D.turns == 0u && R.scr_engages == 0 && C.scr_cmd == 0u,
	      "no block was the hand's, nothing turned, no command was published");
	CHECK(R.pitch_clicks == 0 && R.half == -3, "the pitch is untouched");
	R.fn = false;
	run_ms(200u);
	check_invariants("FUNCTION alone");
}

static void case_engage_and_release(void)
{
	static const int halves[] = { 0, -7, 5 };
	unsigned h;

	CASE("engage, turn, rest, release through the real control pass: no seek, no "
	     "restart, no pitch click; the transport returns to its own rate exactly");
	for (h = 0; h < 3u; h++) {
		const int half = halves[h];
		const uint32_t rate = rate_for_half(half);
		uint32_t pos_eng, blocks_to_active, pos_rel, t;
		int64_t x_before;

		machine(half, 800u);
		g_jumps = 0u;
		R.fn = true;
		run_ms(240u);
		CHECK(!SCR.active, "half %+d: FUNCTION alone engaged the transport", half);
		pos_eng = master();
		x_before = xq16();
		R.ain1 = A_RDOWN;
		blocks_to_active = 0u;
		for (t = 0; t < 40u && !SCR.active; t++) {
			run_block();
			blocks_to_active++;
		}
		CHECK(SCR.active && R.scr_engages == 1,
		      "half %+d: the session never reached the audio thread", half);
		printf("    half %+d: rocker down -> first block under the hand: %u blocks "
		       "(%u ms); -> full reverse: 3 blocks more\n", half,
		       (unsigned)blocks_to_active,
		       (unsigned)(blocks_to_active * BLOCK_US / 1000u));
		/* three 8 ms passes of debounce, one pass of quantisation, one block */
		CHECK(blocks_to_active <= 7u,
		      "half %+d: %u blocks (%u ms) from the rocker to the first block under "
		      "the hand", half, (unsigned)blocks_to_active,
		      (unsigned)(blocks_to_active * BLOCK_US / 1000u));
		CHECK(master() >= pos_eng && xq16() >= x_before,
		      "half %+d: engaging moved the tape BACK before the hand had slowed it "
		      "(%u -> %u)", half, (unsigned)pos_eng, (unsigned)master());
		CHECK((uint32_t)(xq16() - x_before) <=
		      (uint64_t)rate * BLK_FRAMES * (blocks_to_active + 1u),
		      "half %+d: engaging moved the tape further than playing would have", half);
		/* now watch every block for a seek */
		{
			uint32_t i;
			const int64_t lim = ((int64_t)rate * BLK_FRAMES) + (3 << 16);

			for (i = 0; i < 700u; i++) {
				const int64_t x0 = xq16();
				int64_t d;

				if (i == 150u) {
					R.ain1 = A_IDLE;
				} else if (i == 260u) {
					R.ain1 = A_RUP;
				} else if (i == 380u) {
					R.ain1 = A_RDOWN;
				} else if (i == 520u) {
					R.fn = false;          /* rocker still down */
				} else if (i == 600u) {
					R.ain1 = A_IDLE;
				}
				run_block();
				d = xq16() - x0;
				if (d > lim || d < -lim) {
					g_jumps++;
				}
				if (i == 140u) {
					CHECK(SCR.v_q16 == -(int32_t)rate,
					      "half %+d: backward scratch is %d, want exactly "
					      "-%u (the song's own rate, once)", half,
					      (int)SCR.v_q16, (unsigned)rate);
					CHECK(master() < pos_eng,
					      "half %+d: the tape did not go backwards", half);
				}
				if (i == 250u) {
					CHECK(SCR.active && SCR.v_q16 == 0,
					      "half %+d: rocker at rest, velocity %d", half,
					      (int)SCR.v_q16);
				}
				if (i == 370u) {
					CHECK(SCR.v_q16 == (int32_t)rate,
					      "half %+d: forward scratch is %d, want %u", half,
					      (int)SCR.v_q16, (unsigned)rate);
				}
				if (i == 519u) {
					pos_rel = master();
					(void)pos_rel;
				}
			}
		}
		pos_rel = master();
		CHECK(g_jumps == 0u, "half %+d: %u blocks moved the tape further than any "
		      "velocity allows -- a seek", half, (unsigned)g_jumps);
		CHECK(!SCR.active && R.scr_releases == 1 && C.scr_cmd == 0u,
		      "half %+d: the hand is off (active=%d releases=%d)", half,
		      (int)SCR.active, R.scr_releases);
		CHECK(XDIR == 1, "half %+d: the cursors are back in the forward spelling", half);
		CHECK(R.pitch_clicks == 0 && R.half == half && C.rate_q16 == rate,
		      "half %+d: the pitch was touched (clicks=%d half=%d)", half,
		      R.pitch_clicks, R.half);
		{
			const int64_t x0 = xq16();

			const int64_t want = (int64_t)rate * BLK_FRAMES * 200;
			/* above 1x the resampler's forced frame at a sector join
			 * can drop a whole frame (st_rs_cursor.h; since st57, and
			 * not the hand's doing): one per join at most */
			const int64_t slack = (half > 0)
				? ((want >> 16) / FPS + 2) * (int64_t)ST_RS_ONE : 0;

			step(200u);
			CHECK(xq16() - x0 <= want && xq16() - x0 >= want - slack,
			      "half %+d: after release 200 blocks travelled %lld Q16, want "
			      "%lld -- the transport's own rate, exactly", half,
			      (long long)(xq16() - x0), (long long)want);
			CHECK(master() > pos_rel, "half %+d: it plays on from where it was left",
			      half);
		}
		/* and the rocker is the pitch control again */
		R.ain1 = A_RUP;
		run_ms(120u);
		R.ain1 = A_IDLE;
		run_ms(120u);
		CHECK(R.pitch_clicks == 1, "half %+d: the bare rocker afterwards is one pitch "
		      "step (clicks=%d)", half, R.pitch_clicks);
		check_invariants("engage and release");
		CHECK(O.back_checked > 20000u && O.back_bad == 0u,
		      "half %+d: %u samples rendered backward, %u were not the tape at the "
		      "cursor", half, (unsigned)O.back_checked, (unsigned)O.back_bad);
		/* a turn's one read a stem can arrive a block or two late in
		 * this storage model when the turn falls beside a batch edge */
		CHECK(O.scr_stalled <= 4u,
		      "half %+d: %u blocks stalled under the hand on healthy storage", half,
		      (unsigned)O.scr_stalled);
	}
}

/* ====================================================================== */
/* B. ONE AUTHORITATIVE POSITION                                           */
/* ====================================================================== */

static void case_retrace(void)
{
	static const int halves[] = { 0, -3, -12, 5 };
	unsigned h, n;

	CASE("back for N blocks then forward for N: the tape is where it started, to "
	     "the fraction; at rest it does not creep");
	for (h = 0; h < 4u; h++) {
		const int half = halves[h];

		for (n = 6u; n <= 126u; n += 40u) {
			int64_t x0, x1;
			uint32_t r0;

			machine(half, 900u);
			instant_storage();             /* a stalled block moves nothing: this
							* case is about the blocks that move */
			cmd_blocks(CMD_FWD, 8u);        /* under the hand, at the song's speed */
			x0 = xq16();
			O.scr_stalled = 0u;
			r0 = D.runs;
			cmd_blocks(CMD_BACK, n);
			CHECK(xq16() < x0, "half %+d n=%u: backward did not go backward", half, n);
			cmd_blocks(CMD_FWD, n);
			x1 = xq16();
			if (half <= 0) {
				CHECK(x1 == x0, "half %+d n=%u: back and forth landed %lld Q16 "
				      "(%lld frames) from where it began", half, n,
				      (long long)(x1 - x0), (long long)((x1 - x0) >> 16));
			} else {
				/* above 1x the resampler's forced frame at a sector
				 * join may drop a whole frame (st_rs_cursor.h, both
				 * directions, since st57, and not the hand's doing):
				 * one per join walked at most */
				const int64_t joins = (int64_t)(2u * n * BLK_FRAMES * 2u / FPS + 2u);

				CHECK(x1 - x0 <= (joins << 16) && x0 - x1 <= (joins << 16),
				      "half %+d n=%u: back and forth landed %lld frames off "
				      "(%lld sector joins walked)", half, n,
				      (long long)((x1 - x0) >> 16), (long long)joins);
			}
			CHECK(D.runs > r0 && O.scr_stalled == 0u,
			      "half %+d n=%u: nothing was rendered, or %u blocks stalled", half,
			      n, (unsigned)O.scr_stalled);
			check_invariants("retrace");
		}
	}

	/* at rest */
	for (h = 0; h < 4u; h++) {
		int64_t x0;
		uint32_t p0, f0, reads0;

		machine(halves[h], 900u);
		cmd_blocks(CMD_BACK, 30u);
		cmd_blocks(CMD_REST, 6u);
		CHECK(SCR.v_q16 == 0, "half %+d: not at rest (%d)", halves[h], (int)SCR.v_q16);
		x0 = xq16();
		p0 = master();
		f0 = FRAC[TRANSPORT];
		reads0 = ST.reads;
		cmd_blocks(CMD_REST, 2000u);
		CHECK(xq16() == x0 && master() == p0 && FRAC[TRANSPORT] == f0,
		      "half %+d: 10 s at rest moved the tape (%u.%05u -> %u.%05u)", halves[h],
		      (unsigned)p0, (unsigned)f0, (unsigned)master(), (unsigned)FRAC[TRANSPORT]);
		CHECK(O.rest_moved == 0u, "half %+d: %u runs at rate 0 consumed tape",
		      halves[h], (unsigned)O.rest_moved);
		CHECK(ST.reads - reads0 <= 2u * NS, "half %+d: %u reads while standing still",
		      halves[h], (unsigned)(ST.reads - reads0));
		CHECK(O.scr_runs_max <= 16u, "half %+d: %u runs in a block at rest", halves[h],
		      (unsigned)O.scr_runs_max);
		cmd_blocks(CMD_FWD, 40u);
		CHECK(xq16() > x0, "half %+d: it does not move on from rest", halves[h]);
		check_invariants("at rest");
	}
}

static uint32_t g_seed;
static uint32_t rnd(void)
{
	g_seed = g_seed * 1664525u + 1013904223u;
	return g_seed >> 8;
}

static void case_a_thousand_turns(void)
{
	static const int halves[] = { 0, -5 };
	unsigned h;

	CASE("a thousand changes of direction: the position is the sum of what was "
	     "commanded, to the fraction, and four stems are one");
	for (h = 0; h < 2u; h++) {
		int64_t x0;
		uint32_t i, turns0;

		machine(halves[h], 4000u);
		cmd_blocks(CMD_FWD, 4u);
		x0 = xq16();
		O.travel_q16 = 0;
		turns0 = D.turns;
		g_seed = 0x5eed0000u + h;
		for (i = 0; i < 1000u; i++) {
			const uint32_t r = rnd();
			const uint32_t cmd = (i & 1u) ? CMD_BACK : CMD_FWD;

			/* short, uneven, and sometimes through a rest */
			cmd_blocks(cmd, 1u + r % 9u);
			if ((r >> 8) % 5u == 0u) {
				cmd_blocks(CMD_REST, 1u + (r >> 12) % 6u);
			}
		}
		CHECK(D.turns - turns0 > 600u, "half %+d: only %u turns happened", halves[h],
		      (unsigned)(D.turns - turns0));
		CHECK(xq16() - x0 == O.travel_q16,
		      "half %+d: the tape is %lld Q16 from the start but %lld was commanded "
		      "-- %lld lost over %u turns", halves[h], (long long)(xq16() - x0),
		      (long long)O.travel_q16, (long long)(xq16() - x0 - O.travel_q16),
		      (unsigned)(D.turns - turns0));
		check_invariants("a thousand turns");
		CHECK(O.back_bad == 0u, "half %+d: %u backward samples off the tape", halves[h],
		      (unsigned)O.back_bad);
	}
}

/* ====================================================================== */
/* C. STORAGE                                                              */
/* ====================================================================== */

static void case_storage(void)
{
	uint32_t reads_fwd, reads_back, stall_fwd, stall_back;
	uint32_t period;

	CASE("storage: sustained backward costs what forward costs; a turn costs at "
	     "most one read a stem and never empties the ring");

	/* sustained, 12 s each way, from the same stretch of tape */
	machine(0, 20000u);
	ST.reads = 0u;
	O.stalled_blocks = 0u;
	cmd_blocks(CMD_FWD, 2250u);
	reads_fwd = ST.reads;
	stall_fwd = (uint32_t)O.stalled_blocks;

	machine(0, 32000u);
	ST.reads = 0u;
	O.stalled_blocks = 0u;
	O.scr_stalled = 0u;
	cmd_blocks(CMD_BACK, 2250u);
	reads_back = ST.reads;
	stall_back = O.scr_stalled;
	printf("    12 s at 1x: forward %u reads (%u stalled blocks), backward %u reads "
	       "(%u stalled blocks)\n", (unsigned)reads_fwd, (unsigned)stall_fwd,
	       (unsigned)reads_back, (unsigned)stall_back);
	CHECK(reads_back <= reads_fwd + reads_fwd / 20u + 2u * NS,
	      "sustained backward took %u reads against %u forward", (unsigned)reads_back,
	      (unsigned)reads_fwd);
	CHECK(stall_back <= stall_fwd + 4u, "sustained backward stalled %u blocks against %u",
	      (unsigned)stall_back, (unsigned)stall_fwd);
	CHECK(ST.stale * 20u <= ST.reads, "%u of %u backward reads were superseded",
	      (unsigned)ST.stale, (unsigned)ST.reads);
	/* four stems going backward are ONE cursor, walked once */
	CHECK(O.h_indep == 0u && O.h_locked > 2000u,
	      "going backward %u runs walked every lane on its own and %u shared one "
	      "cursor", (unsigned)O.h_indep, (unsigned)O.h_locked);
	check_invariants("sustained backward");

	/* scrub, backward, at the ceiling */
	machine(0, 32000u);
	ST.reads = 0u;
	O.scr_stalled = 0u;
	cmd_blocks(CMD_BAKS, 2250u);
	CHECK(ST.reads <= reads_back * 6u / 5u + 2u * NS,
	      "backward at the ceiling took %u reads; at 1x it took %u", (unsigned)ST.reads,
	      (unsigned)reads_back);
	CHECK((uint32_t)(-SCR.v_q16) == st_pitch_ceiling_q16(),
	      "backward scrub is %d, want -%u", (int)SCR.v_q16,
	      (unsigned)st_pitch_ceiling_q16());
	printf("    12 s backward at the ceiling (%u): %u reads, %u stalled blocks\n",
	       (unsigned)st_pitch_ceiling_q16(), (unsigned)ST.reads, (unsigned)O.scr_stalled);
	CHECK(O.scr_stalled <= 24u, "backward scrub stalled %u of 2250 blocks",
	      (unsigned)O.scr_stalled);
	check_invariants("backward scrub");

	/* alternation: every `period` blocks, for 15 s */
	for (period = 6u; period <= 96u; period *= 2u) {
		uint32_t i, turns, reads;
		const uint32_t total = 2800u;

		machine(0, 20000u);
		cmd_blocks(CMD_FWD, 8u);
		ST.reads = 0u;
		ST.stale = 0u;
		O.scr_stalled = 0u;
		D.turns = 0u;
		for (i = 0; i < total / period; i++) {
			cmd_blocks((i & 1u) ? CMD_FWD : CMD_BACK, period);
		}
		turns = D.turns;
		reads = ST.reads;
		printf("    alternating every %3u ms: %3u turns, %4u reads (%u.%u per turn), "
		       "%u stalled of %u blocks\n", (unsigned)(period * BLOCK_US / 1000u),
		       (unsigned)turns, (unsigned)reads, (unsigned)(reads / (turns ? turns : 1u)),
		       (unsigned)((reads * 10u / (turns ? turns : 1u)) % 10u),
		       (unsigned)O.scr_stalled, (unsigned)total);
		/* what the travel costs (one read a stem per batch walked, at most
		 * 1x for the whole time) plus one read a stem per turn */
		CHECK(reads <= (total * BLK_FRAMES / (FPS * REFILL) + 2u) * NS + turns * NS,
		      "alternating every %u blocks: %u reads for %u turns -- more than the "
		      "travel plus one a stem a turn", (unsigned)period, (unsigned)reads,
		      (unsigned)turns);
		CHECK(O.scr_stalled * 10u <= total,
		      "alternating every %u blocks: %u of %u blocks stalled", (unsigned)period,
		      (unsigned)O.scr_stalled, (unsigned)total);
		check_invariants("alternation");
	}

	/* A TURN NEVER COSTS THE BATCH BEING PLAYED. The head is put into the
	 * middle sector of a batch and pushed back and forth for 21 ms at a
	 * time -- half a sector of travel, so it never leaves the batch: the
	 * sector under the head must never be missed, nothing may stall, and
	 * the turns may cost no more than the neighbour reads the ring's shape
	 * allows (one a stem, plus the one read that was in flight when the
	 * command changed). */
	{
		uint32_t i;
		const uint32_t batch = FPS * REFILL;

		machine(0, 20000u);
		cmd_blocks(CMD_FWD, 8u);
		/* at nominal speed a block is 256 frames: one of the next few
		 * lands in the middle third of a batch */
		for (i = 0; i < 40u && (master() % batch < 520u || master() % batch >= 800u); i++) {
			cmd_blocks(CMD_FWD, 1u);
		}
		CHECK(master() % batch >= 520u && master() % batch < 800u,
		      "setup: the head is %u frames into its batch", (unsigned)(master() % batch));
		step(20u);                       /* let the ring settle (cmd unchanged: FWD)... */
		for (i = 0; i < 40u && (master() % batch < 520u || master() % batch >= 800u); i++) {
			cmd_blocks(CMD_FWD, 1u);
		}
		ST.reads = 0u;
		ST.stale = 0u;
		O.scr_stalled = 0u;
		for (i = 0; i < 100u; i++) {
			const uint32_t b0 = master() / batch;

			cmd_blocks((i & 1u) ? CMD_FWD : CMD_BACK, 4u);
			if (master() / batch != b0) {
				CHECK(false, "setup: the wiggle left its batch on turn %u", (unsigned)i);
				break;
			}
		}
		CHECK(O.scr_stalled == 0u,
		      "wiggling inside one batch: %u stalled blocks", (unsigned)O.scr_stalled);
		printf("    100 turns inside one batch: %u reads (%u superseded in flight)\n",
		       (unsigned)ST.reads, (unsigned)ST.stale);
		CHECK(ST.reads <= 100u * (NS + 1u), "wiggling inside one batch took %u reads",
		      (unsigned)ST.reads);
		check_invariants("wiggle");
	}

	/* AND A COMMAND THAT CHANGES FASTER THAN THE TAPE CAN TURN -- every two
	 * blocks, which no debounced rocker can produce -- is still SAFE. It
	 * may stall (storage is being pointed one way and the other before
	 * either read is used); it may never play the wrong audio, separate
	 * the stems, or hold the hand on the tape. */
	{
		uint32_t i;

		machine(0, 20000u);
		cmd_blocks(CMD_FWD, 8u);
		O.scr_stalled = 0u;
		for (i = 0; i < 600u; i++) {
			cmd_blocks((i & 1u) ? CMD_FWD : CMD_BACK, 2u);
		}
		printf("    a command flipped every 10.7 ms for 6.4 s: %u of 1200 blocks "
		       "stalled\n", (unsigned)O.scr_stalled);
		CHECK(O.scr_stalled < 900u, "the flip-flop command livelocked storage: %u of "
		      "1200 blocks stalled", (unsigned)O.scr_stalled);
		C.scr_cmd = 0u;
		step(10u);
		CHECK(!SCR.active && XDIR == 1, "and the hand could not let go");
		step(200u);
		check_invariants("flip-flop command");
		check_all_audible("after a flip-flop command");
	}

	/* HUMAN-SHAPED: pushes of 27..400 ms, a rest after one in three. The
	 * figures are the storage MODEL's and are printed for the record; the
	 * bound is loose on purpose -- what it guards is the policy
	 * (st_xport_want_dir()), whose absence roughly decuples it. */
	{
		uint32_t trial, stalled = 0u, blocks = 0u, cmds = 0u, reads = 0u;

		for (trial = 0; trial < 40u; trial++) {
			int dir;
			uint32_t g;

			machine(0, 8000u + trial * 37u);
			g_seed = 1234u + trial;
			ST.reads = 0u;
			O.scr_stalled = 0u;
			O.scr_blocks = 0u;
			dir = (rnd() & 1u) ? 1 : -1;
			for (g = 0; g < 60u; g++) {
				const uint32_t r = rnd();

				cmd_blocks(dir > 0 ? CMD_FWD : CMD_BACK, 5u + r % 70u);
				cmds++;
				if ((r >> 8) % 3u == 0u) {
					cmd_blocks(CMD_REST, 5u + (r >> 12) % 60u);
					cmds++;
					if ((r >> 20) & 1u) {
						dir = -dir;
					}
				} else {
					dir = -dir;
				}
			}
			stalled += O.scr_stalled;
			blocks += O.scr_blocks;
			reads += ST.reads;
			check_invariants("human-shaped scratching");
		}
		printf("    human-shaped: %u commands over %u s under the hand: %u blocks "
		       "stalled (%u.%02u%%), %u reads/s (ordinary 1x playback: %u)\n",
		       (unsigned)cmds, (unsigned)(blocks * BLOCK_US / 1000000u), (unsigned)stalled,
		       (unsigned)(stalled * 100u / blocks),
		       (unsigned)((stalled * 10000u / blocks) % 100u),
		       (unsigned)((uint64_t)reads * 1000000u / ((uint64_t)blocks * BLOCK_US)),
		       (unsigned)((uint64_t)reads_fwd * 1000000u / (2250u * (uint64_t)BLOCK_US)));
		CHECK(stalled * 10u <= cmds, "human-shaped scratching stalled %u blocks over %u "
		      "commands", (unsigned)stalled, (unsigned)cmds);
		CHECK((uint64_t)reads * 2250u <= (uint64_t)reads_fwd * blocks * 11u / 10u,
		      "human-shaped scratching read more than ordinary playback does (%u reads "
		      "in %u blocks against %u in 2250)", (unsigned)reads, (unsigned)blocks,
		      (unsigned)reads_fwd);
	}
}

static void case_starvation(void)
{
	uint32_t k;

	CASE("starvation under the hand: a late stem stalls everyone together, a dead "
	     "one goes silent and keeps its place, and nothing ever separates");

	/* one stem dead for 600 ms while travelling backward */
	machine(0, 20000u);
	cmd_blocks(CMD_BACK, 40u);
	ST.blackout_us[2] = 600000;
	{
		const uint64_t aud0 = O.audible[0];
		const uint32_t p0 = master();

		cmd_blocks(CMD_BACK, 120u);
		CHECK(O.audible[0] > aud0 && master() < p0,
		      "one stem dead: the other three stopped (audible %llu -> %llu, "
		      "master %u -> %u)", (unsigned long long)aud0,
		      (unsigned long long)O.audible[0], (unsigned)p0, (unsigned)master());
	}
	cmd_blocks(CMD_BACK, 200u);
	check_invariants("one stem dead, backward");
	CHECK(S[2].song_frame == master() && FRAC[2] == FRAC[TRANSPORT],
	      "the dead stem came back somewhere else (%u against %u)",
	      (unsigned)S[2].song_frame, (unsigned)master());
	{
		const uint64_t a2 = O.audible[2];

		cmd_blocks(CMD_BACK, 60u);
		CHECK(O.audible[2] > a2, "the dead stem never sounded again");
	}

	/* every stem dead, in each direction and at rest: a stall moves nothing */
	for (k = 0; k < 3u; k++) {
		const uint32_t cmd = (k == 0u) ? CMD_FWD : (k == 1u) ? CMD_BACK : CMD_REST;
		uint32_t s, p0, f0;

		machine(-4, 20000u);
		cmd_blocks(cmd, 30u);
		/* walk until a miss is certain: kill storage and drain the ring */
		for (s = 0; s < NS; s++) {
			ST.blackout_us[s] = 3000000;
		}
		cmd_blocks(cmd, 200u);
		p0 = master();
		f0 = FRAC[TRANSPORT];
		cmd_blocks(cmd, 100u);
		CHECK(master() == p0 && FRAC[TRANSPORT] == f0,
		      "all storage dead, cmd %x: the tape moved while stalled (%u.%05u -> "
		      "%u.%05u)", (unsigned)cmd, (unsigned)p0, (unsigned)f0, (unsigned)master(),
		      (unsigned)FRAC[TRANSPORT]);
		/* THE EXIT DOES NOT WAIT FOR STORAGE */
		C.scr_cmd = 0u;
		step(12u);
		CHECK(!SCR.active && XDIR == 1,
		      "all storage dead, cmd %x: the hand could not let go (active=%d "
		      "xdir=%d)", (unsigned)cmd, (int)SCR.active, (int)XDIR);
		for (s = 0; s < NS; s++) {
			ST.blackout_us[s] = 0;
		}
		step(400u);
		check_invariants("all storage dead");
		check_all_audible("after all storage was dead");
	}
}

/* ====================================================================== */
/* D. LOOPS AND PITCH                                                      */
/* ====================================================================== */

static void case_loops(void)
{
	static const int halves[] = { 0, -5, 5 };
	unsigned h, mode;

	CASE("loops: backward the tape wraps at loop start to the loop's last frame, "
	     "the window does not move, and release carries on inside it");
	for (h = 0; h < 3u; h++) {
		for (mode = 0; mode < 2u; mode++) {
			const int half = halves[h];
			uint32_t lo, hi, i, out = 0u, bw0, laps0, pos;
			char what[80];

			snprintf(what, sizeof(what), "half %+d, %s loop", half,
				 mode ? "latched" : "momentary");
			machine(half, 3000u);
			if (mode) {
				(void)latch_loop_from_buttons();
			} else {
				R.ain0 = T_PLAY;
				run_ms(900u);
			}
			CHECK(C.loop_active, "%s: setup -- no loop", what);
			lo = C.lp_lo;
			hi = C.lp_hi;
			run_ms(2500u);                 /* a lap or so of ordinary looping */

			/* the hand, backward, for several laps */
			R.fn = true;
			run_ms(60u);
			if (!mode) {
				/* PLAY IS STILL DOWN, SO FUNCTION HAS JUST LATCHED THE
				 * LOOP: PLAY held + FUNCTION is the latch gesture, and
				 * it is the latch gesture whatever FUNCTION goes on to
				 * do. A hand on the tape inside a MOMENTARY loop
				 * therefore does not exist -- the loop is latched from
				 * the moment the hand arrives, and PLAY can be let go. */
				CHECK(R.ctl.loop.state == ST_LOOP_LATCHED,
				      "%s: FUNCTION over a held PLAY did not latch the loop", what);
				R.ain0 = T_IDLE;
				run_ms(60u);
				CHECK(C.loop_active && R.loop_exits == 0,
				      "%s: letting go of PLAY released the latched loop", what);
			}
			R.ain1 = A_RDOWN;
			bw0 = D.back_wraps;
			{
				uint32_t pmin = UINT32_MAX, pmax = 0u, low_landings = 0u;
				const uint32_t st0 = O.scr_stalled;

				for (i = 0; i < 1400u; i++) {
					const uint32_t w0 = D.back_wraps;

					run_block();
					if (SCR.active && (master() < lo || master() >= hi)) {
						out++;
					}
					if (SCR.active && SCR.v_q16 < 0) {
						if (master() < pmin) {
							pmin = master();
						}
						if (master() > pmax) {
							pmax = master();
						}
					}
					/* the block a backward wrap happened in ends
					 * near the TOP of the window */
					if (D.back_wraps != w0 && master() + 2u * BLK_FRAMES < hi) {
						low_landings++;
					}
				}
				CHECK(pmax - pmin >= (hi - lo) - 2u * BLK_FRAMES,
				      "%s: going backward the tape covered %u of the window's %u "
				      "frames", what, (unsigned)(pmax - pmin), (unsigned)(hi - lo));
				CHECK(low_landings == 0u, "%s: %u backward wraps did not land at the "
				      "top of the window", what, (unsigned)low_landings);
				/* the far side of the wrap is fetched while the head is
				 * still in the entry pin (st_xport_back_req()): without
				 * that every backward lap stalls three to six blocks */
				CHECK(O.scr_stalled - st0 <= (D.back_wraps - bw0) + 4u,
				      "%s: %u blocks stalled over %u backward laps", what,
				      (unsigned)(O.scr_stalled - st0),
				      (unsigned)(D.back_wraps - bw0));
			}
			CHECK(R.scr_engages == 1, "%s: no session", what);
			CHECK(D.back_wraps - bw0 >= 2u, "%s: only %u backward wraps in 7.5 s",
			      what, (unsigned)(D.back_wraps - bw0));
			CHECK(out == 0u, "%s: the tape was outside the window on %u blocks", what,
			      (unsigned)out);
			CHECK(C.loop_active && C.lp_lo == lo && C.lp_hi == hi,
			      "%s: the window moved (%u..%u -> %u..%u)", what, (unsigned)lo,
			      (unsigned)hi, (unsigned)C.lp_lo, (unsigned)C.lp_hi);
			CHECK(R.loop_exits == 0, "%s: the loop was released", what);

			/* at rest, then FUNCTION + Volume: the loop's resize still works */
			R.ain1 = A_IDLE;
			run_ms(120u);
			{
				const uint8_t idx0 = R.ctl.loop.length_index;

				R.ain1 = A_VDOWN;
				run_ms(120u);
				R.ain1 = A_IDLE;
				run_ms(160u);
				CHECK(R.ctl.loop.length_index + 1u == idx0 && C.lp_lo == lo,
				      "%s: FUNCTION + Vol- with the tape at rest did not halve "
				      "the loop (index %u -> %u)", what, (unsigned)idx0,
				      (unsigned)R.ctl.loop.length_index);
				CHECK(R.so.session, "%s: and the session is still open", what);
				R.ain1 = A_VUP;
				run_ms(120u);
				R.ain1 = A_IDLE;
				run_ms(160u);
				CHECK(R.ctl.loop.length_index == idx0 && C.lp_hi == hi,
				      "%s: FUNCTION + Vol+ did not restore it", what);
			}

			/* forward under the hand wraps the ordinary way */
			R.ain1 = A_RUP;
			laps0 = D.wraps + D.backstops;
			run_ms(2600u);
			CHECK(D.wraps + D.backstops > laps0, "%s: forward under the hand never "
			      "wrapped", what);

			/* release inside the loop */
			R.ain1 = A_RDOWN;
			run_ms(700u);
			R.fn = false;
			R.ain1 = A_IDLE;
			run_ms(60u);
			pos = master();
			CHECK(pos >= lo && pos < hi, "%s: released outside the window", what);
			O.laps = 0u;
			O.laps_exact = 0u;
			O.lap_valid = false;
			run_ms(12000u);
			CHECK(!SCR.active && C.loop_active, "%s: after release the loop is gone",
			      what);
			CHECK(O.laps >= 2u && O.laps_exact == O.laps,
			      "%s: after release %u of %u laps were exactly one loop long", what,
			      (unsigned)O.laps_exact, (unsigned)O.laps);
			check_invariants(what);
			CHECK(O.back_bad == 0u, "%s: %u backward samples off the tape", what,
			      (unsigned)O.back_bad);

			/* release the LOOP with the hand on the tape: the position stays */
			R.fn = true;
			run_ms(60u);
			R.ain1 = A_RDOWN;
			run_ms(300u);
			R.ain1 = A_IDLE;
			run_ms(80u);
			pos = master();
			/* FUNCTION is held, so a PLAY tap now would be the chord,
			 * not a release: FUNCTION comes up first, as a player
			 * would do it. The tape is at rest when it does. */
			R.fn = false;
			run_ms(16u);
			{
				const int64_t x0 = xq16();
				const uint32_t ex0 = (uint32_t)R.loop_exits;

				R.ain0 = T_PLAY;
				run_ms(120u);
				R.ain0 = T_IDLE;
				run_ms(40u);
				CHECK((uint32_t)R.loop_exits == ex0 + 1u && !C.loop_active,
				      "%s: the loop was not released", what);
				CHECK(xq16() - x0 <
				      (int64_t)st_pitch_ceiling_q16() * BLK_FRAMES * 40,
				      "%s: releasing the loop moved the tape %lld frames", what,
				      (long long)((xq16() - x0) >> 16));
				(void)pos;
			}
			R.fn = false;
			R.ain1 = A_IDLE;
			run_ms(400u);
			check_invariants(what);
		}
	}

	/* A TURN STANDING EXACTLY ON AN EDGE OF THE WINDOW STAYS IN IT. The
	 * turn re-spells the cursor one or two frames the other way; on
	 * loop_start going backward, or on the last frame going forward, that
	 * would be a frame outside the loop -- and from there nothing brings
	 * the tape back. */
	{
		uint32_t p, i, out = 0u;

		machine(0, 6000u);
		cmd_blocks(CMD_FWD, 8u);
		cmd_blocks(CMD_REST, 6u);            /* at rest, spelled forward */
		p = master();
		loop_on(p, p + 48000u);              /* the head is ON loop_start */
		step(2u);
		C.scr_cmd = CMD_BACK;
		for (i = 0; i < 400u; i++) {
			step(1u);
			if (master() < C.lp_lo || master() >= C.lp_hi) {
				out++;
			}
		}
		CHECK(out == 0u && D.back_wraps > 0u,
		      "turned backward ON loop start: outside the window on %u blocks "
		      "(%u backward wraps)", (unsigned)out, (unsigned)D.back_wraps);
		loop_off();
		C.scr_cmd = 0u;
		step(60u);
		check_invariants("a turn on loop start");

		machine(0, 6000u);
		cmd_blocks(CMD_BACK, 12u);
		cmd_blocks(CMD_REST, 6u);            /* at rest, spelled backward */
		p = master();
		loop_on(p + 1u - 48000u, p + 1u);    /* the head is ON the last frame */
		step(2u);
		C.scr_cmd = CMD_FWD;
		out = 0u;
		for (i = 0; i < 400u; i++) {
			step(1u);
			if (master() < C.lp_lo || master() >= C.lp_hi) {
				out++;
			}
		}
		CHECK(out == 0u, "turned forward ON the window's last frame: outside the "
		      "window on %u blocks", (unsigned)out);
		loop_off();
		C.scr_cmd = 0u;
		step(60u);
		check_invariants("a turn on the last frame of a loop");
	}

	/* A BACKWARD LAP ENDS AT LOOP START, NOT WHEN THE FADE'S COUNT SAYS SO.
	 * The fade counts output frames from the rate it was armed at. Here
	 * the rate keeps changing -- in and out of scrub -- so the count is
	 * wrong on many laps: when it is long the tape arrives early, and the
	 * boundary, not the countdown, must take the wrap. A tape left
	 * standing on loop start waiting for a count to run out is a run held
	 * at an edge, and inside a loop there are no edges. */
	{
		uint32_t i, p, bw0, out = 0u;

		machine(0, 6000u);
		cmd_blocks(CMD_FWD, 8u);
		p = master();
		loop_on(p, p + 12000u);
		step(120u);
		cmd_blocks(CMD_BACK, 30u);
		O.edge_holds = 0u;
		bw0 = D.back_wraps;
		for (i = 0; i < 160u; i++) {
			uint32_t b;

			C.scr_cmd = (i & 1u) ? CMD_BACK : CMD_BAKS;
			for (b = 0; b < 12u; b++) {
				step(1u);
				if (master() < C.lp_lo || master() >= C.lp_hi) {
					out++;
				}
			}
		}
		CHECK(D.back_wraps - bw0 > 30u, "only %u backward laps", (unsigned)(D.back_wraps - bw0));
		CHECK(O.edge_holds == 0u, "%u runs were held standing on loop start, waiting "
		      "for the fade's count, over %u backward laps", (unsigned)O.edge_holds,
		      (unsigned)(D.back_wraps - bw0));
		CHECK(out == 0u, "outside the window on %u blocks", (unsigned)out);
		loop_off();
		C.scr_cmd = 0u;
		step(60u);
		check_invariants("backward laps under a changing rate");
	}

	/* engaging a loop while the tape is going backward does not capture a
	 * tape that is below it, and lets it in from below */
	machine(0, 6000u);
	R.fn = true;
	run_ms(60u);
	R.ain1 = A_RDOWN;
	run_ms(200u);
	R.ain0 = T_PLAY;                         /* FUNCTION + PLAY held: a latch */
	run_ms(900u);
	R.ain0 = T_IDLE;
	run_ms(100u);
	if (C.loop_active) {
		CHECK(master() < C.lp_lo, "setup: the tape should be below the new window");
		run_ms(400u);
		CHECK(master() < C.lp_lo && S[TRANSPORT].state == ST_STREAM_PLAYING,
		      "a tape below the window, going backward, was moved by it");
		R.ain1 = A_RUP;
		run_ms(12000u);
		CHECK(master() >= C.lp_lo && master() < C.lp_hi,
		      "going forward it never entered the window (%u, window %u..%u)",
		      (unsigned)master(), (unsigned)C.lp_lo, (unsigned)C.lp_hi);
	}
	R.fn = false;
	R.ain1 = A_IDLE;
	run_ms(300u);
	check_invariants("a loop engaged under a retreating hand");
}

/* ====================================================================== */
/* E. REVERSE                                                              */
/* ====================================================================== */

static void case_reverse(void)
{
	unsigned k;

	CASE("reverse: a reversed stem is never the master, keeps its direction and "
	     "its place, shares the hand's speed, and rejoins the master on release");
	for (k = 0; k < NS; k++) {
		uint32_t p_rev, i, was_master = 0u, went_fwd = 0u;
		const uint32_t half_idx = k;
		static const int halves[] = { 0, -5, 5, -12 };

		machine(halves[half_idx], 12000u);
		reverse_gesture(k);
		CHECK(S[k].reverse && n_reversed() == 1u, "stem %u: setup -- not reversed", k);
		run_ms(300u);

		R.fn = true;
		run_ms(60u);
		R.ain1 = A_RDOWN;
		p_rev = S[k].song_frame;
		for (i = 0; i < 300u; i++) {
			const uint32_t before = S[k].song_frame;

			run_ms(6u);
			if (TRANSPORT == k) {
				was_master++;
			}
			if (S[k].song_frame > before) {
				went_fwd++;
			}
		}
		CHECK(was_master == 0u, "stem %u: the reversed stem was the master on %u blocks",
		      k, (unsigned)was_master);
		CHECK(S[k].reverse && n_reversed() == 1u,
		      "stem %u: the hand changed which stems are reversed", k);
		CHECK(went_fwd == 0u && S[k].song_frame < p_rev,
		      "stem %u: the reversed stem did not keep going backward (%u -> %u, "
		      "%u forward steps)", k, (unsigned)p_rev, (unsigned)S[k].song_frame,
		      (unsigned)went_fwd);
		/* at rest it stops too */
		R.ain1 = A_IDLE;
		run_ms(120u);
		p_rev = S[k].song_frame;
		run_ms(800u);
		CHECK(S[k].song_frame == p_rev && SCR.v_q16 == 0,
		      "stem %u: with the tape at rest the reversed stem moved (%u -> %u)", k,
		      (unsigned)p_rev, (unsigned)S[k].song_frame);
		/* forward under the hand it runs backward, as in ordinary playback */
		R.ain1 = A_RUP;
		run_ms(600u);
		CHECK(S[k].song_frame < p_rev, "stem %u: forward under the hand the reversed "
		      "stem did not run", k);

		/* release the REVERSE with the hand on the tape, going backward */
		R.ain1 = A_RDOWN;
		run_ms(400u);
		R.ain1 = A_IDLE;
		run_ms(60u);
		trk_tap(k);
		trk_tap(k);                            /* FUNCTION is held: a double tap */
		run_ms(120u);
		CHECK(n_reversed() == 0u, "stem %u: reverse was not released under the hand", k);
		CHECK(forward_stems_together() && FRAC[k] == FRAC[TRANSPORT],
		      "stem %u: it rejoined at %u, the master is at %u", k,
		      (unsigned)S[k].song_frame, (unsigned)master());
		R.ain1 = A_RDOWN;
		run_ms(500u);
		CHECK(forward_stems_together(), "stem %u: after rejoining it does not travel "
		      "with the others", k);
		/* and engage it again, under the hand */
		R.ain1 = A_IDLE;
		run_ms(60u);
		trk_tap(k);
		trk_tap(k);
		run_ms(120u);
		CHECK(S[k].reverse && TRANSPORT != k, "stem %u: reverse was not engaged under "
		      "the hand", k);
		R.fn = false;
		run_ms(300u);
		CHECK(S[k].reverse && !SCR.active,
		      "stem %u: letting go of the tape discarded the reverse", k);
		reverse_gesture(k);
		run_ms(300u);
		CHECK(n_reversed() == 0u && forward_stems_together(),
		      "stem %u: the final release did not rejoin", k);
		check_invariants("reverse under the hand");
		CHECK(O.rev_bad == 0u && O.back_bad == 0u,
		      "stem %u: %u reversed-lane and %u backward samples off the tape", k,
		      (unsigned)O.rev_bad, (unsigned)O.back_bad);
		check_all_audible("after reverse under the hand");
	}
}

/* ====================================================================== */
/* F. THE ENDS OF THE SONG, AND GETTING OUT                                */
/* ====================================================================== */

static void case_song_edges(void)
{
	uint32_t i, eos0;

	CASE("the ends of the song: the tape stops under the hand at frame 0 and at "
	     "the last frame, never parks, never ends the song, and plays on when turned");

	/* backward into the start */
	machine(0, 700u);
	cmd_blocks(CMD_BACK, 400u);
	CHECK(master() <= 2u, "backward for 2 s from 0.7 s: the tape is at %u",
	      (unsigned)master());
	CHECK(O.edge_holds > 0u, "it never reported holding at the edge");
	for (i = 0; i < NS; i++) {
		CHECK(S[i].state == ST_STREAM_PLAYING || S[i].state == ST_STREAM_UNDERRUN,
		      "stem %u is parked (state %d) at the start of the song", (unsigned)i,
		      (int)S[i].state);
	}
	CHECK(O.scr_runs_max <= 16u, "%u runs in one block at the start of the song",
	      (unsigned)O.scr_runs_max);
	{
		const uint32_t r0 = D.runs;

		cmd_blocks(CMD_BACK, 400u);
		CHECK(D.runs - r0 <= 400u * 2u, "%u runs in 400 blocks held at the start",
		      (unsigned)(D.runs - r0));
	}
	CHECK(O.out_of_song == 0u, "%u cursor indices outside the song", (unsigned)O.out_of_song);
	/* scrub into it as well */
	cmd_blocks(CMD_BAKS, 100u);
	cmd_blocks(CMD_FWD, 200u);
	CHECK(master() > 30000u, "turned away from the start, the tape is at %u",
	      (unsigned)master());
	C.scr_cmd = 0u;
	step(100u);
	check_invariants("the start of the song");
	check_all_audible("after the start of the song");

	/* forward into the end */
	machine(0, 400u);
	for (i = 0; i < NS; i++) {
		(void)st_stream_seek(&S[i], SONG_FRAMES - 40000u);
	}
	rs_drop();
	step(60u);
	eos0 = 0u;
	cmd_blocks(CMD_FWDS, 400u);
	CHECK(master() == SONG_FRAMES - 1u, "forward scrub into the end: the tape is at %u, "
	      "the last frame is %u", (unsigned)master(), (unsigned)(SONG_FRAMES - 1u));
	for (i = 0; i < NS; i++) {
		if (S[i].state == ST_STREAM_END_OF_SONG) {
			eos0++;
		}
	}
	CHECK(eos0 == 0u && O.eof_under_hand == 0u,
	      "the song ended under the hand (%u heads at END_OF_SONG, %u notifications)",
	      (unsigned)eos0, (unsigned)O.eof_under_hand);
	CHECK(O.scr_runs_max <= 16u, "%u runs in one block at the end of the song",
	      (unsigned)O.scr_runs_max);
	CHECK(O.out_of_song == 0u, "%u cursor indices outside the song", (unsigned)O.out_of_song);
	cmd_blocks(CMD_BACK, 200u);
	CHECK(master() < SONG_FRAMES - 30000u, "turned away from the end, the tape is at %u",
	      (unsigned)master());
	check_invariants("the end of the song");
	/* back to the end, and let go: ordinary playback ends the song, once */
	cmd_blocks(CMD_FWD, 400u);
	CHECK(master() == SONG_FRAMES - 1u, "not back at the last frame");
	C.scr_cmd = 0u;
	step(40u);
	eos0 = 0u;
	for (i = 0; i < NS; i++) {
		if (S[i].state == ST_STREAM_END_OF_SONG) {
			eos0++;
		}
	}
	CHECK(eos0 == NS && !SCR.active && O.eof_under_hand == 0u,
	      "after release the song did not end the ordinary way (%u heads ended)",
	      (unsigned)eos0);
}

/* ====================================================================== */
/* F.2 THE POWER HOLD                                                      */
/* ====================================================================== */

static void case_power_hold(void)
{
	st_pwr_t pw;
	st_pwr_in_t pi;
	st_pwr_out_t po;
	uint32_t t, off_at = 0u;
	bool off = false;

	CASE("the power hold: it never reads the session; a resting hand powers off "
	     "at 5.000 s, a moving one never does");
	machine(0, 1000u);
	st_pwr_init_on(&pw);
	memset(&pi, 0, sizeof(pi));
	pi.fader_raw = -1;
	pi.now_ms = 0;
	st_pwr_service(&pw, &pi, &po);            /* FUNCTION seen up: armed */

	/* 20 s of scratching: the rocker is down most of the time */
	R.fn = true;
	run_ms(40u);
	for (t = 0; t < 20000u; t += 8u) {
		const uint32_t phase = (t / 400u) & 3u;

		R.ain1 = (phase == 0u) ? A_RDOWN : (phase == 2u) ? A_RUP : A_IDLE;
		run_ms(8u);
		memset(&pi, 0, sizeof(pi));
		pi.fn_down     = R.fn;
		pi.ain0_active = (R.ain0 >= 110);
		pi.ain1_active = (st_vol_decode(R.ain1) != VOL_NONE);
		pi.fader_raw   = -1;
		pi.now_ms      = (int64_t)t + 8;
		st_pwr_service(&pw, &pi, &po);
		if (po.off_due) {
			off = true;
		}
	}
	CHECK(R.so.session && !off,
	      "20 s of scratching with a 400 ms rest between pushes: session=%d off=%d",
	      (int)R.so.session, (int)off);

	/* now rest the hand: FUNCTION down, rocker idle, session still open */
	R.ain1 = A_IDLE;
	for (t = 0; t < 6000u && !off; t += 8u) {
		run_ms(8u);
		memset(&pi, 0, sizeof(pi));
		pi.fn_down     = R.fn;
		pi.ain0_active = false;
		pi.ain1_active = false;
		pi.fader_raw   = -1;
		pi.now_ms      = (int64_t)t + 20008;
		st_pwr_service(&pw, &pi, &po);
		if (po.off_due) {
			off = true;
			off_at = t;
		}
	}
	CHECK(off && R.so.session, "a hand resting on a stationary tape: off=%d with the "
	      "session %s", (int)off, R.so.session ? "open" : "closed");
	CHECK(off_at >= ST_PWR_OFF_MS - 420u && off_at <= ST_PWR_OFF_MS + 16u,
	      "power-off came %u ms after the rocker was last down (want %u, less the "
	      "400 ms it had already rested)", (unsigned)off_at, (unsigned)ST_PWR_OFF_MS);
	CHECK(SCR.active && SCR.v_q16 == 0 && S[TRANSPORT].state == ST_STREAM_PLAYING,
	      "and the tape was simply standing still until then");
}

/* ====================================================================== */
/* E.2 THE OTHER GESTURES, WITH A HAND ON THE TAPE                         */
/* ====================================================================== */

static void case_other_gestures(void)
{
	uint8_t latch0, act0;

	CASE("FX mode with a hand on the tape: latches and the target are untouched by "
	     "it and still work under it; the rocker is never pitch, target or chop");
	machine(0, 1500u);
	fx_chord();
	latch_gesture(1u);
	CHECK(R.fxo.fx_open && R.fxo.latch_mask == 0x2u, "setup: the echo is latched");
	latch0 = R.fxo.latch_mask;
	act0 = R.fxo.active_mask;

	R.fn = true;
	run_ms(60u);
	R.ain1 = A_RDOWN;
	run_ms(500u);
	R.ain1 = A_RUP;
	run_ms(500u);
	CHECK(R.so.session && R.scr_engages == 1 && R.scr_turns == 1, "setup: a session");
	CHECK(R.fxo.fx_open && R.fxo.latch_mask == latch0 && R.fxo.active_mask == act0 &&
	      R.target_moves == 0,
	      "the hand changed the overlay (open=%d latch=0x%x active=0x%x target "
	      "moves=%d)", (int)R.fxo.fx_open, R.fxo.latch_mask, R.fxo.active_mask,
	      R.target_moves);
	/* a latch tap, with the tape at rest under the hand */
	R.ain1 = A_IDLE;
	run_ms(80u);
	trk_tap(0u);
	run_ms(600u);
	CHECK((R.fxo.latch_mask & 0x1u) != 0u && R.so.session,
	      "FUNCTION + Track 1 under the hand did not latch the filter (0x%x)",
	      R.fxo.latch_mask);
	/* the target, by a held Track */
	R.ain0 = T_BTN[2];
	run_ms(700u);
	R.ain0 = T_IDLE;
	run_ms(100u);
	CHECK(R.fxo.target_stem == 2u && R.target_moves == 1,
	      "FUNCTION + Track 3 held under the hand did not name the target (%u)",
	      (unsigned)R.fxo.target_stem);
	/* with no loop, FUNCTION + Volume still walks it */
	R.ain1 = A_VUP;
	run_ms(100u);
	R.ain1 = A_IDLE;
	run_ms(160u);
	CHECK(R.fxo.target_stem == 3u && R.target_moves == 2,
	      "FUNCTION + Vol+ under the hand did not walk the target (%u)",
	      (unsigned)R.fxo.target_stem);
	CHECK(R.so.session && SCR.active && SCR.v_q16 == 0,
	      "and the tape stayed at rest under the hand throughout");
	R.fn = false;
	run_ms(300u);
	CHECK(R.pitch_clicks == 0 && R.solo_seen == 0u && R.play_taps == 0,
	      "something leaked: pitch clicks %d, solo 0x%x, play taps %d", R.pitch_clicks,
	      R.solo_seen, R.play_taps);
	check_invariants("other gestures under the hand");
}

/* ====================================================================== */
/* C.2 RANDOMIZED                                                          */
/* ====================================================================== */

static void case_stress(void)
{
	uint32_t trial, ops_total = 0u, turns_total = 0u, wraps_total = 0u, bw_total = 0u;
	uint32_t worst_runs = 0u;

	CASE("randomized: direction, rest, scrub, release, loops, resizes, reverse, "
	     "pitch and storage faults in any order -- one tape throughout");
	for (trial = 0; trial < 60u; trial++) {
		uint32_t op;
		bool hand = false;

		g_seed = 0xabc00000u + trial * 7919u;
		machine((int)(rnd() % 18u) - 12, 2000u + (rnd() % 12000u));
		for (op = 0; op < 260u; op++) {
			const uint32_t r = rnd();
			const uint32_t what = r % 100u;

			if (what < 34u) {
				C.scr_cmd = (r >> 8) % 3u == 0u ? CMD_BACK
					  : (r >> 8) % 3u == 1u ? CMD_FWD : CMD_REST;
				hand = true;
			} else if (what < 40u) {
				C.scr_cmd = ((r >> 8) & 1u) ? CMD_BAKS : CMD_FWDS;
				hand = true;
			} else if (what < 52u) {
				C.scr_cmd = 0u;
				hand = false;
			} else if (what < 62u) {
				if (!C.loop_active) {
					const uint32_t len = 6000u << ((r >> 8) % 4u);
					const uint32_t lo = master() > 30000u ? master() - (r >> 12) % 20000u
									      : master();

					if (lo + len < SONG_FRAMES) {
						loop_on(lo, lo + len);
					}
				} else {
					loop_off();
				}
			} else if (what < 68u) {
				if (C.loop_active) {
					const uint32_t len = 6000u << ((r >> 8) % 4u);

					if (C.lp_lo + len < SONG_FRAMES) {
						loop_on(C.lp_lo, C.lp_lo + len);
					}
				}
			} else if (what < 76u) {
				C.reverse_req = 1u + (r >> 8) % NS;
			} else if (what < 84u) {
				if (!hand) {
					set_rate(rate_for_half((int)((r >> 8) % 18u) - 12));
				}
			} else if (what < 90u) {
				ST.blackout_us[(r >> 8) % NS] = 20000 + (int64_t)((r >> 12) % 300000u);
			} else if (what < 94u) {
				ST.read_us[(r >> 8) % NS] = ST_LAT_READ_WORST_US;
				ST.slow_us[(r >> 8) % NS] = 200000;
			}
			step(1u + (r >> 16) % 40u);
			ops_total++;
		}
		C.scr_cmd = 0u;
		step(20u);
		CHECK(!SCR.active && XDIR == 1, "trial %u: the hand did not let go", (unsigned)trial);
		{
			uint32_t k;

			for (k = 0; k < NS; k++) {
				ST.blackout_us[k] = 0;
			}
		}
		if (C.loop_active) {
			loop_off();
		}
		step(600u);
		CHECK(D.pos_repairs == 0u && D.frac_repairs == 0u && D.used_mismatch == 0u &&
		      O.block_spread_max == 0u && O.block_frac_bad == 0u,
		      "trial %u: the stems separated (repairs %u/%u, mismatch %u, spread %u, "
		      "frac %u)", (unsigned)trial, (unsigned)D.pos_repairs,
		      (unsigned)D.frac_repairs, (unsigned)D.used_mismatch,
		      (unsigned)O.block_spread_max, (unsigned)O.block_frac_bad);
		CHECK(O.idx_bad == 0u && O.sample_bad == 0u && O.cross_bad == 0u &&
		      O.back_bad == 0u && O.rev_bad == 0u && O.ring_violations == 0u,
		      "trial %u: wrong audio (idx %u sample %u cross %u back %u rev %u ring "
		      "%u)", (unsigned)trial, (unsigned)O.idx_bad, (unsigned)O.sample_bad,
		      (unsigned)O.cross_bad, (unsigned)O.back_bad, (unsigned)O.rev_bad,
		      (unsigned)O.ring_violations);
		CHECK(O.out_of_song == 0u && O.eof_under_hand == 0u && O.rest_moved == 0u,
		      "trial %u: out of song %u, eof under the hand %u, moved at rest %u",
		      (unsigned)trial, (unsigned)O.out_of_song, (unsigned)O.eof_under_hand,
		      (unsigned)O.rest_moved);
		CHECK(O.post_boundary == 0u, "trial %u: %u frames rendered outside a loop "
		      "window", (unsigned)trial, (unsigned)O.post_boundary);
		CHECK(O.runs_max <= 16u, "trial %u: %u runs in one block", (unsigned)trial,
		      (unsigned)O.runs_max);
		if (O.runs_max > worst_runs) {
			worst_runs = O.runs_max;
		}
		turns_total += D.turns;
		wraps_total += D.wraps + D.backstops;
		bw_total += D.back_wraps;
		if (S[TRANSPORT].state != ST_STREAM_END_OF_SONG) {
			check_all_audible("after a stress trial");
		}
	}
	printf("    60 trials, %u ops: %u turns, %u wraps (%u backward), most runs in a "
	       "block %u\n", (unsigned)ops_total, (unsigned)turns_total, (unsigned)wraps_total,
	       (unsigned)bw_total, (unsigned)worst_runs);
	CHECK(turns_total > 2000u && bw_total > 20u,
	      "the stress did not exercise turns (%u) or backward wraps (%u)",
	      (unsigned)turns_total, (unsigned)bw_total);
}

/* The envelope, stated: nothing the hand can command exceeds the ceiling the
 * pitch control has, and the slew is the documented one. */
static void case_envelope(void)
{
	st_scr_xport_t x;
	uint32_t i, vmax = 0u, pitch = ST_RS_ONE;
	int32_t prev;
	const uint32_t ceil = st_pitch_ceiling_q16();
	static const uint32_t cmds[] = { CMD_BACK, CMD_FWD, CMD_REST, CMD_BAKS, CMD_FWDS, 0u };

	CASE("the envelope: scratch is the song's own rate, scrub is the storage "
	     "ceiling, nothing exceeds it, and the velocity never steps");
	CHECK(ceil == rate_for_half(ST_PITCH_MAX_HALF) && ceil < ST_RS_RATE_MAX,
	      "the ceiling (%u) is not the top of the pitch range (%u)", (unsigned)ceil,
	      (unsigned)rate_for_half(ST_PITCH_MAX_HALF));
	st_scr_xport_reset(&x);
	CHECK(!st_scr_xport_block(&x, 0u, ST_RS_ONE, ceil, ST_RS_ONE) && !x.active,
	      "no command, no hand");
	g_seed = 77u;
	prev = (int32_t)ST_RS_ONE;
	for (i = 0; i < 20000u; i++) {
		const uint32_t r = rnd();
		const uint32_t cmd = cmds[r % 6u];
		bool on;

		/* the pitch cannot change under the hand: the rocker is the
		 * tape's, and FUNCTION + PLAY is not serviced */
		if (!x.active) {
			pitch = rate_for_half((int)((r >> 4) % 18u) - 12);
			prev = (int32_t)pitch;
		}
		on = st_scr_xport_block(&x, cmd, pitch, ceil, pitch);
		const int32_t v = on ? x.v_q16 : (int32_t)pitch;
		const uint32_t mag = (uint32_t)(v < 0 ? -v : v);
		int32_t d = v - prev;

		if (mag > vmax) {
			vmax = mag;
		}
		if (d < 0) {
			d = -d;
		}
		/* a step larger than the slew can only be the pitch itself
		 * having been changed between blocks while the hand is off */
		if (on && (uint32_t)d > ST_SCR_SLEW_Q16) {
			CHECK(false, "block %u: the velocity stepped by %d", (unsigned)i, (int)d);
			break;
		}
		prev = v;
	}
	CHECK(vmax <= ceil, "the largest velocity was %u, the ceiling is %u", (unsigned)vmax,
	      (unsigned)ceil);
	/* the turn guard covers the longest coast: from the ceiling to rest */
	{
		int32_t v = (int32_t)ceil;
		uint64_t coast = 0u;

		while (v > 0) {
			v -= (int32_t)ST_SCR_SLEW_Q16;
			if (v > 0) {
				coast += (uint64_t)v * BLK_FRAMES;
			}
		}
		CHECK((coast >> 16) + 2u <= ST_XPORT_TURN_GUARD,
		      "decelerating from the ceiling covers %u frames, the turn guard is %u",
		      (unsigned)(coast >> 16), (unsigned)ST_XPORT_TURN_GUARD);
	}
	/* from nominal: at rest in two blocks, reversed in four */
	st_scr_xport_reset(&x);
	(void)st_scr_xport_block(&x, CMD_REST, ST_RS_ONE, ceil, ST_RS_ONE);
	(void)st_scr_xport_block(&x, CMD_REST, ST_RS_ONE, ceil, ST_RS_ONE);
	CHECK(x.v_q16 == 0, "nominal to rest took more than two blocks (%d)", (int)x.v_q16);
	st_scr_xport_reset(&x);
	for (i = 0; i < 4u; i++) {
		(void)st_scr_xport_block(&x, CMD_BACK, ST_RS_ONE, ceil, ST_RS_ONE);
	}
	CHECK(x.v_q16 == -(int32_t)ST_RS_ONE, "nominal to full reverse took more than four "
	      "blocks (%d)", (int)x.v_q16);
	/* scrub climbs, it does not step */
	for (i = 0; i < 3u; i++) {
		(void)st_scr_xport_block(&x, CMD_BAKS, ST_RS_ONE, ceil, ST_RS_ONE);
	}
	CHECK(x.v_q16 < -(int32_t)ST_RS_ONE && x.v_q16 > -(int32_t)ceil,
	      "three blocks into a scrub the velocity is %d", (int)x.v_q16);
	for (i = 0; i < 40u; i++) {
		(void)st_scr_xport_block(&x, CMD_BAKS, ST_RS_ONE, ceil, ST_RS_ONE);
	}
	CHECK(x.v_q16 == -(int32_t)ceil, "a scrub settles at %d, want -%u", (int)x.v_q16,
	      (unsigned)ceil);
	/* release */
	for (i = 0; i < 8u && x.active; i++) {
		(void)st_scr_xport_block(&x, 0u, ST_RS_ONE, ceil, ST_RS_ONE);
	}
	CHECK(!x.active, "release from a backward scrub took more than eight blocks");
}

int main(void)
{
	case_gesture();
	case_envelope();
	case_function_alone_is_inaudible();
	case_engage_and_release();
	case_retrace();
	case_a_thousand_turns();
	case_storage();
	case_starvation();
	case_loops();
	case_reverse();
	case_song_edges();
	case_power_hold();
	case_other_gestures();
	case_stress();

	printf("\n%s (%d cases, %d checks, %d failures)\n",
	       g_failures ? "SCRATCH GATE FAILED" : "SCRATCH GATE PASSED", g_cases, g_checks,
	       g_failures);
	printf("NOTE: production gesture, control pass, transport, stream, mailbox and cursor "
	       "code against a MODELLED streamer and tape.\n"
	       "      It is not the device: it proves nothing about how a scratch sounds or "
	       "whether the real eMMC keeps up.\n");
	return g_failures ? 1 : 0;
}
