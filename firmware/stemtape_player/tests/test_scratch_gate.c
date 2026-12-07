/*
 * test_scratch_gate.c -- MASTER SCRATCH, on the production code (st72, st73).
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
 * up -- those are hardware questions and docs/stem-tape-scratch-st73.md lists
 * them as such.
 */

#define RCG_NO_MAIN
#include "test_reverse_compose_gate.c"

#include "st_pwr_hold.h"
#include "st_beat_phase.h"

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
/* The command without its stroke number. */
#define CORE(w)  ((uint32_t)(w) & 0xFFu)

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
	int          strokes[2], raw[2], deb[2];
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
	g->strokes[0] += g->o.stroke_fwd ? 1 : 0;
	g->strokes[1] += g->o.stroke_back ? 1 : 0;
	g->raw[0] += g->o.raw_fwd_edge ? 1 : 0;
	g->raw[1] += g->o.raw_back_edge ? 1 : 0;
	g->deb[0] += g->o.deb_fwd_edge ? 1 : 0;
	g->deb[1] += g->o.deb_back_edge ? 1 : 0;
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
	     "it ends with FUNCTION; every press is a numbered stroke; scrub needs one "
	     "direction held 750 ms");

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
	CHECK(CORE(st_scr_cmd(&g.o)) == CMD_BACK, "and the command is ON|BACK (0x%x)",
	      (unsigned)st_scr_cmd(&g.o));
	CHECK(g.strokes[1] == 1 && g.strokes[0] == 0 && g.o.stroke_back &&
	      g.raw[1] == 1 && g.deb[1] == 1 && g.raw[0] == 0 && g.deb[0] == 0,
	      "one backward stroke: raw %d, debounced %d, commanded %d; forward 0",
	      g.raw[1], g.deb[1], g.strokes[1]);
	{
		const uint32_t seq0 = st_scr_cmd(&g.o) & ST_SCR_CMD_SEQ_MASK;

		gest_run(&g, true, VOL_TEMPO_DOWN, 200u);
		CHECK(g.strokes[1] == 1 && (st_scr_cmd(&g.o) & ST_SCR_CMD_SEQ_MASK) == seq0,
		      "holding the rocker is one stroke, not one a pass (%d)", g.strokes[1]);
		gest_run(&g, true, VOL_NONE, 40u);
		CHECK(g.o.session && g.o.dir == 0 && CORE(st_scr_cmd(&g.o)) == CMD_REST,
		      "rocker at rest, FUNCTION held: still a session, at rest");
		gest_run(&g, true, VOL_TEMPO_UP, 40u);
		CHECK(g.o.dir == 1 && g.turns == 1, "the other way is a turn (turns=%d)",
		      g.turns);
		CHECK(CORE(st_scr_cmd(&g.o)) == CMD_FWD &&
		      (st_scr_cmd(&g.o) & ST_SCR_CMD_SEQ_MASK) != seq0 &&
		      g.strokes[0] == 1 && g.raw[0] == 1 && g.deb[0] == 1,
		      "FUNCTION + rocker FORWARD: the command is ON|FWD (0x%x), a new "
		      "stroke; raw %d, debounced %d, commanded %d",
		      (unsigned)st_scr_cmd(&g.o), g.raw[0], g.deb[0], g.strokes[0]);
	}
	gest_run(&g, true, VOL_TEMPO_UP, 40u);
	gest_run(&g, true, VOL_NONE, 40u);
	{
		const uint32_t seq1 = st_scr_cmd(&g.o) & ST_SCR_CMD_SEQ_MASK;

		gest_run(&g, true, VOL_TEMPO_UP, 40u);
		CHECK(g.turns == 1, "the same way again is not a turn (turns=%d)", g.turns);
		CHECK(g.strokes[0] == 2 && (st_scr_cmd(&g.o) & ST_SCR_CMD_SEQ_MASK) != seq1,
		      "but it IS a new stroke, with a new number (%d)", g.strokes[0]);
	}
	/* straight from one direction to the other, no rest between: the
	 * debounce holds the old reading until the new one has settled */
	gest_pass(&g, true, VOL_TEMPO_DOWN, VOL_TEMPO_UP, true);
	gest_pass(&g, true, VOL_TEMPO_DOWN, VOL_TEMPO_UP, true);
	CHECK(g.strokes[1] == 1 && g.raw[1] == 2,
	      "a raw reading the debounce has not accepted is counted as seen (%d) and "
	      "is not a stroke (%d)", g.raw[1], g.strokes[1]);
	gest_pass(&g, true, VOL_TEMPO_DOWN, VOL_TEMPO_DOWN, true);
	CHECK(g.strokes[1] == 2 && g.turns == 2 && CORE(st_scr_cmd(&g.o)) == CMD_BACK,
	      "forward straight to backward: a turn and a stroke on the pass it settles");
	gest_run(&g, true, VOL_TEMPO_UP, 40u);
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
	CHECK(g.o.scrub && g.scrubs == 1 && CORE(st_scr_cmd(&g.o)) == CMD_FWDS,
	      "one direction held %u ms: scrub", ST_SCR_SCRUB_HOLD_MS);
	gest_run(&g, true, VOL_TEMPO_UP, 3000u);
	CHECK(g.scrubs == 1, "and it is reported once");
	CHECK(g.strokes[0] == 1, "becoming a scrub is not a new stroke (%d)", g.strokes[0]);
	{
		const unsigned hold = ST_SCR_SCRUB_HOLD_MS;

		CHECK(hold >= 600u && hold <= 900u,
		      "the scrub hold is %u ms; the device said four seconds was much too "
		      "long, and asked for about 750", hold);
	}
	gest_run(&g, true, VOL_TEMPO_DOWN, 40u);
	CHECK(!g.o.scrub && CORE(st_scr_cmd(&g.o)) == CMD_BACK,
	      "a change of direction is a stroke again, not a scrub");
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
			const int64_t lim = ((int64_t)ST_SCR_PEAK_Q16 * BLK_FRAMES) + (3 << 16);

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
				if (i == 100u) {
					CHECK(SCR.v_q16 <= -(int32_t)ST_SCR_DRAG_Q16 &&
					      SCR.v_q16 > -(int32_t)ST_SCR_DRAG_Q16 - 64,
					      "half %+d: a held backward press is %d, want the "
					      "drag -%u whatever the pitch", half,
					      (int)SCR.v_q16, (unsigned)ST_SCR_DRAG_Q16);
					CHECK(master() < pos_eng,
					      "half %+d: the tape did not go backwards", half);
				}
				if (i == 250u) {
					CHECK(SCR.active && SCR.v_q16 == 0,
					      "half %+d: rocker at rest, velocity %d", half,
					      (int)SCR.v_q16);
				}
				if (i == 370u) {
					CHECK(SCR.v_q16 >= (int32_t)ST_SCR_DRAG_Q16 &&
					      SCR.v_q16 < (int32_t)ST_SCR_DRAG_Q16 + 64 &&
					      SCR.v_q16 != (int32_t)rate,
					      "half %+d: a held forward press is %d, want the "
					      "drag %u -- and not the song's own %u", half,
					      (int)SCR.v_q16, (unsigned)ST_SCR_DRAG_Q16,
					      (unsigned)rate);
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
/* A.3 -- st73: FORWARD, FROM THE RAIL                                     */
/* ====================================================================== */

/* Exactly one control pass with the rocker rail reading `raw`. */
static void one_pass_at(int raw)
{
	const uint64_t np = R.next_pass_us;

	R.ain1 = raw;
	while (R.next_pass_us == np) {
		run_block();
	}
}

/*
 * THE ROCKER AS THE ADC SEES IT. The rail is a resistor ladder into a
 * pulled-down node: a press does not appear at its plateau, it SWEEPS there
 * from rest, and a sample taken during the sweep lands in whichever band it
 * happens to be crossing. Rocker-up (the 950..1500 band) sits ABOVE both the
 * rocker-down band (200..560) and Volume- (560..950), so every forward press
 * can show one sample that decodes as "backward" and one that decodes as
 * "Volume-" on its way up, and again on its way down. Rocker-down sits at
 * the bottom and crosses nothing. That asymmetry is the one electrical
 * difference between the two directions, and a gate that sets the rail
 * straight to 1220 never exercises it.
 */
static void rocker_to(int plateau)
{
	if (plateau >= 950) {
		one_pass_at(480);        /* through the rocker-down band  */
		one_pass_at(800);        /* through the Volume- band      */
	}
	R.ain1 = plateau;
}
static void rocker_off(void)
{
	if (R.ain1 >= 950) {
		one_pass_at(800);
		one_pass_at(480);
	}
	R.ain1 = A_IDLE;
}

static void case_forward(void)
{
	static const int halves[] = { 0, -7, 5 };
	static const int plateaus[] = { 1220, 951, 1499 };   /* centre and both band edges */
	unsigned h, pl;

	CASE("FUNCTION + rocker FORWARD, from the rail (st73): the sweep through the "
	     "bands below is not a stroke; a positive command, a positive velocity "
	     "that is not the song's, the tape further on than playing would take "
	     "it; after rest, straight after backward, alternating; no pitch, no FX");
	for (h = 0; h < 3u; h++) {
		for (pl = 0; pl < 3u; pl++) {
			const int half = halves[h];
			const uint32_t rate = rate_for_half(half);
			uint32_t t, i, plain_travel, gap = 0u, slow = 0u;
			int64_t x0, x_rest;
			uint32_t p_rest, f_rest;

			/* what the song does on its own in the same six blocks */
			machine(half, 800u);
			R.fn = true;
			run_ms(240u);
			{
				const int64_t a = xq16();

				for (i = 0; i < 6u; i++) {
					run_block();
				}
				plain_travel = (uint32_t)((xq16() - a) >> 16);
			}

			machine(half, 800u);
			R.fn = true;
			run_ms(240u);
			CHECK(!SCR.active && R.scr_raw[0] == 0 && R.scr_raw[1] == 0,
			      "half %+d: FUNCTION alone engaged or saw a rocker", half);
			rocker_to(plateaus[pl]);
			for (t = 0; t < 40u && !SCR.active; t++) {
				run_block();
			}
			/* ---- INPUT: seen, debounced, commanded -- forward */
			CHECK(R.scr_raw[0] == 1 && R.scr_deb[0] == 1 && R.scr_strokes[0] == 1,
			      "half %+d rail %d: forward was seen raw %d, debounced %d, "
			      "commanded %d times; want 1, 1, 1", half, plateaus[pl],
			      R.scr_raw[0], R.scr_deb[0], R.scr_strokes[0]);
			CHECK(R.scr_raw[1] == 1 && R.scr_deb[1] == 0 && R.scr_strokes[1] == 0,
			      "half %+d rail %d: the sweep through the rocker-down band was "
			      "seen raw %d times and became %d debounced readings, %d "
			      "strokes; want 1, 0, 0", half, plateaus[pl], R.scr_raw[1],
			      R.scr_deb[1], R.scr_strokes[1]);
			CHECK(SCR.active && R.scr_engages == 1 &&
			      (C.scr_cmd & ST_SCR_CMD_FWD) != 0u &&
			      (C.scr_cmd & ST_SCR_CMD_BACK) == 0u,
			      "half %+d rail %d: the command is 0x%x, want ON|FWD", half,
			      plateaus[pl], (unsigned)C.scr_cmd);
			/* ---- VELOCITY: positive, and not the song's */
			CHECK(SCR.v_q16 > (int32_t)rate && SCR.target_q16 > (int32_t)rate,
			      "half %+d rail %d: the first block under a forward press is "
			      "%d (target %d); the song was already at %u", half,
			      plateaus[pl], (int)SCR.v_q16, (int)SCR.target_q16, (unsigned)rate);
			x0 = xq16() - (((int64_t)SCR.v_q16 * BLK_FRAMES));
			for (i = 0; i < 5u; i++) {
				run_block();
				if (SCR.v_q16 <= 0) {
					slow++;
				}
			}
			CHECK(slow == 0u, "half %+d rail %d: %u of the first blocks were not "
			      "forward", half, plateaus[pl], (unsigned)slow);
			CHECK(O.scr_vpeak[0] >= ST_SCR_SUSTAIN_Q16 && O.scr_vpeak[1] == 0u &&
			      O.scr_vblocks[1] == 0u && O.scr_travel[1] == 0,
			      "half %+d rail %d: forward peaked at %u (want at least %u), "
			      "and %u blocks went backward", half, plateaus[pl],
			      (unsigned)O.scr_vpeak[0], (unsigned)ST_SCR_SUSTAIN_Q16,
			      (unsigned)O.scr_vblocks[1]);
			/* ---- RENDERING: the tape is further on than playing takes it */
			CHECK((uint32_t)((xq16() - x0) >> 16) > plain_travel + plain_travel / 4u,
			      "half %+d rail %d: six blocks of forward scratch covered %u "
			      "frames; six blocks of playback cover %u -- no discernible "
			      "difference", half, plateaus[pl],
			      (unsigned)((xq16() - x0) >> 16), (unsigned)plain_travel);
			CHECK(O.scr_travel[0] > 0 && O.scr_stalled == 0u,
			      "half %+d rail %d: nothing travelled, or %u blocks stalled", half,
			      plateaus[pl], (unsigned)O.scr_stalled);

			/* ---- held: the drag, which is not the song either */
			for (i = 0; i < 70u; i++) {
				run_block();
			}
			CHECK(SCR.v_q16 >= (int32_t)ST_SCR_DRAG_Q16 &&
			      SCR.v_q16 < (int32_t)ST_SCR_DRAG_Q16 + 64 &&
			      SCR.v_q16 != (int32_t)rate,
			      "half %+d rail %d: held forward is %d, want the drag %u", half,
			      plateaus[pl], (int)SCR.v_q16, (unsigned)ST_SCR_DRAG_Q16);

			/* ---- to rest: the sweep down is not a backward stroke */
			rocker_off();
			for (i = 0; i < 30u; i++) {
				run_block();
			}
			CHECK(SCR.active && SCR.v_q16 == 0 && R.scr_strokes[1] == 0 &&
			      R.scr_deb[1] == 0 && O.scr_vblocks[1] == 0u,
			      "half %+d rail %d: releasing the rocker left v=%d and %d "
			      "backward strokes, %u backward blocks", half, plateaus[pl],
			      (int)SCR.v_q16, R.scr_strokes[1], (unsigned)O.scr_vblocks[1]);
			x_rest = xq16();
			p_rest = master();
			f_rest = FRAC[TRANSPORT];
			for (i = 0; i < 60u; i++) {
				run_block();
			}
			CHECK(xq16() == x_rest && master() == p_rest && FRAC[TRANSPORT] == f_rest,
			      "half %+d rail %d: the tape moved while standing", half,
			      plateaus[pl]);

			/* ---- forward AFTER STATIONARY */
			O.scr_vpeak[0] = 0u;
			rocker_to(plateaus[pl]);
			for (i = 0; i < 12u; i++) {
				run_block();
			}
			/* (how high this one goes is storage's to say: the ring kept
			 * the neighbour the head stood nearer) */
			CHECK(R.scr_strokes[0] == 2 && O.scr_vpeak[0] > rate &&
			      O.scr_vpeak[0] >= ST_RS_ONE &&
			      xq16() > x_rest + ((int64_t)BLK_FRAMES << 16),
			      "half %+d rail %d: forward from rest: %d strokes, peak %u, "
			      "moved %lld frames", half, plateaus[pl], R.scr_strokes[0],
			      (unsigned)O.scr_vpeak[0], (long long)((xq16() - x_rest) >> 16));

			/* ---- backward, then forward IMMEDIATELY: no rest between */
			rocker_off();
			for (i = 0; i < 12u; i++) {
				run_block();
			}
			R.ain1 = A_RDOWN;
			for (i = 0; i < 30u; i++) {
				run_block();
			}
			CHECK(SCR.v_q16 < 0 && R.scr_strokes[1] == 1,
			      "half %+d rail %d: backward is %d after %d strokes", half,
			      plateaus[pl], (int)SCR.v_q16, R.scr_strokes[1]);
			{
				const int64_t xb = xq16();
				const int s0 = R.scr_strokes[0];
				uint32_t fwd_at = 0u;

				O.scr_vpeak[0] = 0u;
				/* from the bottom band the rail still sweeps through
				 * Volume- on its way up */
				one_pass_at(800);
				R.ain1 = plateaus[pl];
				for (i = 0; i < 20u; i++) {
					run_block();
					if (fwd_at == 0u && SCR.v_q16 > 0) {
						fwd_at = i + 1u;
					}
				}
				CHECK(R.scr_strokes[0] == s0 + 1 && R.scr_turns >= 1,
				      "half %+d rail %d: backward straight to forward was %d "
				      "new forward strokes", half, plateaus[pl],
				      R.scr_strokes[0] - s0);
				CHECK(fwd_at != 0u && fwd_at <= 10u &&
				      O.scr_vpeak[0] >= ST_SCR_SUSTAIN_Q16,
				      "half %+d rail %d: forward straight after backward: "
				      "moving forward %u blocks after the rocker, peak %u",
				      half, plateaus[pl], (unsigned)fwd_at,
				      (unsigned)O.scr_vpeak[0]);
				CHECK(xq16() > xb, "half %+d rail %d: and the tape went forward",
				      half, plateaus[pl]);
			}

			/* ---- alternating, forty strokes, 64 ms each */
			{
				const int sf = R.scr_strokes[0], sb = R.scr_strokes[1];
				const uint32_t vb0 = O.scr_vblocks[0], vb1 = O.scr_vblocks[1];
				const int64_t t0 = O.scr_travel[0], t1 = O.scr_travel[1];
				int64_t xprev = xq16();

				O.scr_vpeak[0] = O.scr_vpeak[1] = 0u;
				for (i = 0; i < 40u; i++) {
					uint32_t b;

					if (i & 1u) {
						one_pass_at(800);
						R.ain1 = plateaus[pl];
					} else {
						if (R.ain1 >= 950) {
							one_pass_at(800);
						}
						R.ain1 = A_RDOWN;
					}
					xprev = xq16();
					for (b = 0; b < 12u; b++) {
						const uint32_t st0 = O.scr_stalled;

						run_block();
						/* a block moves the tape the way its velocity
						 * points and no further than it allows */
						{
							const int64_t d = xq16() - xprev;
							const int64_t lim =
								(int64_t)(SCR.v_q16 < 0 ? -SCR.v_q16 : SCR.v_q16) *
								BLK_FRAMES;

							if ((SCR.v_q16 > 0 && (d < 0 || d > lim)) ||
							    (SCR.v_q16 < 0 && (d > 0 || -d > lim)) ||
							    (SCR.v_q16 == 0 && d != 0)) {
								gap++;
							}
							if (O.scr_stalled == st0 && SCR.v_q16 != 0 &&
							    (d < 0 ? -d : d) + (3 << 16) < lim) {
								gap++;
							}
							xprev = xq16();
						}
					}
				}
				CHECK(R.scr_strokes[0] - sf == 20 && R.scr_strokes[1] - sb == 20,
				      "half %+d rail %d: forty alternating presses were %d "
				      "forward and %d backward strokes", half, plateaus[pl],
				      R.scr_strokes[0] - sf, R.scr_strokes[1] - sb);
				CHECK(O.scr_vpeak[0] >= ST_SCR_SUSTAIN_Q16 &&
				      O.scr_vpeak[1] >= ST_SCR_SUSTAIN_Q16,
				      "half %+d rail %d: alternating peaked at %u forward and "
				      "%u backward", half, plateaus[pl], (unsigned)O.scr_vpeak[0],
				      (unsigned)O.scr_vpeak[1]);
				{
					const int64_t tf = O.scr_travel[0] - t0;
					const int64_t tb = O.scr_travel[1] - t1;
					const uint32_t bf = O.scr_vblocks[0] - vb0;
					const uint32_t bb = O.scr_vblocks[1] - vb1;

					/* the two directions are the same gesture: neither
					 * is a fraction of the other */
					CHECK(tf * 4 >= tb * 3 && tb * 4 >= tf * 3 && bf * 4u >= bb * 3u &&
					      bb * 4u >= bf * 3u,
					      "half %+d rail %d: alternating travelled %lld "
					      "frames forward in %u blocks and %lld backward in %u",
					      half, plateaus[pl], (long long)(tf >> 16),
					      (unsigned)bf, (long long)(tb >> 16), (unsigned)bb);
				}
				CHECK(gap == 0u, "half %+d rail %d: %u blocks moved the tape "
				      "against its velocity, past it, or short of it without a "
				      "stall", half, plateaus[pl], (unsigned)gap);
			}

			/* ---- and none of it was anything else */
			CHECK(R.pitch_clicks == 0 && R.half == half && C.rate_q16 == rate,
			      "half %+d rail %d: the pitch was touched (clicks=%d)", half,
			      plateaus[pl], R.pitch_clicks);
			CHECK(R.target_moves == 0 && !R.fxo.fx_open && R.fxo.latch_mask == 0u &&
			      R.fxo.momentary_mask == 0u && R.reverse_toggles == 0 &&
			      R.loop_enters == 0 && R.play_taps == 0 && R.fn_taps == 0 &&
			      !C.loop_active,
			      "half %+d rail %d: a Volume-band sample on the sweep, or the "
			      "rocker itself, became an FX, loop, reverse or tap gesture "
			      "(target=%d latch=0x%x rev=%d loop=%d)", half, plateaus[pl],
			      R.target_moves, R.fxo.latch_mask, R.reverse_toggles,
			      R.loop_enters);
			rocker_off();
			R.fn = false;
			run_ms(300u);
			CHECK(!SCR.active && XDIR == 1 && C.scr_cmd == 0u,
			      "half %+d rail %d: the hand did not come off", half, plateaus[pl]);
			CHECK(R.pitch_clicks == 0, "half %+d rail %d: the release was a pitch "
			      "click", half, plateaus[pl]);
			check_invariants("forward from the rail");
			CHECK(O.back_bad == 0u && O.sample_bad == 0u && O.eof_under_hand == 0u,
			      "half %+d rail %d: %u backward and %u forward samples were not "
			      "the tape at the cursor", half, plateaus[pl],
			      (unsigned)O.back_bad, (unsigned)O.sample_bad);
		}
	}
}

/* ====================================================================== */
/* A.4 -- st73: WHAT A PRESS DOES, BY HOW LONG IT IS                       */
/* ====================================================================== */

static void case_musical(void)
{
	static const uint32_t press_ms[] = { 40u, 150u, 400u };
	unsigned dir, q;
	int64_t dist[2][3];
	uint32_t peak[2][3];

	CASE("the response, through the real control pass: a 40 ms tap is a brief "
	     "excursion above the sustained limit; longer presses travel further; "
	     "the two directions answer alike; at rest nothing plays, and release "
	     "resumes from exactly there");
	for (dir = 0; dir < 2u; dir++) {
		for (q = 0; q < 3u; q++) {
			uint32_t trial;

			/* eight places on the tape: where a press falls against
			 * the batches in memory decides how high storage lets it
			 * go, and the figures are the average hand's */
			dist[dir][q] = 0;
			peak[dir][q] = 0u;
			for (trial = 0; trial < 8u; trial++) {
				int64_t x0;
				uint32_t i;

				machine(0, 6000u + trial * 13u);
				R.fn = true;
				run_ms(240u);
				/* a first press, to be standing under the hand */
				rocker_to(dir ? A_RDOWN : A_RUP);
				run_ms(60u);
				rocker_off();
				run_ms(200u);
				CHECK(SCR.active && SCR.v_q16 == 0,
				      "setup: standing under the hand");
				x0 = xq16();
				O.scr_vpeak[0] = O.scr_vpeak[1] = 0u;
				/* the plateau, straight: a sample caught on the
				 * sweep delays the debounce by a pass each way, and
				 * only the forward rocker has bands to sweep through
				 * (case_forward holds that); what is compared here
				 * is the same press, both ways */
				R.ain1 = dir ? A_RDOWN : A_RUP;
				run_ms(press_ms[q]);
				R.ain1 = A_IDLE;
				for (i = 0; i < 40u; i++) {
					run_block();
				}
				CHECK(SCR.v_q16 == 0, "a %u ms press: not at rest 200 ms after "
				      "it", (unsigned)press_ms[q]);
				dist[dir][q] += (xq16() - x0) / 8;
				if (O.scr_vpeak[dir] > peak[dir][q]) {
					peak[dir][q] = O.scr_vpeak[dir];
				}
				CHECK(O.scr_vpeak[dir ^ 1u] == 0u,
				      "a %u ms press %s moved the tape the other way too",
				      (unsigned)press_ms[q], dir ? "backward" : "forward");
				check_invariants("press durations");
			}
		}
		CHECK(peak[dir][0] >= ST_SCR_SUSTAIN_Q16,
		      "%s: a 40 ms tap peaked at %u; a brief excursion should clear the "
		      "sustained limit %u", dir ? "backward" : "forward",
		      (unsigned)peak[dir][0], (unsigned)ST_SCR_SUSTAIN_Q16);
		{
			const int64_t a = dir ? -dist[dir][0] : dist[dir][0];
			const int64_t b = dir ? -dist[dir][1] : dist[dir][1];
			const int64_t c = dir ? -dist[dir][2] : dist[dir][2];

			CHECK(a > ((int64_t)BLK_FRAMES << 16) && a < b && b < c,
			      "%s: 40 / 150 / 400 ms presses travelled %lld / %lld / %lld "
			      "frames", dir ? "backward" : "forward", (long long)(a >> 16),
			      (long long)(b >> 16), (long long)(c >> 16));
			/* not uniform: the tap's average speed is well above the
			 * long press's */
			CHECK(a * 400 > c * 40 * 3 / 2,
			      "%s: a 40 ms tap averaged %lld frames/ms, a 400 ms press %lld "
			      "-- every gesture the same speed", dir ? "backward" : "forward",
			      (long long)((a >> 16) / 40), (long long)((c >> 16) / 400));
			printf("    %s: 40 ms tap %lld frames (peak %u.%02ux), 150 ms %lld, "
			       "400 ms %lld\n", dir ? "backward" : "forward ",
			       (long long)(a >> 16), (unsigned)(peak[dir][0] >> 16),
			       (unsigned)(((peak[dir][0] & 0xFFFFu) * 100u) >> 16),
			       (long long)(b >> 16), (long long)(c >> 16));
		}
	}
	for (q = 0; q < 3u; q++) {
		const int64_t f = dist[0][q], b = -dist[1][q];

		CHECK(f * 10 >= b * 8 && b * 10 >= f * 8,
		      "a %u ms press travels %lld frames forward and %lld backward",
		      (unsigned)press_ms[q], (long long)(f >> 16), (long long)(b >> 16));
	}

	/* ---- AT REST NOTHING PLAYS, and release resumes from there */
	{
		int64_t x_rest, x_rel;
		uint32_t reads0, aud0, i;

		machine(-3, 6000u);
		R.fn = true;
		run_ms(240u);
		rocker_to(A_RDOWN);
		run_ms(300u);
		rocker_off();
		run_ms(100u);
		CHECK(SCR.active && SCR.v_q16 == 0, "setup: standing");
		x_rest = xq16();
		reads0 = ST.reads;
		aud0 = D.runs;
		run_ms(1500u);
		CHECK(xq16() == x_rest && O.rest_moved == 0u,
		      "1.5 s at rest moved the tape %lld Q16 -- a hidden timeline",
		      (long long)(xq16() - x_rest));
		CHECK(ST.reads - reads0 <= 2u * NS, "%u reads while standing still",
		      (unsigned)(ST.reads - reads0));
		(void)aud0;
		R.fn = false;
		/* the block the hand lets go on, and the two the velocity takes to
		 * come back up to the song's */
		x_rel = xq16();
		for (i = 0; i < 4u && SCR.active; i++) {
			run_block();
		}
		CHECK(!SCR.active && xq16() >= x_rel &&
		      xq16() - x_rel <= (int64_t)C.rate_q16 * BLK_FRAMES * 4,
		      "release from rest: the tape is %lld Q16 on from where it stood "
		      "after %u blocks -- not a continuation from there",
		      (long long)(xq16() - x_rel), (unsigned)i);
		CHECK(x_rel == x_rest, "the tape had moved before the release (%lld)",
		      (long long)(x_rel - x_rest));
		run_ms(400u);
		CHECK(xq16() > x_rest, "and it plays on");
		check_invariants("rest and release");
	}
}

/* ====================================================================== */
/* A.5 -- st73: THE SCRUB, THROUGH THE CONTROL PASS                        */
/* ====================================================================== */

static void case_scrub_transition(void)
{
	unsigned dir;

	CASE("the scrub: not before 750 ms, then a climb with no step and no seek to "
	     "the sustained limit; a change of direction or a rest starts the count "
	     "again; FUNCTION up leaves it");
	for (dir = 0; dir < 2u; dir++) {
		uint32_t i, early = 0u, jump = 0u, steps = 0u, climb_blocks = 0u;
		int32_t vprev;
		int64_t xprev;
		const int plateau = dir ? A_RDOWN : A_RUP;

		machine(0, dir ? 30000u : 6000u);
		R.fn = true;
		run_ms(240u);
		rocker_to(plateau);
		/* up to just short of the hold: a stroke running down, no scrub */
		for (i = 0; i < (ST_SCR_SCRUB_HOLD_MS - 40u) * 1000u / BLOCK_US; i++) {
			run_block();
			if ((C.scr_cmd & ST_SCR_CMD_SCRUB) != 0u || R.scr_scrubs != 0) {
				early++;
			}
		}
		CHECK(early == 0u, "%s: the scrub began %u blocks early",
		      dir ? "backward" : "forward", (unsigned)early);
		CHECK((uint32_t)(SCR.v_q16 < 0 ? -SCR.v_q16 : SCR.v_q16) < ST_SCR_DRAG_Q16 + 64u,
		      "%s: just before the scrub the tape is at the drag (%d)",
		      dir ? "backward" : "forward", (int)SCR.v_q16);
		/* across the transition */
		vprev = SCR.v_q16;
		xprev = xq16();
		for (i = 0; i < 120u; i++) {
			const int32_t mag_prev = vprev < 0 ? -vprev : vprev;
			int32_t mag;
			int64_t d;

			run_block();
			mag = SCR.v_q16 < 0 ? -SCR.v_q16 : SCR.v_q16;
			if (mag - mag_prev > (int32_t)ST_SCR_SCRUB_SLEW_Q16) {
				steps++;
			}
			if (mag > mag_prev) {
				climb_blocks++;
			}
			d = xq16() - xprev;
			if (d < 0) {
				d = -d;
			}
			if (d > (int64_t)mag * BLK_FRAMES + (1 << 16)) {
				jump++;
			}
			vprev = SCR.v_q16;
			xprev = xq16();
		}
		CHECK(R.scr_scrubs == 1 && (C.scr_cmd & ST_SCR_CMD_SCRUB) != 0u,
		      "%s: one direction held past %u ms is %d scrub transitions",
		      dir ? "backward" : "forward", ST_SCR_SCRUB_HOLD_MS, R.scr_scrubs);
		CHECK(steps == 0u && jump == 0u,
		      "%s: into the scrub the velocity stepped %u times and the position "
		      "jumped %u", dir ? "backward" : "forward", (unsigned)steps,
		      (unsigned)jump);
		CHECK(climb_blocks >= 16u,
		      "%s: the climb into the scrub took %u blocks -- a step, not an "
		      "acceleration", dir ? "backward" : "forward", (unsigned)climb_blocks);
		CHECK((uint32_t)(dir ? -SCR.v_q16 : SCR.v_q16) <= ST_SCR_SUSTAIN_Q16 &&
		      (uint32_t)(dir ? -SCR.v_q16 : SCR.v_q16) >= ST_SCR_SUSTAIN_Q16 * 9u / 10u,
		      "%s: the scrub runs at %d, want %u", dir ? "backward" : "forward",
		      (int)SCR.v_q16, (unsigned)ST_SCR_SUSTAIN_Q16);
		CHECK(R.scr_strokes[dir] == 1,
		      "%s: becoming a scrub was a new stroke (%d)", dir ? "backward" : "forward",
		      R.scr_strokes[dir]);
		/* a change of direction: a stroke, and the count starts again */
		if (dir) {
			one_pass_at(800);
			R.ain1 = A_RUP;
		} else {
			one_pass_at(800);
			R.ain1 = A_RDOWN;
		}
		run_ms(200u);
		CHECK((C.scr_cmd & ST_SCR_CMD_SCRUB) == 0u && R.scr_scrubs == 1 &&
		      ((SCR.v_q16 < 0) != (dir != 0u)),
		      "%s: turning out of a scrub left the scrub on, or did not turn (v=%d)",
		      dir ? "backward" : "forward", (int)SCR.v_q16);
		run_ms(ST_SCR_SCRUB_HOLD_MS - 300u);
		CHECK(R.scr_scrubs == 1, "%s: the count did not start again at the turn",
		      dir ? "backward" : "forward");
		/* a rest: the count starts again */
		rocker_off();
		run_ms(80u);
		rocker_to(dir ? A_RUP : A_RDOWN);
		run_ms(ST_SCR_SCRUB_HOLD_MS - 100u);
		CHECK(R.scr_scrubs == 1, "%s: the count did not start again at the rest",
		      dir ? "backward" : "forward");
		run_ms(200u);
		CHECK(R.scr_scrubs == 2, "%s: and then it does scrub (%d)",
		      dir ? "backward" : "forward", R.scr_scrubs);
		/* FUNCTION up, rocker still down: out, to the song's own rate */
		R.fn = false;
		run_ms(60u);
		CHECK(!SCR.active && C.scr_cmd == 0u && XDIR == 1,
		      "%s: FUNCTION up did not leave the scrub", dir ? "backward" : "forward");
		{
			const int64_t xa = xq16();

			step(100u);
			CHECK(xq16() - xa == (int64_t)C.rate_q16 * BLK_FRAMES * 100,
			      "%s: after the scrub the song travelled %lld Q16 in 100 blocks, "
			      "want its own rate exactly", dir ? "backward" : "forward",
			      (long long)(xq16() - xa));
		}
		rocker_off();
		run_ms(200u);
		CHECK(R.pitch_clicks == 0, "%s: the scrub's rocker became a pitch click",
		      dir ? "backward" : "forward");
		check_invariants("scrub transition");
		CHECK(O.scr_stalled == 0u, "%s: %u blocks stalled", dir ? "backward" : "forward",
		      (unsigned)O.scr_stalled);
	}
	/* forty alternations just short of the hold never scrub */
	{
		uint32_t i;

		machine(0, 30000u);
		R.fn = true;
		run_ms(240u);
		for (i = 0; i < 40u; i++) {
			if (i & 1u) {
				one_pass_at(800);
				R.ain1 = A_RUP;
			} else {
				if (R.ain1 >= 950) {
					one_pass_at(800);
				}
				R.ain1 = A_RDOWN;
			}
			run_ms(ST_SCR_SCRUB_HOLD_MS - 120u);
		}
		CHECK(R.scr_scrubs == 0 && O.scr_vpeak[0] <= ST_SCR_PEAK_Q16,
		      "alternating for %u s scrubbed %d times",
		      (unsigned)(40u * (ST_SCR_SCRUB_HOLD_MS - 120u) / 1000u), R.scr_scrubs);
		check_invariants("alternating short of the hold");
	}
}

/* ====================================================================== */
/* A.6 -- st73: TAPE IN HAND, AND TAPE THAT HAS TO BE FETCHED              */
/* ====================================================================== */

static void case_transient_and_sustained(void)
{
	unsigned dir;

	CASE("transient and sustained: a stroke goes above the sustained limit only "
	     "out of tape already in memory; near the edge of memory the whole tape "
	     "eases instead of stalling; a late stem slows all four alike; slow "
	     "storage slows the scrub, it does not break it");

	/* ---- TAPE IN HAND. From ordinary playback with a batch and more in
	 * front of the head, a forward stroke's first block is the full peak,
	 * storage did not lower it, and not one read was needed for it. */
	{
		uint32_t t, tries = 0u, full = 0u;

		for (t = 0; t < 60u; t++) {
			uint32_t edge = 0u, rw, reads0;

			machine(0, 6000u + t);
			rw = st_xport_runway(S, MB, 1, SONG_SECTORS, pin_lookup, false, 0u, 0u,
					     &edge);
			if (rw < 1792u + BLK_FRAMES) {
				continue;
			}
			tries++;
			reads0 = ST.reads;
			O.scr_governed = 0u;
			ST.avail_us = 0u;               /* storage does nothing at all */
			cmd_blocks(CMD_FWD, 1u);
			if (SCR.v_q16 == (int32_t)ST_SCR_PEAK_Q16 && O.scr_governed == 0u &&
			    ST.reads == reads0) {
				full++;
			}
			check_invariants("a stroke out of memory alone");
		}
		CHECK(tries >= 3u && full == tries,
		      "with 1792 frames and more in memory ahead, %u of %u forward strokes "
		      "opened at the peak with no read", (unsigned)full, (unsigned)tries);
	}

	/* ---- AND FROM ORDINARY PLAYBACK EVERY FORWARD PRESS OPENS FAST. The
	 * batch ahead has been on request since the head entered this one; the
	 * governor has watched that edge all along and knows how little of the
	 * wait is left. One that started counting on the block the rocker went
	 * down would take the fetch to be starting only now, and on the blocks
	 * where the runway is shortest would hold the first stroke at exactly
	 * the speed the tape already had -- st72's forward defect again, for a
	 * block or three, a third of the time. */
	{
		uint32_t t, slow = 0u, lowest = UINT32_MAX;

		for (t = 0; t < 120u; t++) {
			machine(0, 6000u + t);
			cmd_blocks(CMD_FWD, 1u);
			if ((uint32_t)SCR.v_q16 < lowest) {
				lowest = (uint32_t)SCR.v_q16;
			}
			if (SCR.v_q16 < (int32_t)ST_SCR_SUSTAIN_Q16) {
				slow++;
			}
		}
		printf("    120 forward presses from ordinary playback: the slowest first "
		       "block was %u.%02ux\n", (unsigned)(lowest >> 16),
		       (unsigned)(((lowest & 0xFFFFu) * 100u) >> 16));
		CHECK(slow == 0u, "%u of 120 forward presses from ordinary playback opened "
		      "under the sustained limit (lowest %u; the song is at %u)",
		      (unsigned)slow, (unsigned)lowest, (unsigned)C.rate_q16);
	}

	/* ---- THE EDGE OF MEMORY. Storage frozen, the hand pushes on: the tape
	 * slows as the runway runs out, never uses more than two thirds of what
	 * is left in a block, never renders past it, and does not stall until
	 * it is down to the crawl. */
	for (dir = 0; dir < 2u; dir++) {
		uint32_t i, over = 0u, rising = 0u, edge = 0u, rw0, rwp;
		int32_t vprev = 0;

		machine(0, 6000u);
		cmd_blocks(CMD_REST, 30u);              /* standing; the ring settles */
		ST.avail_us = 0u;                       /* and then storage stops */
		rw0 = st_xport_runway(S, MB, dir ? -1 : 1, SONG_SECTORS, pin_lookup, false, 0u,
				      0u, &edge);
		CHECK(rw0 >= 700u && rw0 <= 2u * FPS * REFILL,
		      "setup: %u frames in memory %s of the head", (unsigned)rw0,
		      dir ? "behind" : "ahead");
		rwp = rw0;
		O.scr_stalled = 0u;
		for (i = 0; i < 40u; i++) {
			const int64_t x0 = xq16();
			uint32_t rw, used;

			cmd_blocks(dir ? CMD_BACK : CMD_FWD, 1u);
			used = (uint32_t)(((dir ? x0 - xq16() : xq16() - x0)) >> 16);
			rw = st_xport_runway(S, MB, dir ? -1 : 1, SONG_SECTORS, pin_lookup, false,
					     0u, 0u, &edge);
			/* the crawl (16 frames a block) is allowed to finish the
			 * job; above it, two thirds of what was left at most */
			{
				/* ... unless the tape was simply going too fast to get
				 * down to that in one block: a brake is a slew too */
				const int32_t mp = vprev < 0 ? -vprev : vprev;
				const uint32_t braking = (mp > (int32_t)ST_SCR_SLEW_Q16)
					? (uint32_t)((((int64_t)(mp - (int32_t)ST_SCR_SLEW_Q16)) *
						      BLK_FRAMES) >> 16) + 2u
					: 0u;

				if (used > 17u && used * 3u > rwp * 2u + 3u && used > braking) {
					over++;
				}
			}
			if (i > 3u && (SCR.v_q16 < 0 ? -SCR.v_q16 : SCR.v_q16) >
				       (vprev < 0 ? -vprev : vprev) + 64) {
				rising++;
			}
			vprev = SCR.v_q16;
			rwp = rw;
			if (rw > (uint32_t)(6u * 17u) && O.scr_stalled != 0u) {
				CHECK(false, "%s: stalled with %u frames still in memory",
				      dir ? "backward" : "forward", (unsigned)rw);
				break;
			}
		}
		CHECK(over == 0u, "%s: %u blocks used more than two thirds of the runway",
		      dir ? "backward" : "forward", (unsigned)over);
		CHECK(rising == 0u, "%s: running out of memory the tape sped up %u times",
		      dir ? "backward" : "forward", (unsigned)rising);
		CHECK(O.scr_governed >= 10u && rwp < 200u,
		      "%s: %u blocks were governed and %u frames are left",
		      dir ? "backward" : "forward", (unsigned)O.scr_governed, (unsigned)rwp);
		/* storage comes back: the tape is thrown on, nothing was lost */
		ST.avail_us = 4300u;
		cmd_blocks(dir ? CMD_BACK : CMD_FWD, 40u);
		CHECK((uint32_t)(SCR.v_q16 < 0 ? -SCR.v_q16 : SCR.v_q16) >= ST_SCR_DRAG_Q16,
		      "%s: storage came back and the tape is at %d", dir ? "backward" : "forward",
		      (int)SCR.v_q16);
		check_invariants("the edge of memory");
		CHECK(O.sample_bad == 0u && O.back_bad == 0u && O.ring_violations == 0u,
		      "%s: something was rendered that was not in memory",
		      dir ? "backward" : "forward");
	}

	/* ---- ONE LATE STEM SLOWS ALL FOUR. Stem 2's reads take three times as
	 * long while the hand scrubs: the tape -- the whole tape -- is governed,
	 * the four stems never separate, and nobody plays on without it. */
	for (dir = 0; dir < 2u; dir++) {
		uint32_t k;
		int64_t x0;

		machine(0, dir ? 30000u : 6000u);
		cmd_blocks(dir ? CMD_BACK : CMD_FWD, 150u);
		ST.read_us[2] = 3u * ST_LAT_READ_TYP_US;
		ST.slow_us[2] = 4000000;
		O.scr_governed = 0u;
		O.scr_stalled = 0u;
		O.scr_blocks = 0u;
		x0 = xq16();
		cmd_blocks(dir ? CMD_BAKS : CMD_FWDS, 600u);
		CHECK(O.scr_governed > 50u,
		      "%s: one slow stem governed the tape on only %u of 600 blocks",
		      dir ? "backward" : "forward", (unsigned)O.scr_governed);
		CHECK(O.scr_stalled * 20u <= 600u,
		      "%s: one slow stem stalled %u of 600 blocks -- it should slow the "
		      "tape, not break it", dir ? "backward" : "forward", (unsigned)O.scr_stalled);
		for (k = 0; k < NS; k++) {
			CHECK(S[k].song_frame == master(),
			      "%s: stem %u is %d frames from the master", dir ? "backward" : "forward",
			      (unsigned)k, (int)(S[k].song_frame - master()));
		}
		{
			const int64_t d = dir ? x0 - xq16() : xq16() - x0;

			CHECK(d > 0 && d < (int64_t)ST_SCR_SUSTAIN_Q16 * BLK_FRAMES * 600,
			      "%s: with one slow stem 600 blocks of scrub covered %lld frames",
			      dir ? "backward" : "forward", (long long)(d >> 16));
			printf("    %s scrub with one stem's reads 3x slow: mean %u.%02ux, %u "
			       "governed, %u stalled of 600\n", dir ? "backward" : "forward ",
			       (unsigned)((d / (600 * BLK_FRAMES)) >> 16),
			       (unsigned)((((d / (600 * BLK_FRAMES)) & 0xFFFF) * 100) >> 16),
			       (unsigned)O.scr_governed, (unsigned)O.scr_stalled);
		}
		check_invariants("one slow stem");
	}

	/* ---- SLOW STORAGE, SUSTAINED. A streamer with four fifths of its usual
	 * time cannot deliver 1.5x. The scrub settles at what it CAN deliver,
	 * with no stall, and with healthy storage it holds the limit. */
	{
		static const uint32_t avail[] = { 3500u, 4300u };
		unsigned a;

		for (a = 0; a < 2u; a++) {
			for (dir = 0; dir < 2u; dir++) {
				int64_t x0, d;
				uint32_t mean_q16;

				machine(0, dir ? 60000u : 6000u);
				ST.avail_us = avail[a];
				cmd_blocks(dir ? CMD_BACK : CMD_FWD, 150u);
				cmd_blocks(dir ? CMD_BAKS : CMD_FWDS, 100u);
				O.scr_stalled = 0u;
				O.scr_runs_max = 0u;
				x0 = xq16();
				cmd_blocks(dir ? CMD_BAKS : CMD_FWDS, 1500u);
				d = dir ? x0 - xq16() : xq16() - x0;
				mean_q16 = (uint32_t)(d / (1500 * BLK_FRAMES));
				printf("    8 s %s scrub, streamer %u us a block: mean %u.%03ux, "
				       "%u stalled, most runs in a block %u\n",
				       dir ? "backward" : "forward ", (unsigned)avail[a],
				       (unsigned)(mean_q16 >> 16),
				       (unsigned)(((mean_q16 & 0xFFFFu) * 1000u) >> 16),
				       (unsigned)O.scr_stalled, (unsigned)O.scr_runs_max);
				CHECK(O.scr_stalled == 0u, "%s scrub, streamer %u us: %u blocks "
				      "stalled", dir ? "backward" : "forward", (unsigned)avail[a],
				      (unsigned)O.scr_stalled);
				if (a == 1u) {
					CHECK(mean_q16 >= ST_SCR_SUSTAIN_Q16 * 97u / 100u &&
					      mean_q16 <= ST_SCR_SUSTAIN_Q16,
					      "%s scrub on healthy storage averaged %u, want "
					      "%u", dir ? "backward" : "forward",
					      (unsigned)mean_q16, (unsigned)ST_SCR_SUSTAIN_Q16);
				} else {
					CHECK(mean_q16 > ST_RS_ONE && mean_q16 < ST_SCR_SUSTAIN_Q16,
					      "%s scrub on slow storage averaged %u: it should "
					      "settle between nominal and the limit",
					      dir ? "backward" : "forward", (unsigned)mean_q16);
				}
				/* BOUNDED RENDER WORK: at 2x a block walks two sector
				 * joins at most, and each costs the floored run and
				 * the forced frame */
				CHECK(O.scr_runs_max <= 8u, "%s scrub: %u runs in one block",
				      dir ? "backward" : "forward", (unsigned)O.scr_runs_max);
				check_invariants("sustained scrub");
			}
		}
	}

	/* ---- AND THE PEAK'S RENDER WORK: forty strokes at full throw */
	{
		uint32_t i;

		machine(0, 6000u);
		instant_storage();
		O.scr_runs_max = 0u;
		for (i = 0; i < 40u; i++) {
			cmd_blocks((i & 1u) ? CMD_FWD : CMD_BACK, 6u);
		}
		CHECK(O.scr_vpeak[0] == ST_SCR_PEAK_Q16 || O.scr_vpeak[1] == ST_SCR_PEAK_Q16,
		      "forty strokes never reached the peak (%u / %u)",
		      (unsigned)O.scr_vpeak[0], (unsigned)O.scr_vpeak[1]);
		CHECK(O.scr_runs_max <= 8u, "a stroke at the peak took %u runs in one block",
		      (unsigned)O.scr_runs_max);
		check_invariants("strokes at the peak");
	}
}

/* ====================================================================== */
/* THE SHUTTLE HOLDS ONE SPEED (st80): a rocker held steady is a tape      */
/* running steady, whatever storage can deliver                            */
/* ====================================================================== */

static uint32_t g_cseed;
static uint32_t crnd(void)
{
	g_cseed = g_cseed * 1664525u + 1013904223u;
	return g_cseed >> 8;
}

static uint32_t vabs(const st_scr_xport_t *x)
{
	return (uint32_t)((x->v_q16 < 0) ? -x->v_q16 : x->v_q16);
}

/* One scrubbed block with a chosen cap. Returns the speed it ended at. */
static uint32_t ceil_blk(st_scr_xport_t *x, int dir, uint32_t cap)
{
	const uint32_t cmd = ST_SCR_CMD_ON | ST_SCR_CMD_SCRUB |
			     ((dir > 0) ? ST_SCR_CMD_FWD : ST_SCR_CMD_BACK);

	(void)st_scr_xport_block(x, cmd, ST_RS_ONE, cap);
	return vabs(x);
}

/* A shuttle that has arrived at its ceiling, with nothing in its way, on a
 * transport that has only just been reset. */
static void ceil_arrive(st_scr_xport_t *x, int dir)
{
	uint32_t i;

	st_scr_xport_reset(x);
	for (i = 0; i < 80u; i++) {
		(void)ceil_blk(x, dir, ST_SCR_CAP_FREE);
	}
}

/* The rocker let go with FUNCTION still down, for `n` blocks: the hold ends. */
static void ceil_rest(st_scr_xport_t *x, uint32_t n)
{
	uint32_t i;

	for (i = 0; i < n; i++) {
		(void)st_scr_xport_block(x, ST_SCR_CMD_ON, ST_RS_ONE, ST_SCR_CAP_FREE);
	}
}

/* STORAGE THAT CANNOT SUPPLY IT, as the governor presents it to the scrub:
 * the cap of a ring fed `supply` frames a block and drained by the tape.
 * A bucket, not the transport -- the transport is further down; this is for
 * the rules, where the numbers have to be known exactly. */
typedef struct {
	int32_t  level;      /* frames in front of the head */
	uint32_t supply;     /* frames a block storage adds */
	uint32_t batch;      /* ...in lumps of this many */
	uint32_t owed;       /* frames read, not yet a whole lump */
} bucket_t;

static uint32_t bucket_cap(bucket_t *b)
{
	b->owed += b->supply;
	while (b->owed >= b->batch) {
		b->owed -= b->batch;
		b->level += (int32_t)b->batch;
	}
	if (b->level > 3060) {
		b->level = 3060;                         /* a full ring */
	}
	/* the governor's own rule, aged: runway over a block and a half */
	return (uint32_t)(((int64_t)(b->level > 0 ? b->level : 0) << 16) / 384);
}

static uint32_t bucket_blk(st_scr_xport_t *x, int dir, bucket_t *b)
{
	const uint32_t v = ceil_blk(x, dir, bucket_cap(b));

	b->level -= (int32_t)(((uint64_t)v * 256u) >> 16);
	return v;
}

/* What a held rocker's speed did over a stretch: its range, and how often
 * it swung. A SWING is the speed travelling at least `thr` one way after
 * having travelled at least `thr` the other -- one for each time the tape
 * audibly changed its mind. A steady tape has none; st78's had 250 in 8 s. */
typedef struct {
	uint32_t vmin, vmax, swings, n;
	uint64_t sum;
	uint32_t ext, thr;
	int      going;
} steady_t;

static void steady_reset(steady_t *t, uint32_t thr)
{
	memset(t, 0, sizeof(*t));
	t->vmin = UINT32_MAX;
	t->thr = thr;
}

static void steady_feed(steady_t *t, uint32_t v)
{
	if (t->n++ == 0u) {
		t->ext = v;
	}
	t->sum += v;
	if (v < t->vmin) {
		t->vmin = v;
	}
	if (v > t->vmax) {
		t->vmax = v;
	}
	if (t->going >= 0) {
		if (v > t->ext) {
			t->ext = v;
		} else if (t->ext - v >= t->thr) {
			t->swings += (t->going > 0) ? 1u : 0u;
			t->going = -1;
			t->ext = v;
		}
	}
	if (t->going < 0) {
		if (v < t->ext) {
			t->ext = v;
		} else if (v - t->ext >= t->thr) {
			t->swings++;
			t->going = 1;
			t->ext = v;
		}
	}
}

static uint32_t steady_mean(const steady_t *t)
{
	return (t->n != 0u) ? (uint32_t)(t->sum / t->n) : 0u;
}

#define X1000(q) (unsigned)((q) >> 16), (unsigned)((((q) & 0xFFFFu) * 1000u) >> 16)

static void case_scrub_ceiling(void)
{
	st_scr_xport_t x;
	uint32_t i, v = 0u;
	unsigned dir;

	CASE("the shuttle holds one speed (st80): storage that keeps up is st73's scrub block "
	     "for block; storage that does not is a slower tape, not a shaken one -- and "
	     "(st81) a hiccup costs nothing and no hold leaves anything for the next");

	/* ---- THE RULES, on chosen caps ---------------------------------------- */
	for (dir = 0; dir < 2u; dir++) {
		const int d = dir ? -1 : 1;
		const char *const nm = dir ? "backward" : "forward";
		const uint32_t deep = ST_SCR_SUSTAIN_Q16 - ST_SCR_SUSTAIN_Q16 / 4u;
		bucket_t b;

		ceil_arrive(&x, d);
		CHECK(vabs(&x) == ST_SCR_SUSTAIN_Q16 && x.ceil_q16 == ST_SCR_SUSTAIN_Q16 &&
		      x.ceil_dir == d,
		      "%s: an unhindered shuttle runs at the sustained limit under a ceiling of it",
		      nm);

		/* st73's own easing -- a cap a little under the tape, one block in
		 * four -- is not short, for as long as you like */
		for (i = 0; i < 4000u; i++) {
			v = ceil_blk(&x, d, (i % 4u == 3u) ? ST_SCR_SUSTAIN_Q16 - ST_SCR_SUSTAIN_Q16 / 64u
							  : ST_SCR_CAP_FREE);
			if (x.ceil_dropped || x.win_short || x.ceil_q16 != ST_SCR_SUSTAIN_Q16) {
				break;
			}
		}
		CHECK(i == 4000u && x.shorts == 0u,
		      "%s: a 1.5%% easing every fourth block for 21 s was taken for a shortage "
		      "(block %u)", nm, (unsigned)i);
		CHECK(v >= ST_SCR_SUSTAIN_Q16 - ST_SCR_SUSTAIN_Q16 / 64u,
		      "%s: and the tape is still at the limit (%u)", nm, (unsigned)v);

		/* AN ARRIVAL IS NOT A SHORTAGE. st73 turning from a forward scrub
		 * straight into a backward one, as the renders have it: capped
		 * deep, climbing for eight blocks, capped deep again -- and then
		 * at the limit, untouched, for as long as the button is down. */
		st_scr_xport_reset(&x);
		for (i = 0; i < 40u && vabs(&x) != ST_SCR_SUSTAIN_Q16; i++) {
			(void)ceil_blk(&x, d, ST_SCR_CAP_FREE);     /* to the limit, and no further */
		}
		v = ceil_blk(&x, d, deep);
		CHECK(v == deep, "%s: a deep cap is obeyed on the block it comes (%u)", nm, (unsigned)v);
		for (i = 0; i < 8u; i++) {
			(void)ceil_blk(&x, d, ST_SCR_CAP_FREE);
		}
		(void)ceil_blk(&x, d, deep);
		for (i = 0; i < 2000u; i++) {
			v = ceil_blk(&x, d, ST_SCR_CAP_FREE);
			if (x.ceil_dropped || x.ceil_q16 != ST_SCR_SUSTAIN_Q16) {
				break;
			}
		}
		CHECK(i == 2000u && v == ST_SCR_SUSTAIN_Q16 && x.shorts == 0u &&
		      x.ceil_q16 == ST_SCR_SUSTAIN_Q16,
		      "%s: two deep caps on arriving, then nothing: not measured, the ceiling "
		      "untouched, the tape at the limit (block %u, %u short)", nm, (unsigned)i,
		      (unsigned)x.shorts);

		/* NOT ENOUGH, ALL THE TIME. A ring fed 306 frames a block is 1.195x;
		 * the tape is asked for 1.5x. */
		ceil_arrive(&x, d);
		memset(&b, 0, sizeof(b));
		b.level = 3060;
		b.supply = 306u;
		b.batch = 1530u;
		{
			const uint32_t supply_q16 = (306u << 16) / 256u;
			uint32_t first_drop = 0u, drops = 0u, last = ST_SCR_SUSTAIN_Q16, rose = 0u;
			uint32_t over = 0u;
			steady_t t;

			steady_reset(&t, ST_RS_ONE / 100u);
			for (i = 0; i < 3000u; i++) {
				v = bucket_blk(&x, d, &b);
				if (x.ceil_dropped) {
					drops++;
					if (first_drop == 0u) {
						first_drop = i + 1u;
					}
				}
				rose += (x.ceil_q16 > last) ? 1u : 0u;
				last = x.ceil_q16;
				over += (v > x.ceil_q16) ? 1u : 0u;
				if (i >= 1500u) {
					steady_feed(&t, v);
				}
			}
			printf("    %s, a ring fed 1.195x, asked for 1.5x: the ceiling first comes down "
			       "at block %u, %u times in all, to %u.%03ux; the last 8 s run "
			       "%u.%03ux .. %u.%03ux, %u swings\n", nm, (unsigned)first_drop,
			       (unsigned)drops, X1000(x.ceil_q16), X1000(t.vmin), X1000(t.vmax),
			       (unsigned)t.swings);
			CHECK(first_drop != 0u &&
			      first_drop <= ST_SCR_SH_RUN * ST_SCR_SH_WIN + ST_SCR_SH_ARRIVE_MAX + 40u,
			      "%s: a shortage is acted on within ST_SCR_SH_RUN windows of arriving (block %u)",
			      nm, (unsigned)first_drop);
			CHECK(x.ceil_q16 < supply_q16 && x.ceil_q16 >= supply_q16 * 3u / 4u,
			      "%s: the ceiling settles under what storage supplies, and not far "
			      "under (%u against %u)", nm, (unsigned)x.ceil_q16, (unsigned)supply_q16);
			CHECK(rose == 0u, "%s: THE CEILING NEVER ROSE while the rocker was held "
			      "(%u times)", nm, (unsigned)rose);
			CHECK(over == 0u, "%s: the tape never ran above its ceiling (%u blocks)", nm,
			      (unsigned)over);
			CHECK(t.swings == 0u && t.vmax - t.vmin <= ST_RS_ONE / 50u,
			      "%s: once settled the tape holds its speed: %u swings of 1%%, range %u",
			      nm, (unsigned)t.swings, (unsigned)(t.vmax - t.vmin));
			/* IN ONE STEP: the last short window of the run says what storage
			 * supplies, and that is where the ceiling goes -- not down
			 * a sixteenth at a time, each one paid for with more of
			 * the tape being thrown about */
			CHECK(drops == 1u, "%s: a steady shortage took %u steps to find", nm,
			      (unsigned)drops);
		}

		/* st81: AND NOTHING IS REMEMBERED. The hold ends and leaves no
		 * trace: the next one, either way, starts from the limit -- and on
		 * the same storage finds the same speed again, by itself. */
		{
			const uint32_t found = x.ceil_q16;
			st_scr_xport_t fresh;
			uint32_t drops = 0u, first = 0u;

			ceil_rest(&x, 20u);
			CHECK(x.ceil_dir == 0, "%s: the hold has ended", nm);
			b.level = 3060;
			for (i = 0; i < 1500u; i++) {
				v = bucket_blk(&x, d, &b);
				if (i == 0u) {
					first = x.ceil_q16;
				}
				drops += x.ceil_dropped ? 1u : 0u;
			}
			CHECK(first == ST_SCR_SUSTAIN_Q16,
			      "%s: THE NEXT HOLD STARTED UNDER A CEILING OF %u, not the limit: "
			      "something of the last hold was kept", nm, (unsigned)first);
			CHECK(drops == 1u && x.ceil_q16 + (found >> 5) >= found &&
			      x.ceil_q16 <= found + (found >> 5) && v == x.ceil_q16,
			      "%s: on the same storage it finds the same speed again: %u, was %u "
			      "(%u steps)", nm, (unsigned)x.ceil_q16, (unsigned)found, (unsigned)drops);
			/* the other way, on storage with nothing wrong with it */
			ceil_rest(&x, 4u);
			for (i = 0; i < 400u; i++) {
				v = ceil_blk(&x, -d, ST_SCR_CAP_FREE);
				if (x.ceil_q16 != ST_SCR_SUSTAIN_Q16) {
					break;
				}
			}
			CHECK(i == 400u && v == ST_SCR_SUSTAIN_Q16,
			      "%s: A SHUTTLE THE OTHER WAY, AFTER ONE THAT WAS SLOWED, did not "
			      "run at the limit (block %u, ceiling %u, speed %u)", nm, (unsigned)i,
			      (unsigned)x.ceil_q16, (unsigned)v);
			/* and back again: what slowed it has gone, and so has the slowing */
			ceil_rest(&x, 4u);
			for (i = 0; i < 400u; i++) {
				v = ceil_blk(&x, d, ST_SCR_CAP_FREE);
			}
			CHECK(v == ST_SCR_SUSTAIN_Q16 && x.ceil_q16 == ST_SCR_SUSTAIN_Q16,
			      "%s: the shortage has gone and the shuttle is still slowed (%u)", nm,
			      (unsigned)v);
			/* stopping the transport leaves exactly a reset behind */
			st_scr_xport_rest(&x);
			st_scr_xport_reset(&fresh);
			CHECK(memcmp(&x, &fresh, sizeof(x)) == 0,
			      "%s: st_scr_xport_rest() left something behind", nm);
		}

		/* ENOUGH, BUT NOT JUST NOW (st81): one cap, long after arriving, and
		 * again later, thirty times -- deep ones and shallow ones. EACH IS
		 * LET PASS. st80 took an eighth or a sixteenth off the ceiling for
		 * every one after the first and ended this loop at the drag: a
		 * shuttle slower than the song, for hiccups no slower speed would
		 * have prevented. */
		ceil_arrive(&x, d);
		for (i = 0; i < 200u; i++) {
			(void)ceil_blk(&x, d, ST_SCR_CAP_FREE);
		}
		{
			uint32_t k, drops = 0u, back_by = 0u;

			for (k = 0; k < 30u; k++) {
				const bool is_deep = (k % 2u == 0u);
				uint32_t at = 0u;

				(void)ceil_blk(&x, d, is_deep ? ST_SCR_SUSTAIN_Q16 / 2u
							      : ST_SCR_SUSTAIN_Q16 -
								ST_SCR_SUSTAIN_Q16 / 10u);   /* the hiccup */
				for (i = 0; i < 200u; i++) {
					v = ceil_blk(&x, d, ST_SCR_CAP_FREE);
					drops += x.ceil_dropped ? 1u : 0u;
					if (at == 0u && v == ST_SCR_SUSTAIN_Q16) {
						at = i + 1u;
					}
				}
				if (at > back_by) {
					back_by = at;
				}
				if (x.ceil_q16 != ST_SCR_SUSTAIN_Q16 || v != ST_SCR_SUSTAIN_Q16) {
					break;
				}
			}
			CHECK(k == 30u && drops == 0u,
			      "%s: HICCUP %u (of 30, a second apart) LOWERED THE CEILING to %u -- "
			      "st80's ratchet (%u drops)", nm, k + 1u, (unsigned)x.ceil_q16,
			      (unsigned)drops);
			CHECK(back_by != 0u && back_by <= 32u,
			      "%s: and after each the tape is back at the limit within %u blocks",
			      nm, (unsigned)back_by);
			CHECK(x.shorts >= 30u, "%s: (they were seen: %u short windows)", nm,
			      (unsigned)x.shorts);
		}
		/* THREE HICCUPS IN HALF A SECOND, each throwing the tape to just over
		 * the drag -- from where the climb back is at its slowest, a whole
		 * window of it. Five windows running are under the ceiling and only
		 * three of them were pushed there; the others are the climb, which
		 * is the same hole and not another one. Still hiccups. */
		ceil_arrive(&x, d);
		for (i = 0; i < 200u; i++) {
			(void)ceil_blk(&x, d, ST_SCR_CAP_FREE);
		}
		{
			uint32_t k, drops = 0u;

			for (k = 0; k < 10u; k++) {
				for (i = 0; i < 400u; i++) {
					v = ceil_blk(&x, d, (i == 0u || i == 40u || i == 80u)
							    ? ST_SCR_DRAG_Q16 + ST_RS_ONE / 32u
							    : ST_SCR_CAP_FREE);
					drops += x.ceil_dropped ? 1u : 0u;
				}
			}
			CHECK(drops == 0u && x.ceil_q16 == ST_SCR_SUSTAIN_Q16 && v == ST_SCR_SUSTAIN_Q16,
			      "%s: ten bursts of three hiccups: the climb out of a hole was counted "
			      "as more holes (ceiling %u, %u drops)", nm,
			      (unsigned)x.ceil_q16, (unsigned)drops);
		}
		/* ...but two short windows running are not a hiccup, at any point in
		 * a hold: that is storage not keeping up, and it is acted on */
		ceil_arrive(&x, d);
		for (i = 0; i < 1000u; i++) {
			(void)ceil_blk(&x, d, ST_SCR_CAP_FREE);
		}
		for (i = 0; i < 8u * ST_SCR_SH_WIN && x.ceil_q16 == ST_SCR_SUSTAIN_Q16; i++) {
			(void)ceil_blk(&x, d, (i % 4u == 3u) ? ST_RS_ONE : ST_SCR_CAP_FREE);
		}
		CHECK(x.ceil_q16 < ST_SCR_SUSTAIN_Q16 && x.ceil_q16 >= ST_SCR_CEIL_FLOOR_Q16 &&
		      i > (ST_SCR_SH_RUN - 1u) * ST_SCR_SH_WIN && i <= (ST_SCR_SH_RUN + 1u) * ST_SCR_SH_WIN,
		      "%s: a shortage that begins five seconds into a hold is acted on after "
		      "ST_SCR_SH_RUN windows of it, and not before (block %u, ceiling %u)", nm,
		      (unsigned)i, (unsigned)x.ceil_q16);

		/* st81: AND NEVER TO THE SONG'S OWN SPEED OR UNDER IT. Storage that
		 * supplies next to nothing: the governor holds the tape to what
		 * there is, block by block, and the ceiling stops a sixteenth over
		 * the song's speed. */
		ceil_arrive(&x, d);
		memset(&b, 0, sizeof(b));
		b.level = 3060;
		b.supply = 128u;                                  /* half the song's speed */
		b.batch = 1530u;
		{
			uint32_t lowest = UINT32_MAX;

			for (i = 0; i < 6000u; i++) {
				(void)bucket_blk(&x, d, &b);
				if (x.ceil_q16 < lowest) {
					lowest = x.ceil_q16;
				}
			}
			CHECK(lowest == ST_SCR_CEIL_FLOOR_Q16 && lowest > ST_RS_ONE,
			      "%s: on storage that supplies half the song's speed the ceiling "
			      "went to %u (floor %u, the song's speed %u)", nm, (unsigned)lowest,
			      (unsigned)ST_SCR_CEIL_FLOOR_Q16, (unsigned)ST_RS_ONE);
		}

		/* THE STEP ITSELF IS NOT MEASURED: a ceiling just lowered, and the
		 * tape -- which was in a hole when it happened -- climbing to it */
		ceil_arrive(&x, d);
		memset(&b, 0, sizeof(b));
		b.level = 3060;
		b.supply = 306u;
		b.batch = 1530u;
		for (i = 0; i < 400u && x.ceil_q16 == ST_SCR_SUSTAIN_Q16; i++) {
			(void)bucket_blk(&x, d, &b);
		}
		{
			const uint32_t held = x.ceil_q16;
			uint32_t drops = 0u;

			(void)ceil_blk(&x, d, held / 3u);                 /* deep in a hole */
			for (i = 0; i < 400u; i++) {
				v = ceil_blk(&x, d, ST_SCR_CAP_FREE);
				drops += x.ceil_dropped ? 1u : 0u;
			}
			CHECK(drops <= 1u && v == x.ceil_q16,
			      "%s: the climb to a new ceiling is not counted against it (%u drops, "
			      "%u -> %u)", nm, (unsigned)drops, (unsigned)held, (unsigned)x.ceil_q16);
		}

		/* THE GOVERNOR STILL HAS THE LAST WORD, every block, whatever the
		 * ceiling; the ceiling never rises in a hold; and never under the floor */
		ceil_arrive(&x, d);
		g_cseed = 0x51ABu + dir;
		{
			uint32_t last = x.ceil_q16;

			for (i = 0; i < 20000u; i++) {
				const uint32_t r = crnd();
				const uint32_t cap = (r % 5u == 0u) ? ST_SCR_CAP_FREE
						   : ST_SCR_CRAWL_Q16 + (r >> 4) % (2u * ST_RS_ONE);
				const uint32_t before = vabs(&x);

				v = ceil_blk(&x, d, cap);
				if (v > before && v > cap) {
					break;                    /* climbed past the cap */
				}
				if (x.ceil_q16 > last || x.ceil_q16 < ST_SCR_CEIL_FLOOR_Q16 ||
				    x.ceil_q16 > ST_SCR_SUSTAIN_Q16 ||
				    (uint32_t)(d > 0 ? x.target_q16 : -x.target_q16) > x.ceil_q16) {
					break;
				}
				last = x.ceil_q16;
			}
			CHECK(i == 20000u, "%s: block %u: ceiling %u (was %u), cap or floor broken, "
			      "speed %u", nm, (unsigned)i, (unsigned)x.ceil_q16, (unsigned)last,
			      (unsigned)v);
		}

		/* LEAVING THE SHUTTLE ENDS THE HOLD; a turn ends it too */
		ceil_arrive(&x, d);
		ceil_rest(&x, 1u);
		CHECK(x.ceil_dir == 0, "%s: at rest there is no ceiling", nm);
		(void)ceil_blk(&x, d, ST_SCR_CAP_FREE);
		(void)ceil_blk(&x, -d, ST_SCR_CAP_FREE);
		CHECK(x.ceil_dir == -d && !x.arrived && x.shorts == 0u,
		      "%s: a turn is a new hold in the new direction", nm);
	}

	/* ---- A STROKE HAS NO CEILING ---------------------------------------- */
	st_scr_xport_reset(&x);
	for (i = 0; i < 400u; i++) {
		const uint32_t cmd = ST_SCR_CMD_ON | ((i / 40u) % 2u ? ST_SCR_CMD_FWD : ST_SCR_CMD_BACK) |
				     (((i / 40u) & ST_SCR_CMD_SEQ_MASK >> ST_SCR_CMD_SEQ_SHIFT)
				      << ST_SCR_CMD_SEQ_SHIFT);

		(void)st_scr_xport_block(&x, cmd, ST_RS_ONE, (i % 3u) ? ST_RS_ONE / 2u : ST_SCR_CAP_FREE);
		if (x.ceil_dir != 0 || x.ceil_dropped) {
			break;
		}
	}
	CHECK(i == 400u, "ten governed strokes: a stroke acquired a ceiling at block %u", (unsigned)i);
	/* ...nor does a shuttle that was slowed leave one for the stroke after */
	ceil_arrive(&x, 1);
	{
		bucket_t b;

		memset(&b, 0, sizeof(b));
		b.level = 3060;
		b.supply = 306u;
		b.batch = 1530u;
		for (i = 0; i < 600u; i++) {
			(void)bucket_blk(&x, 1, &b);
		}
		CHECK(x.ceil_q16 < ST_SCR_SUSTAIN_Q16, "(the shuttle before the stroke was slowed)");
	}
	ceil_rest(&x, 30u);
	for (i = 0; i < 40u; i++) {
		(void)st_scr_xport_block(&x, 0u, 0u, ST_SCR_CAP_FREE);     /* let go */
	}
	CHECK(!x.active, "(and the hand is off the tape)");
	(void)st_scr_xport_block(&x, CMD_FWD, 0u, ST_SCR_CAP_FREE);
	v = vabs(&x);
	(void)st_scr_xport_block(&x, CMD_FWD, 0u, ST_SCR_CAP_FREE);
	v = (vabs(&x) > v) ? vabs(&x) : v;
	CHECK(v == ST_SCR_PEAK_Q16, "a stroke is thrown to the peak whatever the shuttle "
	      "before it did (%u)", (unsigned)v);

	/* ---- ON THE STORAGE MODEL: THE ROCKER HELD, AND NOTHING ELSE -----------
	 *
	 * The whole transport, the streamer given a fixed time a block. 4300 us
	 * keeps up with 1.5x; the rest do not, by more and more. One hold of
	 * sixteen seconds from the scrub's first block, then the rocker let go
	 * and held again. Every block's speed is looked at.
	 *
	 * This is the case st78 and st79 failed on the device and passed here,
	 * because what was asked of the model was too little: st79's own gate
	 * allowed the speed a quarter of the song's range and six drops in
	 * eight seconds. A held rocker is allowed one speed.
	 */
	{
		/* st81: down to 3200 us, where storage supplies 1.196x and the
		 * shuttle settles at 1.12x. Under that the model cannot supply
		 * even the song's speed and a sixteenth (2900 us is 0.997x):
		 * there is no fast-forward to be had, and what the ceiling does
		 * then -- stop at its floor -- is in the rules above. */
		static const uint32_t avail[] = { 4300u, 3700u, 3500u, 3200u };
		unsigned a;

		for (a = 0; a < sizeof(avail) / sizeof(avail[0]); a++) {
			for (dir = 0; dir < 2u; dir++) {
				const char *const nm = dir ? "backward" : "forward ";
				const uint32_t go = dir ? CMD_BACK : CMD_FWD;
				const uint32_t sh = dir ? CMD_BAKS : CMD_FWDS;
				steady_t t, t2;
				uint32_t drops = 0u, rose = 0u, last, first_drop = 0u, last_drop = 0u, found;
				uint32_t drops2 = 0u, top2 = 0u;
				const bool healthy = (avail[a] >= 3700u);

				machine(0, dir ? 112000u : 6000u);
				ST.avail_us = avail[a];
				cmd_blocks(go, 150u);
				O.scr_stalled = 0u;
				steady_reset(&t, ST_RS_ONE / 100u);
				last = ST_SCR_SUSTAIN_Q16;
				for (i = 0; i < 3000u; i++) {
					cmd_blocks(sh, 1u);
					if (SCR.ceil_dropped) {
						drops++;
						last_drop = i + 1u;
						if (first_drop == 0u) {
							first_drop = i + 1u;
						}
					}
					rose += (SCR.ceil_q16 > last) ? 1u : 0u;
					last = SCR.ceil_q16;
					if (i >= 750u) {                     /* after its first 4 s */
						steady_feed(&t, vabs(&SCR));
					}
				}
				found = SCR.ceil_q16;
				printf("    %s, streamer %u us: settles at %u.%03ux after %u steps (first "
				       "at %u ms, last at %u ms); from 4 s to 16 s it runs %u.%03ux .. "
				       "%u.%03ux, %u swings of 1%%\n", nm, (unsigned)avail[a], X1000(found),
				       (unsigned)drops, (unsigned)(first_drop * 16u / 3u),
				       (unsigned)(last_drop * 16u / 3u), X1000(t.vmin),
				       X1000(t.vmax), (unsigned)t.swings);
				CHECK(O.scr_stalled == 0u, "%s %u us: %u blocks stalled", nm,
				      (unsigned)avail[a], (unsigned)O.scr_stalled);
				CHECK(rose == 0u, "%s %u us: the ceiling rose during the hold (%u times)",
				      nm, (unsigned)avail[a], (unsigned)rose);
				if (healthy) {
					/* st73's shuttle, block for block: the ceiling never
					 * moves, so min(ceiling, cap) is min(limit, cap) */
					CHECK(drops == 0u && found == ST_SCR_SUSTAIN_Q16,
					      "%s on storage that keeps up: the ceiling was lowered %u "
					      "times", nm, (unsigned)drops);
					CHECK(t.vmax == ST_SCR_SUSTAIN_Q16 &&
					      t.vmin >= ST_SCR_SUSTAIN_Q16 * 97u / 100u &&
					      steady_mean(&t) >= ST_SCR_SUSTAIN_Q16 * 99u / 100u,
					      "%s on storage that keeps up: %u..%u, mean %u", nm,
					      (unsigned)t.vmin, (unsigned)t.vmax, (unsigned)steady_mean(&t));
				} else {
					CHECK(first_drop != 0u && first_drop <= 188u,
					      "%s %u us: the shortage was acted on within a second "
					      "(block %u)", nm, (unsigned)avail[a], (unsigned)first_drop);
					/* ...AND SETTLED: every step it took, it took in its
					 * first four seconds */
					CHECK(last_drop <= 750u,
					      "%s %u us: the ceiling was still moving at block %u", nm,
					      (unsigned)avail[a], (unsigned)last_drop);
					/* ONE SPEED. Not a range, not a slow wander: from four
					 * seconds in to the end, within 2% and with no swing. */
					CHECK(t.vmax - t.vmin <= ST_RS_ONE / 50u,
					      "%s %u us: A HELD ROCKER, AND THE SPEED RANGED %u.%03ux .. "
					      "%u.%03ux", nm, (unsigned)avail[a], X1000(t.vmin),
					      X1000(t.vmax));
					CHECK(t.swings == 0u,
					      "%s %u us: A HELD ROCKER, AND THE SPEED SWUNG %u TIMES in "
					      "12 s -- st78 swung 30 times a second, st79 wandered over "
					      "a fifth of the song's speed", nm, (unsigned)avail[a],
					      (unsigned)t.swings);
					CHECK(drops <= 8u && found >= ST_SCR_CEIL_FLOOR_Q16 &&
					      found < ST_SCR_SUSTAIN_Q16,
					      "%s %u us: settled at %u after %u steps", nm,
					      (unsigned)avail[a], (unsigned)found, (unsigned)drops);
					CHECK(steady_mean(&t) + (found >> 6) >= found,
					      "%s %u us: and runs AT what it settled on (mean %u of %u)",
					      nm, (unsigned)avail[a], (unsigned)steady_mean(&t),
					      (unsigned)found);
				}

				/* THE ROCKER LET GO, AND HELD AGAIN, SEVEN TIMES (st81).
				 * Every hold starts from the limit -- nothing is carried --
				 * and every one ends up where the first did: no hold is
				 * any slower for the ones before it. */
				(void)t2; (void)drops2; (void)top2;
				{
					uint32_t h, hi = 0u, lo = UINT32_MAX, swings7 = 0u, carried = 0u;

					for (h = 0; h < 7u; h++) {
						steady_t t7;

						cmd_blocks(CMD_REST, 40u);
						cmd_blocks(go, 150u);
						steady_reset(&t7, ST_RS_ONE / 100u);
						for (i = 0; i < 750u; i++) {            /* 4 s each */
							cmd_blocks(sh, 1u);
							if (i == 0u && SCR.ceil_q16 != ST_SCR_SUSTAIN_Q16) {
								carried++;
							}
							if (i >= 375u) {
								steady_feed(&t7, vabs(&SCR));
							}
						}
						swings7 += t7.swings;
						if (t7.vmax > hi) {
							hi = t7.vmax;
						}
						if (t7.vmin < lo) {
							lo = t7.vmin;
						}
					}
					printf("    %s, streamer %u us, seven more holds of 4 s: their second "
					       "halves run %u.%03ux .. %u.%03ux across all seven, %u swings\n",
					       nm, (unsigned)avail[a], X1000(lo), X1000(hi), (unsigned)swings7);
					CHECK(carried == 0u,
					      "%s %u us: %u OF SEVEN LATER HOLDS STARTED UNDER A CEILING "
					      "LEFT BY AN EARLIER ONE", nm, (unsigned)avail[a], (unsigned)carried);
					/* (on storage that keeps up the 1% detector sees st73's
					 * own 1/64 easing, every batch: that is the shuttle
					 * everyone accepted, and its range is what is held) */
					CHECK(healthy ? (lo >= ST_SCR_SUSTAIN_Q16 * 97u / 100u)
						      : (swings7 == 0u),
					      "%s %u us: seven more holds, and their settled halves ran "
					      "%u.%03ux .. %u.%03ux with %u swings", nm, (unsigned)avail[a],
					      X1000(lo), X1000(hi), (unsigned)swings7);
					/* NO PROGRESSIVE DEGRADATION: the slowest of seven
					 * holds is within a sixteenth of what the first found */
					CHECK(lo + (found >> 4) >= found - (found >> 6) && hi <= ST_SCR_SUSTAIN_Q16,
					      "%s %u us: THE FIRST HOLD RAN AT %u.%03ux AND A LATER ONE AT "
					      "%u.%03ux", nm, (unsigned)avail[a], X1000(found), X1000(lo));
				}

				/* RELEASE: the hand comes off, the tape goes back to the
				 * song's speed in the song's direction and plays on from
				 * where it is -- no jump, forward or backward */
				{
					const int64_t at = xq16();
					int64_t moved;

					cmd_blocks(0u, 40u);
					moved = xq16() - at;
					CHECK(!SCR.active && SCR.ceil_dir == 0,
					      "%s %u us: released, and the hand still has the tape", nm,
					      (unsigned)avail[a]);
					CHECK(moved > (int64_t)30 * BLK_FRAMES * 65536 - (int64_t)(dir ? 4 : 1) * BLK_FRAMES * 65536 * 2 &&
					      moved < (int64_t)42 * BLK_FRAMES * 65536,
					      "%s %u us: 40 blocks after release the tape has played "
					      "%lld frames on from where the hand left it", nm,
					      (unsigned)avail[a], (long long)(moved >> 16));
				}
				check_invariants("the shuttle holds one speed");
			}
		}
	}

	/* ---- THE ENDS OF THE SONG ARE NOT A SHORTAGE ----------------------------
	 *
	 * Storage that keeps up, and a shuttle run into the last frame, then
	 * into the first. The governor eases the tape into both -- deeply, for
	 * a second or so -- and none of it is storage refusing anything, and
	 * the ceiling of the hold it happens in does not move for it.
	 */
	for (dir = 0; dir < 2u; dir++) {
		const char *const nm = dir ? "backward into the first frame" : "forward into the last frame";
		uint32_t drops = 0u, shorts = 0u, slowest = UINT32_MAX;

		machine(0, dir ? 4000u : 400u);
		if (!dir) {
			uint32_t k;

			for (k = 0; k < NS; k++) {
				(void)st_stream_seek(&S[k], SONG_FRAMES - 150000u);
			}
			rs_drop();
			step(60u);
		}
		ST.avail_us = 4300u;
		cmd_blocks(dir ? CMD_BACK : CMD_FWD, 150u);
		for (i = 0; i < 1500u; i++) {
			cmd_blocks(dir ? CMD_BAKS : CMD_FWDS, 1u);
			drops += SCR.ceil_dropped ? 1u : 0u;
			shorts += SCR.win_short ? 1u : 0u;
			if (i > 100u && vabs(&SCR) < slowest) {
				slowest = vabs(&SCR);
			}
		}
		CHECK(dir ? (master() <= 2u) : (master() == SONG_FRAMES - 1u),
		      "%s: the tape is at %u -- this case is not reaching the end of the song",
		      nm, (unsigned)master());
		/* (going backward the governor eases the velocity itself to a
		 * crawl; going forward the last sector is all runway and it is
		 * the transport's bound that holds the head on the last frame) */
		CHECK(!dir || slowest < ST_RS_ONE / 4u,
		      "%s: the tape was eased into it (slowest %u)", nm, (unsigned)slowest);
		CHECK(drops == 0u && shorts == 0u && SCR.ceil_q16 == ST_SCR_SUSTAIN_Q16,
		      "%s: THE END OF THE SONG WAS TAKEN FOR STORAGE FALLING SHORT: ceiling "
		      "lowered %u times to %u, %u short windows", nm, (unsigned)drops,
		      (unsigned)SCR.ceil_q16, (unsigned)shorts);
		cmd_blocks(CMD_REST, 10u);
		CHECK(SCR.ceil_dir == 0, "%s: and the hold is over", nm);
		check_invariants("the shuttle at the ends of the song");
	}
	/* ...and the rule itself: told the edge is the song's, the deepest caps
	 * there are leave no mark */
	ceil_arrive(&x, 1);
	for (i = 0; i < 400u; i++) {
		(void)ceil_blk(&x, 1, ST_SCR_CAP_FREE);
	}
	for (i = 0; i < 600u; i++) {
		st_scr_xport_edge(&x, true);
		(void)ceil_blk(&x, 1, (i % 7u == 6u) ? ST_SCR_CRAWL_Q16 : ST_SCR_CAP_FREE);
		if (x.ceil_dropped || x.win_short) {
			break;
		}
	}
	CHECK(i == 600u && x.shorts == 0u && x.ceil_q16 == ST_SCR_SUSTAIN_Q16,
	      "caps at the song's own edge were measured (block %u)", (unsigned)i);
	for (i = 0; i < 600u && x.ceil_q16 == ST_SCR_SUSTAIN_Q16; i++) {
		(void)ceil_blk(&x, 1, (i % 7u == 6u) ? ST_SCR_CRAWL_Q16 : ST_SCR_CAP_FREE);
	}
	CHECK(x.ceil_q16 < ST_SCR_SUSTAIN_Q16 && i < 200u, "the same caps, not at the song's edge, are storage "
	      "falling short: the say-so lasts one block and no longer (block %u)", (unsigned)i);

	/* ---- st81: WHAT ST80 DID ON THE DEVICE, REPRODUCED ---------------------
	 *
	 * "Forward shuttle works as intended for approximately 15 seconds after
	 * power-on. Forward shuttle then begins fluctuating in speed and
	 * eventually loses its fast-forward functionality. Subsequent forward
	 * shuttle attempts do not restore the intended behavior. Power cycling
	 * temporarily restores [it], but the problem returns. Backward shuttle
	 * works perfectly."
	 *
	 * Storage that DOES keep up with 1.5x, and every 2.5 s a hiccup it cannot
	 * hide: the streamer gets nothing for one, two or three blocks (5 to
	 * 16 ms -- this device's own measured worst read is 16.1 ms,
	 * ST_LAT_READ_WORST_US, and a 1.5x shuttle has 2.6 ms in hand). One
	 * forward hold of 24 s, then three more: forward, backward, forward.
	 *
	 * st80, on exactly this (measured with its own st_scratch.h; the two-
	 * block row): the hold's 2 s means run 1.46 1.49 1.33 1.21 1.10 1.00
	 * 1.00 1.00 0.97 0.94 0.94 0.94 -- under the song's own speed from the
	 * sixteenth second -- and every later hold, either way, runs at 0.94x.
	 * Forward that is no fast-forward at all. Backward it is still a tape
	 * going backward, and steady. ONE state, shared by both directions and
	 * kept until power-off, heard as one direction failing.
	 *
	 * What is required of a hold here is what the report asks for: it is as
	 * fast in its last two seconds as in its first, every later hold is as
	 * fast as the first, in both directions, and none of them comes down to
	 * the song's own speed.
	 */
	{
		static const uint32_t hole[] = { 1u, 2u, 3u };
		unsigned hsel;

		for (hsel = 0; hsel < sizeof(hole) / sizeof(hole[0]); hsel++) {
			static const struct {
				const char *nm;
				int back;
				uint32_t blocks;
			} holds[] = {
				{ "forward, 24 s", 0, 4500u }, { "forward again", 0, 1500u },
				{ "backward", 1, 1500u },      { "forward again", 0, 1500u },
				{ "backward again", 1, 1500u },
			};
			unsigned hd;
			uint32_t tick = 0u, first_bucket = 0u;

			machine(0, 6000u);
			ST.avail_us = 4300u;
			O.scr_stalled = 0u;
			for (hd = 0; hd < sizeof(holds) / sizeof(holds[0]); hd++) {
				const uint32_t go = holds[hd].back ? CMD_BACK : CMD_FWD;
				const uint32_t sh = holds[hd].back ? CMD_BAKS : CMD_FWDS;
				uint32_t drops = 0u, slowest_bucket = UINT32_MAX, last_bucket = 0u;
				uint32_t under_song = 0u, n = 0u, carried = 0u;
				uint64_t sum = 0u;
				const int64_t at0 = xq16();
				int64_t gained;

				for (i = 0; i < 150u + holds[hd].blocks; i++) {
					ST.avail_us = (++tick % 470u < hole[hsel]) ? 0u : 4300u;
					cmd_blocks(i < 150u ? go : sh, 1u);
					if (i < 150u) {
						continue;
					}
					if (i == 150u && SCR.ceil_q16 != ST_SCR_SUSTAIN_Q16) {
						carried++;
					}
					drops += SCR.ceil_dropped ? 1u : 0u;
					sum += vabs(&SCR);
					n++;
					if ((i - 150u) % 375u == 374u) {              /* a 2 s bucket */
						const uint32_t mean = (uint32_t)(sum / n);

						if (hd == 0u && first_bucket == 0u && i >= 150u + 749u) {
							first_bucket = mean;      /* the first settled one */
						}
						if (i >= 150u + 749u && mean < slowest_bucket) {
							slowest_bucket = mean;
						}
						under_song += (mean <= ST_RS_ONE) ? 1u : 0u;
						last_bucket = mean;
						sum = 0u;
						n = 0u;
					}
				}
				/* what the hold was FOR: tape gained on the song (forward)
				 * or taken back (backward), against simply playing */
				gained = (xq16() - at0) / 65536 -
					 (int64_t)(150u + holds[hd].blocks) * BLK_FRAMES;
				printf("    a %u-block hiccup every 2.5 s, %s: slowest 2 s mean "
				       "%u.%03ux, last %u.%03ux, ceiling %u.%03ux (lowered %u times); "
				       "%+lld s of tape against playing\n", (unsigned)hole[hsel],
				       holds[hd].nm, X1000(slowest_bucket), X1000(last_bucket),
				       X1000(SCR.ceil_q16), (unsigned)drops, (long long)(gained / 48000));
				CHECK(carried == 0u, "%u-block hiccups, %s: THE HOLD STARTED UNDER A "
				      "CEILING AN EARLIER ONE LEFT", (unsigned)hole[hsel], holds[hd].nm);
				CHECK(drops == 0u && SCR.ceil_q16 == ST_SCR_SUSTAIN_Q16,
				      "%u-block hiccups, %s: A HICCUP LOWERED THE CEILING (%u times, to "
				      "%u.%03ux) -- st80's ratchet", (unsigned)hole[hsel], holds[hd].nm,
				      (unsigned)drops, X1000(SCR.ceil_q16));
				CHECK(under_song == 0u,
				      "%u-block hiccups, %s: %u TWO-SECOND STRETCHES AT OR UNDER THE "
				      "SONG'S OWN SPEED: the fast-forward was lost", (unsigned)hole[hsel],
				      holds[hd].nm, (unsigned)under_song);
				/* NO DEGRADATION: within a hold, and from hold to hold */
				CHECK(first_bucket != 0u &&
				      /* (a 16 ms hole every 2.5 s is itself 2% of the tape) */
				      slowest_bucket + (first_bucket >> 5) >= first_bucket &&
				      last_bucket + (first_bucket >> 5) >= first_bucket,
				      "%u-block hiccups, %s: IT SLOWED AS IT WENT ON -- %u.%03ux at "
				      "first, %u.%03ux at its slowest, %u.%03ux at the end",
				      (unsigned)hole[hsel], holds[hd].nm, X1000(first_bucket),
				      X1000(slowest_bucket), X1000(last_bucket));
				CHECK(holds[hd].back
					? gained < -(int64_t)holds[hd].blocks * BLK_FRAMES * 2
					: gained > (int64_t)holds[hd].blocks * BLK_FRAMES * 2 / 5,
				      "%u-block hiccups, %s: %lld frames against playing: not a "
				      "shuttle", (unsigned)hole[hsel], holds[hd].nm, (long long)gained);
				cmd_blocks(CMD_REST, 30u);
				cmd_blocks(0u, 170u);
			}
			CHECK(O.scr_stalled == 0u, "%u-block hiccups: %u blocks stalled",
			      (unsigned)hole[hsel], (unsigned)O.scr_stalled);
			check_invariants("the shuttle through hiccups");
		}
	}

	/* ---- st81: ONE DIRECTION'S TROUBLE IS ITS OWN, AND GOES WHEN IT GOES ----
	 *
	 * Storage that is NOT the same both ways -- which the model above never
	 * was, and a device may be. The streamer short of 1.5x while the tape
	 * goes one way and not the other: the short direction settles under its
	 * supply, in that hold; the other runs at the limit as if nothing had
	 * happened; and when the shortage is gone, so is the slowing. st80 took
	 * the slower direction's ceiling for both, for good.
	 */
	for (dir = 0; dir < 2u; dir++) {
		const char *const nm = dir ? "backward short, forward not"
					   : "forward short, backward not";
		const uint32_t slow_go = dir ? CMD_BACK : CMD_FWD, slow_sh = dir ? CMD_BAKS : CMD_FWDS;
		const uint32_t fast_go = dir ? CMD_FWD : CMD_BACK, fast_sh = dir ? CMD_FWDS : CMD_BAKS;
		uint32_t round, slow_ceil = 0u;

		machine(0, 40000u);
		for (round = 0; round < 3u; round++) {
			steady_t t;
			uint32_t drops = 0u;

			/* the short direction */
			ST.avail_us = 3200u;
			cmd_blocks(slow_go, 150u);
			steady_reset(&t, ST_RS_ONE / 100u);
			for (i = 0; i < 1125u; i++) {
				cmd_blocks(slow_sh, 1u);
				if (i >= 563u) {
					steady_feed(&t, vabs(&SCR));
				}
			}
			if (round == 0u) {
				slow_ceil = SCR.ceil_q16;
			}
			CHECK(SCR.ceil_q16 < ST_SCR_SUSTAIN_Q16 && SCR.ceil_q16 > ST_RS_ONE &&
			      t.swings == 0u && SCR.ceil_q16 + (slow_ceil >> 5) >= slow_ceil,
			      "%s, round %u: the short direction settled at %u.%03ux (first round "
			      "%u.%03ux), %u swings", nm, round + 1u, X1000(SCR.ceil_q16),
			      X1000(slow_ceil), (unsigned)t.swings);
			cmd_blocks(CMD_REST, 30u);
			/* the other one */
			ST.avail_us = 4300u;
			cmd_blocks(fast_go, 150u);
			steady_reset(&t, ST_RS_ONE / 100u);
			for (i = 0; i < 1125u; i++) {
				cmd_blocks(fast_sh, 1u);
				drops += SCR.ceil_dropped ? 1u : 0u;
				if (i >= 188u) {
					steady_feed(&t, vabs(&SCR));
				}
			}
			CHECK(drops == 0u && SCR.ceil_q16 == ST_SCR_SUSTAIN_Q16 &&
			      t.vmin >= ST_SCR_SUSTAIN_Q16 * 97u / 100u,
			      "%s, round %u: THE OTHER DIRECTION PAID FOR IT: ceiling %u.%03ux, "
			      "slowest %u.%03ux", nm, round + 1u, X1000(SCR.ceil_q16), X1000(t.vmin));
			cmd_blocks(CMD_REST, 30u);
		}
		/* and the shortage gone */
		{
			steady_t t;

			ST.avail_us = 4300u;
			cmd_blocks(slow_go, 150u);
			steady_reset(&t, ST_RS_ONE / 100u);
			for (i = 0; i < 1125u; i++) {
				cmd_blocks(slow_sh, 1u);
				if (i >= 188u) {
					steady_feed(&t, vabs(&SCR));
				}
			}
			printf("    %s: settled at %u.%03ux while it was short; with the shortage "
			       "gone, %u.%03ux .. %u.%03ux\n", nm, X1000(slow_ceil), X1000(t.vmin),
			       X1000(t.vmax));
			CHECK(SCR.ceil_q16 == ST_SCR_SUSTAIN_Q16 &&
			      t.vmin >= ST_SCR_SUSTAIN_Q16 * 97u / 100u,
			      "%s: THE SHORTAGE HAS GONE AND THE SHUTTLE IS STILL SLOWED: ceiling "
			      "%u.%03ux, slowest %u.%03ux", nm, X1000(SCR.ceil_q16), X1000(t.vmin));
		}
		check_invariants("the shuttle on storage that differs by direction");
	}

	/* ---- st81: THE STREAMER'S IDLE SLEEP ------------------------------------
	 *
	 * Until st81 a request posted while the streamer slept waited out the
	 * sleep, up to 2 ms (main.c, g_stem_stream_wake). The model had no such
	 * sleep; ST.poll_us gives it one. Where the streamer has time to spare
	 * the sleep is invisible. Where it has just enough, the sleep is what
	 * decides -- and it does not make the shuttle slower, it makes it
	 * IRREGULAR: thrown to half speed at random, by where in the sleep each
	 * request fell. With the streamer woken by the request, that band is
	 * steady.
	 */
	{
		static const uint32_t avail[] = { 4300u, 3750u, 3700u };
		unsigned a, poll;

		for (a = 0; a < sizeof(avail) / sizeof(avail[0]); a++) {
			uint32_t thrown[2] = { 0u, 0u }, slowest[2] = { UINT32_MAX, UINT32_MAX };

			for (poll = 0; poll < 2u; poll++) {
				uint32_t prev;

				machine(0, 6000u);
				ST.poll_us = poll ? 2000u : 0u;
				ST.avail_us = avail[a];
				cmd_blocks(CMD_FWD, 150u);
				cmd_blocks(CMD_FWDS, 188u);
				prev = vabs(&SCR);
				for (i = 0; i < 3000u; i++) {
					/* no ceiling in this one: the request is st73's,
					 * so what is seen is the supply and nothing else */
					SCR.ceil_q16 = ST_SCR_SUSTAIN_Q16;
					SCR.short_run = 0u;
					cmd_blocks(CMD_FWDS, 1u);
					if (vabs(&SCR) + ST_RS_ONE / 8u < prev) {
						thrown[poll]++;
					}
					if (vabs(&SCR) < slowest[poll]) {
						slowest[poll] = vabs(&SCR);
					}
					prev = vabs(&SCR);
				}
				check_invariants("the shuttle and the streamer's sleep");
			}
			printf("    streamer %u us, 16 s at 1.5x: woken by the request, thrown an "
			       "eighth down %u times (slowest %u.%03ux); sleeping 2 ms when idle, "
			       "%u times (slowest %u.%03ux)\n", (unsigned)avail[a], (unsigned)thrown[0],
			       X1000(slowest[0]), (unsigned)thrown[1], X1000(slowest[1]));
			CHECK(thrown[0] == 0u && slowest[0] >= ST_SCR_SUSTAIN_Q16 * 97u / 100u,
			      "streamer %u us, woken by the request: thrown %u times, slowest "
			      "%u.%03ux", (unsigned)avail[a], (unsigned)thrown[0], X1000(slowest[0]));
			if (avail[a] >= 4300u) {
				CHECK(thrown[1] == 0u, "streamer %u us has time to spare and the "
				      "sleep still cost %u throws", (unsigned)avail[a], (unsigned)thrown[1]);
			} else {
				/* the model's record of what the sleep costs when there
				 * is nothing to spare: if this ever reads 0 the model has
				 * stopped modelling it */
				CHECK(thrown[1] >= 50u && slowest[1] < ST_RS_ONE,
				      "streamer %u us, sleeping 2 ms when idle: only %u throws "
				      "(slowest %u.%03ux) -- the sleep is no longer modelled",
				      (unsigned)avail[a], (unsigned)thrown[1], X1000(slowest[1]));
			}
		}
	}
}

/* ====================================================================== */
/* B. ONE AUTHORITATIVE POSITION                                           */
/* ====================================================================== */

static uint32_t g_retraced;

static void case_retrace(void)
{
	static const int halves[] = { 0, -3, -12, 5 };
	unsigned h, n;

	CASE("a stroke back then the same stroke forward: the tape is where it started "
	     "and where the velocities put it; at rest it does not creep");
	for (h = 0; h < 4u; h++) {
		const int half = halves[h];

		for (n = 6u; n <= 126u; n += 40u) {
			int64_t x0, x1;
			uint32_t r0;
			uint32_t f0;
			int64_t t0, back_d;

			machine(half, 900u);
			instant_storage();             /* a stalled block moves nothing: this
							* case is about the blocks that move */
			cmd_blocks(CMD_REST, 6u);       /* a hand on the tape, standing */
			x0 = xq16();
			O.scr_stalled = 0u;
			O.scr_governed = 0u;
			O.fast_runs = 0u;
			t0 = O.travel_q16;
			r0 = D.runs;
			/* a stroke back, a rest, the same stroke forward, a rest */
			cmd_blocks(CMD_BACK, n);
			cmd_blocks(CMD_REST, 4u);
			back_d = xq16() - x0;
			CHECK(back_d < 0, "half %+d n=%u: backward did not go backward", half, n);
			/* st73: THE FORWARD DEFECT, as a position. Forward for the
			 * same press must move the tape the same distance the
			 * other way -- not "at the song's speed". */
			cmd_blocks(CMD_FWD, n);
			cmd_blocks(CMD_REST, 4u);
			x1 = xq16();
			f0 = O.fast_runs;
			CHECK(x1 > x0 + back_d, "half %+d n=%u: forward did not go forward", half,
			      n);
			/* THE TAPE IS WHERE THE VELOCITIES PUT IT. Above 1x the
			 * resampler's forced frame at a sector join may leave the
			 * cursor one whole frame short (st_rs_cursor.h, both
			 * directions, since st57): one per fast run at most, and
			 * always SHORT -- the tape never gets ahead of the hand. */
			{
				const int64_t err = (x1 - x0) - (O.travel_q16 - t0);

				CHECK(err <= ((int64_t)f0 << 16) && -err <= ((int64_t)f0 << 16),
				      "half %+d n=%u: the tape is %lld Q16 from where the "
				      "velocities put it (%u runs above 1x)", half, n,
				      (long long)err, (unsigned)f0);
			}
			/* and a stroke back then the same stroke forward retraces,
			 * whenever storage lowered neither */
			if (O.scr_governed == 0u) {
				CHECK(x1 - x0 <= ((int64_t)f0 << 16) && x0 - x1 <= ((int64_t)f0 << 16),
				      "half %+d n=%u: back and forth landed %lld frames from "
				      "where it began (%u runs above 1x)", half, n,
				      (long long)((x1 - x0) >> 16), (unsigned)f0);
			}
			CHECK(D.runs > r0 && O.scr_stalled == 0u,
			      "half %+d n=%u: nothing was rendered, or %u blocks stalled", half,
			      n, (unsigned)O.scr_stalled);
			check_invariants("retrace");
		}
	}

	/* AND EXACTLY, where nothing but the hand sets the speed: a press of one
	 * block is a throw at nominal speed and a brake -- under 1x throughout,
	 * so not even the forced frame applies -- from a place with tape in
	 * memory both ways. Back, then forward: the same frame and the same
	 * fraction. */
	for (h = 0; h < 4u; h++) {
		uint32_t t;

		for (t = 0; t < 6u; t++) {
			int64_t x0;
			uint32_t gov0;

			machine(halves[h], 900u + t * 7u);
			instant_storage();
			cmd_blocks(CMD_REST, 8u);
			x0 = xq16();
			gov0 = O.scr_governed;
			cmd_blocks(CMD_BACK, 1u);
			cmd_blocks(CMD_REST, 4u);
			CHECK(xq16() == x0 - ((int64_t)BLK_FRAMES << 16) || O.scr_governed != gov0,
			      "half %+d: a one-block press back moved %lld Q16, want one "
			      "block at nominal speed", halves[h], (long long)(xq16() - x0));
			cmd_blocks(CMD_FWD, 1u);
			cmd_blocks(CMD_REST, 4u);
			if (O.scr_governed == gov0) {
				g_retraced++;
				CHECK(xq16() == x0, "half %+d: back and forth landed %lld Q16 "
				      "from where it began", halves[h], (long long)(xq16() - x0));
			}
		}
	}
	CHECK(g_retraced >= 12u, "only %u of 24 exact retraces ran free of the governor",
	      (unsigned)g_retraced);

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
	     "commanded, and four stems are one");
	for (h = 0; h < 2u; h++) {
		int64_t x0;
		uint32_t i, turns0;

		machine(halves[h], 4000u);
		cmd_blocks(CMD_FWD, 4u);
		x0 = xq16();
		O.travel_q16 = 0;
		O.fast_runs = 0u;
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
		{
			/* see case_retrace: one frame SHORT per run above 1x at
			 * most, and a thousand strokes each way cancel most */
			const int64_t err = xq16() - x0 - O.travel_q16;

			CHECK(err <= ((int64_t)O.fast_runs << 16) &&
			      -err <= ((int64_t)O.fast_runs << 16),
			      "half %+d: the tape is %lld Q16 from the start but %lld was "
			      "commanded -- %lld apart over %u turns, %u runs above 1x",
			      halves[h], (long long)(xq16() - x0), (long long)O.travel_q16,
			      (long long)err, (unsigned)(D.turns - turns0),
			      (unsigned)O.fast_runs);
			CHECK(err < (64 << 16) && -err < (64 << 16),
			      "half %+d: a thousand turns drifted %lld frames", halves[h],
			      (long long)(err >> 16));
		}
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
	printf("    12 s held at the drag: forward %u reads (%u stalled blocks), backward %u reads "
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

	/* scrub, backward, at the sustained limit: twice the drag, twice the
	 * reads, and nothing stalls */
	machine(0, 32000u);
	cmd_blocks(CMD_BACK, 140u);
	ST.reads = 0u;
	O.scr_stalled = 0u;
	cmd_blocks(CMD_BAKS, 2250u);
	CHECK((uint64_t)ST.reads * ST_SCR_DRAG_Q16 <=
	      (uint64_t)reads_back * ST_SCR_SUSTAIN_Q16 * 21u / 20u + 2u * NS * ST_SCR_DRAG_Q16,
	      "backward at the sustained limit took %u reads; at the drag it took %u",
	      (unsigned)ST.reads, (unsigned)reads_back);
	CHECK((uint32_t)(-SCR.v_q16) <= ST_SCR_SUSTAIN_Q16 &&
	      (uint32_t)(-SCR.v_q16) >= ST_SCR_SUSTAIN_Q16 * 9u / 10u,
	      "backward scrub is %d, want -%u", (int)SCR.v_q16, (unsigned)ST_SCR_SUSTAIN_Q16);
	printf("    12 s backward at the sustained limit (%u): %u reads, %u stalled blocks\n",
	       (unsigned)ST_SCR_SUSTAIN_Q16, (unsigned)ST.reads, (unsigned)O.scr_stalled);
	CHECK(O.scr_stalled == 0u, "backward scrub stalled %u of 2250 blocks",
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

/* st74, kept in st76: the scrub through a whole loop. */
static uint8_t beat_of(uint32_t frame)
{
	const st_beat_timing_t tm = { 0u, FPB };
	st_beat_pulse_t bp;

	st_beat_pulse(&tm, frame, &bp);
	return bp.valid ? bp.beat_index : 0xFFu;
}

static void case_loop_traversal(void)
{
	unsigned li, d;
	uint32_t loop_gov[ST_LOOP_LEN_COUNT] = { 0u }, loop_laps[ST_LOOP_LEN_COUNT] = { 0u };
	uint32_t loop_gov_d[ST_LOOP_LEN_COUNT][2] = { { 0u } };

	CASE("the whole loop under the hand (st74; st76): a held direction crosses every "
	     "beat of the window in order, lap after lap, both ways, at every loop length");

	for (li = 0; li < ST_LOOP_LEN_COUNT; li++) {
		for (d = 0; d < 2u; d++) {
			const bool fwd = (d == 0u);
			uint32_t lo, hi, i, laps, out = 0u, st0, gov0, bad_order = 0u;
			uint32_t in_window = 0u, seen = 0u, big_steps = 0u;
			uint8_t  prev_beat = 0xFFu;
			uint32_t prev_pos;
			char what[96];

			machine(0, 3000u);
			(void)latch_loop_from_buttons();
			while (C.loop_active && R.ctl.loop.length_index > li) {
				R.fn = true;
				run_ms(40u);
				R.ain1 = A_VDOWN;
				run_ms(120u);
				R.ain1 = A_IDLE;
				run_ms(160u);
				R.fn = false;
				run_ms(60u);
			}
			snprintf(what, sizeof(what), "%u/%u-beat loop, %s",
				 (unsigned)st_loop_lengths[li].num,
				 (unsigned)st_loop_lengths[li].den, fwd ? "forward" : "backward");
			CHECK(C.loop_active && R.ctl.loop.length_index == li,
			      "%s: setup -- loop %d, length index %u", what, (int)C.loop_active,
			      (unsigned)R.ctl.loop.length_index);
			lo = C.lp_lo;
			hi = C.lp_hi;
			run_ms(1200u);

			/* every beat the window contains */
			for (i = lo; i < hi; i += 64u) {
				in_window |= 1u << beat_of(i);
			}

			R.fn = true;
			run_ms(60u);
			R.ain1 = fwd ? A_RUP : A_RDOWN;
			laps = fwd ? (D.wraps + D.backstops) : D.back_wraps;
			st0 = O.scr_stalled;
			gov0 = O.scr_governed;
			prev_pos = master();
			for (i = 0; i < 1500u; i++) {          /* eight seconds */
				uint32_t pos;
				uint8_t b;

				run_block();
				pos = master();
				if (pos < lo || pos >= hi) {
					out++;
					continue;
				}
				b = beat_of(pos);
				seen |= 1u << b;
				if (prev_beat != 0xFFu && b != prev_beat) {
					/* the chase moves ONE LED at a time, the way the
					 * tape is going -- except across the wrap, where
					 * it goes to the window's other end */
					const uint8_t want = (uint8_t)((prev_beat + (fwd ? 1u : 3u)) & 3u);
					const bool wrapped = fwd ? (pos < prev_pos) : (pos > prev_pos);

					if (b != want && !wrapped) {
						bad_order++;
					}
				}
				/* and the tape itself moves by at most a block of the
				 * scrub's speed: it is carried, never placed */
				{
					const uint32_t dlt = (pos > prev_pos) ? (pos - prev_pos)
									       : (prev_pos - pos);
					/* (st75: a flick's fastest block is 2x) */
					const uint32_t most =
						(uint32_t)(((uint64_t)BLK_FRAMES * ST_RS_RATE_MAX) >> 16) + 3u;

					if (dlt > most && dlt + most < (hi - lo)) {
						big_steps++;
					}
				}
				prev_beat = b;
				prev_pos = pos;
			}
			laps = (fwd ? (D.wraps + D.backstops) : D.back_wraps) - laps;
			CHECK(out == 0u, "%s: outside the window on %u blocks", what, (unsigned)out);
			CHECK(seen == in_window, "%s: the hand reached beats 0x%x of the window's "
			      "0x%x", what, (unsigned)seen, (unsigned)in_window);
			if (li == ST_LOOP_LEN_COUNT - 1u) {
				CHECK(in_window == 0xFu, "%s: a one-bar loop holds beats 0x%x, not "
				      "all four", what, (unsigned)in_window);
			}
			CHECK(bad_order == 0u, "%s: the beat under the head changed out of order "
			      "%u times", what, (unsigned)bad_order);
			CHECK(big_steps == 0u, "%s: the tape was placed, not carried, on %u blocks",
			      what, (unsigned)big_steps);
			/* eight seconds at 1.25x and then 1.5x is ~560,000 frames:
			 * five laps of the longest loop and far more of the others */
			CHECK(laps >= 5u, "%s: %u laps in eight seconds", what, (unsigned)laps);
			CHECK(O.scr_stalled - st0 <= laps + 4u, "%s: %u blocks stalled over %u laps",
			      what, (unsigned)(O.scr_stalled - st0), (unsigned)laps);
			loop_gov[li] += O.scr_governed - gov0;
			loop_gov_d[li][fwd ? 0 : 1] += O.scr_governed - gov0;
			loop_laps[li] += laps;
			CHECK(C.lp_lo == lo && C.lp_hi == hi && R.loop_exits == 0,
			      "%s: the window moved or was released", what);

			/* release: ordinary looping from wherever the hand left it */
			R.fn = false;
			R.ain1 = A_IDLE;
			run_ms(60u);
			CHECK(master() >= lo && master() < hi, "%s: released outside the window",
			      what);
			O.laps = 0u;
			O.laps_exact = 0u;
			O.lap_valid = false;
			run_ms(9000u);
			CHECK(!SCR.active && C.loop_active && O.laps >= 2u &&
			      O.laps_exact == O.laps,
			      "%s: after release %u of %u laps were exactly one loop long", what,
			      (unsigned)O.laps_exact, (unsigned)O.laps);
			check_invariants(what);
		}
	}

	for (li = 0; li < ST_LOOP_LEN_COUNT; li++) {
		printf("    %u/%u-beat loop, 8 s each way: %u laps, the governor lowered %u of "
		       "3000 blocks (%u forward, %u backward)\n", (unsigned)st_loop_lengths[li].num,
		       (unsigned)st_loop_lengths[li].den, (unsigned)loop_laps[li],
		       (unsigned)loop_gov[li], (unsigned)loop_gov_d[li][0],
		       (unsigned)loop_gov_d[li][1]);
		/* st76: NO PER-LAP GOVERNOR BOUND. st74 bounded the governed
		 * blocks by two a lap; st73's scrub -- restored here -- is fed
		 * by the directional three-sector batch, and the storage model
		 * governs it all along the tape, loop or none (the four-beat
		 * loop: about one block in five, both ways). That is st73's
		 * feeding, which was accepted on the device, and not a wrap
		 * cost. What this case holds is the traversal itself. */
	}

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
/* Drive the velocity alone: `n` blocks of `cmd`, nothing limiting it. */
static void env_run(st_scr_xport_t *x, uint32_t cmd, uint32_t n, uint32_t normal)
{
	uint32_t i;

	for (i = 0; i < n; i++) {
		(void)st_scr_xport_block(x, cmd, normal, ST_SCR_CAP_FREE);
	}
}
static uint32_t with_seq(uint32_t cmd, uint32_t seq)
{
	return (cmd & 0xFFu) | ((seq & 0xFFu) << ST_SCR_CMD_SEQ_SHIFT);
}

static void case_envelope(void)
{
	st_scr_xport_t x, y;
	uint32_t i, vmax = 0u, normal = ST_RS_ONE, bad = 0u;
	int32_t prev;
	static const uint32_t cmds[] = { CMD_BACK, CMD_FWD, CMD_REST, CMD_BAKS, CMD_FWDS, 0u };

	CASE("the envelope (st73): a press is a stroke -- thrown to the peak, falling to "
	     "the drag -- the same both ways; rest is exactly zero; the scrub is a "
	     "gentle climb to the sustained limit; nothing exceeds the peak and the "
	     "velocity never steps by more than the slew");

	st_scr_xport_reset(&x);
	CHECK(!st_scr_xport_block(&x, 0u, ST_RS_ONE, ST_SCR_CAP_FREE) && !x.active,
	      "no command, no hand");

	/* ---- st72's forward defect, at its root: forward under the hand must
	 * not be the speed the song was already playing at. */
	{
		static const int halves[] = { -12, -7, 0, 3, 5 };
		uint32_t h;

		for (h = 0; h < 5u; h++) {
			const uint32_t nrm = rate_for_half(halves[h]);
			uint32_t same = 0u;

			st_scr_xport_reset(&x);
			for (i = 0; i < 400u; i++) {
				(void)st_scr_xport_block(&x, CMD_FWD, nrm, ST_SCR_CAP_FREE);
				if (x.v_q16 == (int32_t)nrm) {
					same++;
				}
				if (i == 0u) {
					CHECK(x.v_q16 > (int32_t)nrm && x.struck,
					      "pitch %+d: the first block of a forward press is %d, "
					      "the song was at %u -- no faster",
					      halves[h], (int)x.v_q16, (unsigned)nrm);
				}
			}
			CHECK(same == 0u, "pitch %+d: forward under the hand ran at the song's "
			      "own speed on %u of 400 blocks", halves[h], (unsigned)same);
			CHECK(x.v_q16 > 0 && (uint32_t)x.v_q16 < ST_SCR_DRAG_Q16 + 16u &&
			      (uint32_t)x.v_q16 >= ST_SCR_DRAG_Q16,
			      "pitch %+d: a held forward press settles at the drag (%d, want %u)",
			      halves[h], (int)x.v_q16, (unsigned)ST_SCR_DRAG_Q16);
		}
	}

	/* ---- the stroke's shape, from rest */
	st_scr_xport_reset(&x);
	env_run(&x, CMD_REST, 4u, ST_RS_ONE);
	CHECK(x.active && x.v_q16 == 0, "at rest the velocity is exactly 0 (%d)", (int)x.v_q16);
	(void)st_scr_xport_block(&x, CMD_FWD, ST_RS_ONE, ST_SCR_CAP_FREE);
	CHECK(x.struck && x.v_q16 == (int32_t)ST_SCR_SLEW_Q16,
	      "the first block of a stroke from rest is one slew (%d)", (int)x.v_q16);
	(void)st_scr_xport_block(&x, CMD_FWD, ST_RS_ONE, ST_SCR_CAP_FREE);
	CHECK(!x.struck && (uint32_t)x.v_q16 > ST_SCR_SUSTAIN_Q16 &&
	      (uint32_t)x.v_q16 <= ST_SCR_PEAK_Q16,
	      "two blocks into a stroke the tape is above the sustained limit (%d)",
	      (int)x.v_q16);
	prev = x.v_q16;
	for (i = 0; i < 60u; i++) {
		(void)st_scr_xport_block(&x, CMD_FWD, ST_RS_ONE, ST_SCR_CAP_FREE);
		if (x.v_q16 > prev || (uint32_t)x.v_q16 < ST_SCR_DRAG_Q16) {
			bad++;
		}
		prev = x.v_q16;
		if (i == 4u) {
			CHECK((uint32_t)x.v_q16 < (ST_SCR_PEAK_Q16 + ST_SCR_DRAG_Q16) / 2u + 4096u,
			      "37 ms into a held stroke it has given up about half its "
			      "excess (%d)", (int)x.v_q16);
		}
	}
	CHECK(bad == 0u, "a held stroke only ever slows, and never below the drag "
	      "(%u bad blocks)", (unsigned)bad);
	CHECK((uint32_t)x.v_q16 - ST_SCR_DRAG_Q16 < 64u,
	      "330 ms held: at the drag (%d, want %u)", (int)x.v_q16,
	      (unsigned)ST_SCR_DRAG_Q16);

	/* ---- forward and backward are the same code with the sign changed */
	st_scr_xport_reset(&x);
	st_scr_xport_reset(&y);
	env_run(&x, CMD_REST, 3u, ST_RS_ONE);
	env_run(&y, CMD_REST, 3u, ST_RS_ONE);
	g_seed = 5u;
	bad = 0u;
	for (i = 0; i < 20000u; i++) {
		const uint32_t r = rnd();
		const uint32_t c = cmds[r % 5u];
		const uint32_t m = (c & ST_SCR_CMD_FWD) ? ((c & ~ST_SCR_CMD_FWD) | ST_SCR_CMD_BACK)
				 : (c & ST_SCR_CMD_BACK) ? ((c & ~ST_SCR_CMD_BACK) | ST_SCR_CMD_FWD)
				 : c;
		const uint32_t seq = r >> 12;
		const uint32_t cap = ((r >> 3) & 3u) ? ST_SCR_CAP_FREE : (r >> 5) % 200000u;

		(void)st_scr_xport_block(&x, with_seq(c, seq), ST_RS_ONE, cap);
		(void)st_scr_xport_block(&y, with_seq(m, seq), ST_RS_ONE, cap);
		if (x.v_q16 != -y.v_q16 || x.target_q16 != -y.target_q16 ||
		    x.struck != y.struck || x.governed != y.governed) {
			bad++;
		}
	}
	CHECK(bad == 0u, "the mirrored command gave a different speed on %u of 20000 "
	      "blocks", (unsigned)bad);

	/* ---- a new stroke: another direction, or the same one pressed again */
	st_scr_xport_reset(&x);
	env_run(&x, with_seq(CMD_FWD, 1u), 40u, ST_RS_ONE);
	(void)st_scr_xport_block(&x, with_seq(CMD_FWD, 1u), ST_RS_ONE, ST_SCR_CAP_FREE);
	CHECK(!x.struck, "holding a direction is one stroke, not one a block");
	(void)st_scr_xport_block(&x, with_seq(CMD_FWD, 2u), ST_RS_ONE, ST_SCR_CAP_FREE);
	CHECK(x.struck && x.target_q16 == (int32_t)ST_SCR_PEAK_Q16,
	      "the same direction pressed again is a new stroke, at the peak (%d)",
	      (int)x.target_q16);
	(void)st_scr_xport_block(&x, with_seq(CMD_BACK, 3u), ST_RS_ONE, ST_SCR_CAP_FREE);
	CHECK(x.struck && x.target_q16 == -(int32_t)ST_SCR_PEAK_Q16,
	      "the other direction is a new stroke, at the peak the other way (%d)",
	      (int)x.target_q16);

	/* ---- a short press is the top of the curve; a longer one goes further */
	{
		static const uint32_t press[] = { 4u, 8u, 28u, 75u };
		int64_t dist[4];
		uint32_t pk[4], q;

		for (q = 0; q < 4u; q++) {
			uint32_t b;

			st_scr_xport_reset(&x);
			env_run(&x, CMD_REST, 3u, ST_RS_ONE);
			dist[q] = 0;
			pk[q] = 0u;
			for (b = 0; b < press[q] + 4u; b++) {
				(void)st_scr_xport_block(&x, (b < press[q]) ? CMD_BACK : CMD_REST,
							 ST_RS_ONE, ST_SCR_CAP_FREE);
				dist[q] += (int64_t)x.v_q16 * BLK_FRAMES;
				if ((uint32_t)(-x.v_q16) > pk[q]) {
					pk[q] = (uint32_t)(-x.v_q16);
				}
			}
			CHECK(x.v_q16 == 0, "a %u-block press: at rest four blocks after it "
			      "(%d)", (unsigned)press[q], (int)x.v_q16);
		}
		CHECK(pk[0] > ST_SCR_SUSTAIN_Q16,
		      "a 21 ms press reaches %u -- above the sustained limit %u",
		      (unsigned)pk[0], (unsigned)ST_SCR_SUSTAIN_Q16);
		CHECK(-dist[0] < -dist[1] && -dist[1] < -dist[2] && -dist[2] < -dist[3],
		      "longer presses move through more tape: %lld < %lld < %lld < %lld frames",
		      (long long)(-dist[0] >> 16), (long long)(-dist[1] >> 16),
		      (long long)(-dist[2] >> 16), (long long)(-dist[3] >> 16));
		/* and it is not uniform: the average speed of a short press is well
		 * above that of a long one */
		CHECK((-dist[0] / (int64_t)(press[0] + 1u)) > (-dist[3] / (int64_t)(press[3] + 1u)) * 5 / 4,
		      "a short press averages faster than a long one (%lld vs %lld Q16 "
		      "frames a block)", (long long)(-dist[0] / (int64_t)(press[0] + 1u)),
		      (long long)(-dist[3] / (int64_t)(press[3] + 1u)));
	}

	/* ---- bounded, and never a step */
	st_scr_xport_reset(&x);
	g_seed = 77u;
	prev = (int32_t)ST_RS_ONE;
	for (i = 0; i < 20000u; i++) {
		const uint32_t r = rnd();
		const uint32_t cmd = with_seq(cmds[r % 6u], r >> 16);
		const uint32_t cap = ((r >> 3) & 3u) ? ST_SCR_CAP_FREE : (r >> 5) % 200000u;
		bool on;

		/* the pitch cannot change under the hand: the rocker is the
		 * tape's, and FUNCTION + PLAY is not serviced */
		if (!x.active) {
			normal = rate_for_half((int)((r >> 4) % 18u) - 12);
			prev = (int32_t)normal;
		}
		on = st_scr_xport_block(&x, cmd, normal, cap);
		const int32_t v = on ? x.v_q16 : (int32_t)normal;
		const uint32_t mag = (uint32_t)(v < 0 ? -v : v);
		int32_t d = v - prev;

		if (mag > vmax) {
			vmax = mag;
		}
		if (d < 0) {
			d = -d;
		}
		if (on && (uint32_t)d > ST_SCR_SLEW_Q16) {
			CHECK(false, "block %u: the velocity stepped by %d", (unsigned)i, (int)d);
			break;
		}
		if (on && st_scr_cmd_dir(cmd) != 0) {
			const uint32_t lim = (cap < ST_SCR_CRAWL_Q16) ? ST_SCR_CRAWL_Q16 : cap;
			const uint32_t tm = (uint32_t)(x.target_q16 < 0 ? -x.target_q16
									 : x.target_q16);

			if (tm > lim || tm > ST_SCR_PEAK_Q16) {
				CHECK(false, "block %u: the target %u is over the cap %u",
				      (unsigned)i, (unsigned)tm, (unsigned)lim);
				break;
			}
		}
		prev = v;
	}
	CHECK(vmax <= ST_SCR_PEAK_Q16 && vmax <= ST_RS_RATE_MAX,
	      "the largest velocity was %u, the peak is %u", (unsigned)vmax,
	      (unsigned)ST_SCR_PEAK_Q16);
	CHECK(vmax == ST_SCR_PEAK_Q16, "and the peak was reached (%u)", (unsigned)vmax);

	/* ---- the governor lowers a stroke; it does not postpone it */
	st_scr_xport_reset(&x);
	env_run(&x, CMD_REST, 3u, ST_RS_ONE);
	for (i = 0; i < 12u; i++) {
		(void)st_scr_xport_block(&x, CMD_FWD, ST_RS_ONE, ST_RS_ONE / 2u);
		CHECK(x.governed && x.v_q16 <= (int32_t)(ST_RS_ONE / 2u),
		      "block %u under a cap of 0.5: governed=%d v=%d", (unsigned)i,
		      (int)x.governed, (int)x.v_q16);
	}
	(void)st_scr_xport_block(&x, CMD_FWD, ST_RS_ONE, ST_SCR_CAP_FREE);
	CHECK(!x.governed && !x.struck && (uint32_t)x.target_q16 < ST_SCR_SUSTAIN_Q16,
	      "the cap lifted 64 ms into the stroke: it resumes where the stroke has "
	      "fallen to (%d), not at the peak", (int)x.target_q16);
	st_scr_xport_reset(&x);
	env_run(&x, CMD_REST, 3u, ST_RS_ONE);
	(void)st_scr_xport_block(&x, CMD_FWD, ST_RS_ONE, 0u);
	CHECK(x.v_q16 == (int32_t)ST_SCR_CRAWL_Q16,
	      "a cap of nothing still lets the tape crawl (%d): the transport's own "
	      "starvation policy has to be reachable", (int)x.v_q16);

	/* ---- the turn guard covers the longest coast: from the peak to rest */
	{
		int32_t v = (int32_t)ST_SCR_PEAK_Q16;
		uint64_t coast = 0u;

		while (v > 0) {
			v -= (int32_t)ST_SCR_SLEW_Q16;
			if (v > 0) {
				coast += (uint64_t)v * BLK_FRAMES;
			}
		}
		CHECK((coast >> 16) + 2u <= ST_XPORT_TURN_GUARD,
		      "decelerating from the peak covers %u frames, the turn guard is %u",
		      (unsigned)(coast >> 16), (unsigned)ST_XPORT_TURN_GUARD);
	}
	/* ---- from the peak: at rest in two blocks, thrown the other way in four */
	st_scr_xport_reset(&x);
	env_run(&x, CMD_REST, 3u, ST_RS_ONE);
	env_run(&x, CMD_FWD, 2u, ST_RS_ONE);
	env_run(&x, CMD_REST, 2u, ST_RS_ONE);
	CHECK(x.v_q16 == 0, "a throw to rest took more than two blocks (%d)", (int)x.v_q16);
	env_run(&x, CMD_REST, 500u, ST_RS_ONE);
	CHECK(x.v_q16 == 0 && x.active, "and rest stays exactly 0 (%d)", (int)x.v_q16);
	env_run(&x, CMD_FWD, 2u, ST_RS_ONE);
	env_run(&x, CMD_BACK, 4u, ST_RS_ONE);
	CHECK(x.v_q16 < -(int32_t)ST_SCR_SUSTAIN_Q16,
	      "a throw one way to a throw the other took more than four blocks (%d)",
	      (int)x.v_q16);

	/* ---- the scrub climbs, it does not step, and settles at the sustained
	 * limit -- which is not the peak */
	env_run(&x, CMD_BACK, 60u, ST_RS_ONE);
	prev = x.v_q16;
	bad = 0u;
	for (i = 0; i < 60u; i++) {
		(void)st_scr_xport_block(&x, CMD_BAKS, ST_RS_ONE, ST_SCR_CAP_FREE);
		if (prev - x.v_q16 > (int32_t)ST_SCR_SCRUB_SLEW_Q16 || x.v_q16 > prev) {
			bad++;
		}
		prev = x.v_q16;
		if (i == 2u) {
			CHECK(x.v_q16 < -(int32_t)ST_SCR_DRAG_Q16 &&
			      x.v_q16 > -(int32_t)ST_SCR_SUSTAIN_Q16,
			      "three blocks into a scrub the velocity is %d", (int)x.v_q16);
		}
	}
	CHECK(bad == 0u, "the climb into the scrub stepped on %u blocks", (unsigned)bad);
	CHECK(x.v_q16 == -(int32_t)ST_SCR_SUSTAIN_Q16, "a scrub settles at %d, want -%u",
	      (int)x.v_q16, (unsigned)ST_SCR_SUSTAIN_Q16);
	CHECK(ST_SCR_SUSTAIN_Q16 > st_pitch_ceiling_q16() &&
	      ST_SCR_SUSTAIN_Q16 < ST_SCR_PEAK_Q16,
	      "the scrub (%u) is faster than the top of the pitch range (%u) and slower "
	      "than a stroke's peak", (unsigned)ST_SCR_SUSTAIN_Q16,
	      (unsigned)st_pitch_ceiling_q16());
	/* leaving the scrub for the other direction is a stroke, at once */
	(void)st_scr_xport_block(&x, CMD_FWD, ST_RS_ONE, ST_SCR_CAP_FREE);
	CHECK(x.struck && x.target_q16 == (int32_t)ST_SCR_PEAK_Q16,
	      "a change of direction out of a scrub is a stroke");
	/* release */
	env_run(&x, CMD_BAKS, 80u, ST_RS_ONE);
	for (i = 0; i < 8u && x.active; i++) {
		(void)st_scr_xport_block(&x, 0u, ST_RS_ONE, ST_SCR_CAP_FREE);
	}
	CHECK(!x.active && i <= 3u, "release from a backward scrub took %u blocks",
	      (unsigned)i);
}

/* ---- the storage governor, alone ------------------------------------- */
static void case_governor(void)
{
	st_xport_gov_t g;
	const uint32_t batch = ST11_FRAMES_PER_SECTOR * REFILL;
	uint32_t r, age, over = 0u, cap, prevcap;

	CASE("the governor: the tape may not reach the end of what is in memory before "
	     "the batch beyond it can have arrived -- one rule, one number, both ways");

	st_xport_gov_reset(&g);
	CHECK(st_xport_gov_cap(&g, 100u, 5000u, 0, REFILL) == ST_XPORT_GOV_FREE,
	      "no direction commanded: no constraint");
	CHECK(st_xport_gov_cap(&g, UINT32_MAX, 0u, 1, REFILL) == ST_XPORT_GOV_FREE,
	      "nothing reading: no constraint");
	/* tape in hand */
	st_xport_gov_reset(&g);
	CHECK(st_xport_gov_cap(&g, 2u * batch, 9000u, 1, REFILL) >= ST_SCR_PEAK_Q16,
	      "two batches in hand: a stroke may go at its peak");
	st_xport_gov_reset(&g);
	CHECK(st_xport_gov_cap(&g, 1792u, 9000u, -1, REFILL) >= ST_SCR_PEAK_Q16,
	      "1792 frames in hand is the peak");
	st_xport_gov_reset(&g);
	cap = st_xport_gov_cap(&g, batch, 9000u, 1, REFILL);
	CHECK(cap >= ST_SCR_SUSTAIN_Q16 && cap < ST_SCR_PEAK_Q16,
	      "one batch in hand, the next just asked for: above the sustained limit, "
	      "below the peak (%u)", (unsigned)cap);
	/* keeping up: the scrub runs under it untouched */
	{
		uint32_t run = batch, b;
		bool held = true;

		st_xport_gov_reset(&g);
		for (b = 0; b < 3u; b++) {
			cap = st_xport_gov_cap(&g, run, 9000u, 1, REFILL);
			if (cap < ST_SCR_SUSTAIN_Q16) {
				held = false;
			}
			run -= (ST_SCR_SUSTAIN_Q16 * BLK_FRAMES) >> 16;
		}
		CHECK(held, "moving at the sustained limit into a batch that takes three "
		      "blocks to arrive is never slowed");
	}
	/* a turn near the edge of memory: eased, not stalled */
	st_xport_gov_reset(&g);
	cap = st_xport_gov_cap(&g, 200u, 9000u, -1, REFILL);
	CHECK(cap < ST_RS_ONE / 3u, "200 frames from a batch not in memory: %u, well under "
	      "a third of nominal", (unsigned)cap);
	/* it never lets the tape take more than two thirds of what is left */
	for (r = 1u; r <= 2u * batch; r += 7u) {
		st_xport_gov_reset(&g);
		prevcap = 0u;
		for (age = 0u; age < 12u; age++) {
			cap = st_xport_gov_cap(&g, r, 4242u, 1, REFILL);
			if ((((uint64_t)cap * BLK_FRAMES) >> 16) * 3u > (uint64_t)r * 2u) {
				over++;
			}
			if (cap < prevcap) {
				over++;       /* the same edge, later: never stricter */
			}
			prevcap = cap;
		}
	}
	CHECK(over == 0u, "the cap let the tape use more than two thirds of its runway in "
	      "a block, or tightened on the same edge, %u times", (unsigned)over);
	/* a new edge starts the wait again; so does a new direction */
	st_xport_gov_reset(&g);
	for (age = 0u; age < 6u; age++) {
		cap = st_xport_gov_cap(&g, 300u, 7000u, 1, REFILL);
	}
	prevcap = cap;
	cap = st_xport_gov_cap(&g, 300u, 7001u, 1, REFILL);
	CHECK(cap < prevcap, "a different edge is a fresh wait (%u, was %u)", (unsigned)cap,
	      (unsigned)prevcap);
	for (age = 0u; age < 6u; age++) {
		cap = st_xport_gov_cap(&g, 300u, 7001u, 1, REFILL);
	}
	prevcap = cap;
	cap = st_xport_gov_cap(&g, 300u, 7001u, -1, REFILL);
	CHECK(cap < prevcap, "and so is the other direction (%u, was %u)", (unsigned)cap,
	      (unsigned)prevcap);
	/* more than a batch in hand: the batch beyond is not on request yet, so
	 * the wait does not run down */
	st_xport_gov_reset(&g);
	prevcap = st_xport_gov_cap(&g, batch + 400u, 8000u, 1, REFILL);
	for (age = 0u; age < 6u; age++) {
		cap = st_xport_gov_cap(&g, batch + 400u, 8000u, 1, REFILL);
	}
	CHECK(cap == prevcap, "with more than a batch in hand the allowance does not grow "
	      "by waiting (%u, was %u)", (unsigned)cap, (unsigned)prevcap);
}

int main(void)
{
	case_gesture();
	case_envelope();
	case_governor();
	case_function_alone_is_inaudible();
	case_engage_and_release();
	case_forward();
	case_musical();
	case_scrub_transition();
	case_transient_and_sustained();
	case_scrub_ceiling();
	case_retrace();
	case_a_thousand_turns();
	case_storage();
	case_starvation();
	case_loops();
	case_loop_traversal();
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
