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

/* The flick's fastest block, Q16: 512 frames, the resampler's limit. */
#define FLICK_PEAK_Q16   (512u * 256u)
/* A flick is ST_SCR_FLICK_FRAMES of tape -- less, above 1x, the one frame
 * the resampler's cursor is forced past at a sector join (st_rs_cursor.h,
 * since st57, and not the hand's doing): a fragment crosses four. `d` is
 * signed Q16 travel in the stroke's own direction. */
#define FLICK_Q16        ((int64_t)ST_SCR_FLICK_FRAMES << 16)
#define FLICK_IS(d)      ((d) <= FLICK_Q16 && (d) >= FLICK_Q16 - (4 << 16))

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
	/* st74: the gesture settles in ST_SCR_SETTLE = 2 agreeing passes of the
	 * rail, a pass sooner than the rail's own three-pass debounce (which
	 * this harness still shows as NONE) */
	gest_pass(&g, true, VOL_TEMPO_DOWN, VOL_NONE, true);
	CHECK(g.o.session && g.o.engaged && g.o.dir == -1 && g.o.function_consumed,
	      "the second agreeing pass under FUNCTION opens a session, direction -1");
	gest_pass(&g, true, VOL_TEMPO_DOWN, VOL_TEMPO_DOWN, true);
	CHECK(g.o.session && !g.o.engaged && g.engages == 1,
	      "and the rail's own debounce catching up a pass later changes nothing");
	{
		const unsigned settle = ST_SCR_SETTLE;

		CHECK(settle == 2u, "the gesture's settle is %u passes: one would begin "
		      "every forward press with a backward stroke (the sweep), three is "
		      "what st73 had and the device called unresponsive", settle);
	}
	CHECK(CORE(st_scr_cmd(&g.o)) == CMD_BACK, "and the command is ON|BACK (0x%x)",
	      (unsigned)st_scr_cmd(&g.o));
	CHECK(g.strokes[1] == 1 && g.strokes[0] == 0 &&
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
	CHECK(g.strokes[1] == 1 && g.raw[1] == 2 && g.o.dir == 1,
	      "ONE pass of the other direction is counted as seen (%d) and is not a "
	      "stroke (%d): it could be the rail sweeping", g.raw[1], g.strokes[1]);
	gest_pass(&g, true, VOL_TEMPO_DOWN, VOL_TEMPO_UP, true);
	CHECK(g.strokes[1] == 2 && g.turns == 2 && CORE(st_scr_cmd(&g.o)) == CMD_BACK,
	      "forward straight to backward: a turn and a stroke on the second pass");
	gest_pass(&g, true, VOL_TEMPO_DOWN, VOL_TEMPO_DOWN, true);
	CHECK(g.strokes[1] == 2, "and one stroke only");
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
		       "(%u ms)\n", half,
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
			/* st75: a flick's fastest block is the resampler's limit */
			const int64_t lim = ((int64_t)ST_RS_RATE_MAX * BLK_FRAMES) + (3 << 16);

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
					/* st75: 100 blocks into a held press the
					 * flick is long over and the record drags --
					 * at the drag's speed, whatever the pitch */
					CHECK(SCR.mode == (uint8_t)ST_SCR_MODE_DRAG &&
					      (SCR.v_q16 == -(int32_t)ST_SCR_DRAG_Q16 ||
					       (SCR.governed && SCR.v_q16 < 0)) &&
					      FADER == ST_SCR_GAIN_OPEN,
					      "half %+d: a held backward press is %d, want the "
					      "drag's -%u at any pitch, fader open", half,
					      (int)SCR.v_q16, (unsigned)ST_SCR_DRAG_Q16);
					CHECK(master() < pos_eng,
					      "half %+d: the tape did not go backwards", half);
				}
				if (i == 250u) {
					CHECK(SCR.active && SCR.v_q16 == 0 && FADER == 0u,
					      "half %+d: rocker at rest, velocity %d, fader %u",
					      half, (int)SCR.v_q16, (unsigned)FADER);
				}
				if (i == 370u) {
					CHECK(SCR.mode == (uint8_t)ST_SCR_MODE_DRAG &&
					      (SCR.v_q16 == (int32_t)ST_SCR_DRAG_Q16 ||
					       (SCR.governed && SCR.v_q16 > 0)),
					      "half %+d: a held forward press is %d, want the "
					      "drag's %u (the song is at %u)", half,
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
		CHECK(FADER == ST_SCR_GAIN_OPEN, "half %+d: the fader is open again (%u)", half,
		      (unsigned)FADER);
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

	CASE("FUNCTION + rocker FORWARD, from the rail (st73; st75): the sweep through the "
	     "bands below is not a stroke; a positive command, one forward flick of "
	     "exactly its fragment, then stillness, then the drag; after rest, straight "
	     "after backward, alternating; no pitch, no FX");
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
			/* ---- VELOCITY: one flick, forward, as soon as its tape is
			 * in hand. From ordinary playback that is not always at
			 * once (st_scratch.h, ST_SCR_FLICK_WAIT_BLOCKS). */
			(void)plain_travel;
			x0 = xq16() - (((int64_t)SCR.v_q16 * BLK_FRAMES));
			{
				uint32_t waited = 0u;

				while (SCR.mode == (uint8_t)ST_SCR_MODE_WAIT && waited < 20u) {
					CHECK(SCR.v_q16 == 0 && FADER == 0u,
					      "half %+d rail %d: waiting for the fragment, the "
					      "record moved (%d) or was heard (%u)", half,
					      plateaus[pl], (int)SCR.v_q16, (unsigned)FADER);
					run_block();
					waited++;
				}
				CHECK(waited <= ST_SCR_FLICK_WAIT_BLOCKS &&
				      SCR.v_q16 == (int32_t)st_scr_flick_frames[0] * 256 &&
				      SCR.covered,
				      "half %+d rail %d: the first forward flick waited %u blocks "
				      "(at most %u) and opened at %d with its tape in hand=%d",
				      half, plateaus[pl], (unsigned)waited,
				      (unsigned)ST_SCR_FLICK_WAIT_BLOCKS, (int)SCR.v_q16,
				      (int)SCR.covered);
				if (h == 0u && pl == 0u) {
					printf("    the first forward stroke from playback waited "
					       "%u blocks (%u ms) for its fragment\n",
					       (unsigned)waited, (unsigned)(waited * 16u / 3u));
				}
			}
			for (i = 0; i < ST_SCR_FLICK_BLOCKS + 1u; i++) {
				if (i >= ST_SCR_FLICK_BLOCKS - 3u && i < ST_SCR_FLICK_BLOCKS && FADER != 0u) {
					slow++;       /* the cut */
				}
				run_block();
				if (SCR.v_q16 < 0) {
					slow++;
				}
			}
			CHECK(slow == 0u, "half %+d rail %d: %u blocks of the flick went backward "
			      "or were not cut", half, plateaus[pl], (unsigned)slow);
			CHECK(O.scr_vpeak[0] == FLICK_PEAK_Q16 && O.scr_vpeak[1] == 0u &&
			      O.scr_vblocks[1] == 0u && O.scr_travel[1] == 0,
			      "half %+d rail %d: forward peaked at %u (want the flick's %u), "
			      "and %u blocks went backward", half, plateaus[pl],
			      (unsigned)O.scr_vpeak[0], FLICK_PEAK_Q16,
			      (unsigned)O.scr_vblocks[1]);
			/* ---- RENDERING: exactly the fragment, and then nothing */
			CHECK(FLICK_IS(xq16() - x0) && SCR.v_q16 == 0 && FADER == 0u,
			      "half %+d rail %d: the flick covered %lld Q16 of tape, want "
			      "%u frames (less a frame a sector join), and left v=%d fader=%u",
			      half, plateaus[pl],
			      (long long)(xq16() - x0), (unsigned)ST_SCR_FLICK_FRAMES,
			      (int)SCR.v_q16, (unsigned)FADER);
			CHECK(O.scr_travel[0] > 0 && O.scr_stalled == 0u && O.scr_uncovered == 0u,
			      "half %+d rail %d: nothing travelled, or %u blocks stalled", half,
			      plateaus[pl], (unsigned)O.scr_stalled);

			/* ---- held: the drag, which is not the song's speed either */
			for (i = 0; i < 70u; i++) {
				run_block();
			}
			CHECK(SCR.mode == (uint8_t)ST_SCR_MODE_DRAG &&
			      SCR.v_q16 == (int32_t)ST_SCR_DRAG_Q16 && FADER == ST_SCR_GAIN_OPEN,
			      "half %+d rail %d: held forward is %d, want the drag's %u, heard",
			      half, plateaus[pl], (int)SCR.v_q16, (unsigned)ST_SCR_DRAG_Q16);

			/* ---- to rest: the sweep down is not a backward stroke */
			rocker_off();
			for (i = 0; i < 30u; i++) {
				run_block();
			}
			CHECK(SCR.active && SCR.v_q16 == 0 && FADER == 0u && R.scr_strokes[1] == 0 &&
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
			for (i = 0; i < 24u; i++) {
				run_block();
			}
			/* (a second stroke the SAME way is the one that has to wait
			 * for tape: the ring was keeping the first one's return) */
			CHECK(R.scr_strokes[0] == 2 && O.scr_vpeak[0] == FLICK_PEAK_Q16 &&
			      FLICK_IS(xq16() - x_rest),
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
			CHECK(O.scr_vblocks[1] == ST_SCR_FLICK_BLOCKS && R.scr_strokes[1] == 1 &&
			      xq16() - x_rest <= (4 << 16) && x_rest - xq16() <= (4 << 16),
			      "half %+d rail %d: backward was %u blocks after %d strokes, and "
			      "left the tape %lld Q16 from where the forward flick began", half,
			      plateaus[pl], (unsigned)O.scr_vblocks[1], R.scr_strokes[1],
			      (long long)(xq16() - x_rest));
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
				CHECK(fwd_at != 0u && fwd_at <= 6u &&
				      O.scr_vpeak[0] == FLICK_PEAK_Q16,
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
				const int64_t xalt = xq16();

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
				CHECK(O.scr_vpeak[0] == FLICK_PEAK_Q16 &&
				      O.scr_vpeak[1] == FLICK_PEAK_Q16,
				      "half %+d rail %d: alternating peaked at %u forward and "
				      "%u backward", half, plateaus[pl], (unsigned)O.scr_vpeak[0],
				      (unsigned)O.scr_vpeak[1]);
				CHECK(xq16() - xalt <= (4 << 16) && xalt - xq16() <= (4 << 16) &&
				      O.scr_uncovered == 0u,
				      "half %+d rail %d: forty alternating flicks left the tape "
				      "%lld Q16 from where they began, %u of them without their "
				      "tape in hand", half, plateaus[pl],
				      (long long)(xq16() - xalt), (unsigned)O.scr_uncovered);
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

	CASE("the response, through the real control pass (st75): a 40 ms tap and a "
	     "150 ms press are the SAME flick -- one fragment, one shape; a 400 ms press "
	     "is that flick and then the drag; the two directions answer alike; at rest "
	     "nothing plays, and release resumes from exactly there");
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
		CHECK(peak[dir][0] == FLICK_PEAK_Q16 && peak[dir][1] == FLICK_PEAK_Q16 &&
		      peak[dir][2] == FLICK_PEAK_Q16,
		      "%s: a 40 ms tap peaked at %u, a 150 ms press at %u and a 400 ms press "
		      "at %u; every press opens with the one flick (%u)",
		      dir ? "backward" : "forward", (unsigned)peak[dir][0],
		      (unsigned)peak[dir][1], (unsigned)peak[dir][2], FLICK_PEAK_Q16);
		{
			const int64_t a = dir ? -dist[dir][0] : dist[dir][0];
			const int64_t b = dir ? -dist[dir][1] : dist[dir][1];
			const int64_t c = dir ? -dist[dir][2] : dist[dir][2];
			/* what a 400 ms press drags: from ST_SCR_DRAG_AFTER_BLOCKS
			 * after the press to its end, give or take the control
			 * pass and the block each end falls on */
			const int64_t drag = (int64_t)ST_SCR_DRAG_Q16 *
				((int64_t)400 * 48 - (int64_t)ST_SCR_DRAG_AFTER_BLOCKS * BLK_FRAMES);
			const int64_t slack = (int64_t)ST_SCR_DRAG_Q16 * BLK_FRAMES * 4;

			/* THE SHORT PRESSES ARE THE SAME STROKE. st74's travelled
			 * (length x speed) -- the rocker as a speed control, and
			 * "the track moving faster" was what it sounded like. */
			CHECK(FLICK_IS(a) && FLICK_IS(b),
			      "%s: 40 and 150 ms presses travelled %lld and %lld frames; "
			      "each is one fragment of %u", dir ? "backward" : "forward",
			      (long long)(a >> 16), (long long)(b >> 16),
			      (unsigned)ST_SCR_FLICK_FRAMES);
			CHECK(c > FLICK_Q16 + drag - slack && c < FLICK_Q16 + drag + slack,
			      "%s: a 400 ms press travelled %lld frames; the flick and then "
			      "the drag is %lld", dir ? "backward" : "forward",
			      (long long)(c >> 16), (long long)((FLICK_Q16 + drag) >> 16));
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

	CASE("the scrub: not before 750 ms; forward it steps in from the drag as st73's "
	     "did, backward it climbs with no step; no seek either way; a change of "
	     "direction or a rest starts the count again; FUNCTION up leaves it");
	for (dir = 0; dir < 2u; dir++) {
		uint32_t i, early = 0u, jump = 0u, steps = 0u, climb_blocks = 0u;
		int32_t vprev;
		int64_t xprev;
		const int plateau = dir ? A_RDOWN : A_RUP;

		machine(0, dir ? 30000u : 6000u);
		R.fn = true;
		run_ms(240u);
		rocker_to(plateau);
		/* up to just short of the hold: the flick, then the drag, no scrub */
		for (i = 0; i < (ST_SCR_SCRUB_HOLD_MS - 40u) * 1000u / BLOCK_US; i++) {
			run_block();
			if ((C.scr_cmd & ST_SCR_CMD_SCRUB) != 0u || R.scr_scrubs != 0) {
				early++;
			}
		}
		CHECK(early == 0u, "%s: the scrub began %u blocks early",
		      dir ? "backward" : "forward", (unsigned)early);
		CHECK(SCR.mode == (uint8_t)ST_SCR_MODE_DRAG &&
		      SCR.v_q16 == (dir ? -1 : 1) * (int32_t)ST_SCR_DRAG_Q16,
		      "%s: just before the scrub the tape is dragging (%d)",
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
			/* (a block the governor had lowered is given back at
			 * once: that is not the climb) */
			if (mag - mag_prev > (int32_t)ST_SCR_SCRUB_SLEW_Q16 &&
			    mag_prev >= (int32_t)ST_SCR_DRAG_Q16) {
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
		/* st75: FORWARD IS ONE STEP, as st73's was -- the scrub that was
		 * preferred on the device; backward keeps st74's climb */
		/* (forward: the step itself, and at most two blocks the governor
		 * trims and gives back while the ring goes from centred on the
		 * head to leaning ahead of it -- 2..3% in this storage model) */
		CHECK((dir ? (steps == 0u) : (steps >= 1u && steps <= 3u)) && jump == 0u,
		      "%s: into the scrub the velocity stepped %u times (want %s) and the "
		      "position jumped %u", dir ? "backward" : "forward", (unsigned)steps,
		      dir ? "0" : "1..3", (unsigned)jump);
		CHECK(dir ? (climb_blocks >= 8u) : (climb_blocks >= 1u),
		      "%s: the climb into the scrub took %u blocks", dir ? "backward" : "forward",
		      (unsigned)climb_blocks);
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
		run_ms(260u);       /* its flick, its stillness, and into its drag */
		CHECK((C.scr_cmd & ST_SCR_CMD_SCRUB) == 0u && R.scr_scrubs == 1 &&
		      SCR.v_q16 != 0 && ((SCR.v_q16 < 0) != (dir != 0u)),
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
		/* A TURN STRAIGHT OUT OF A SCRUB is the one place this case can
		 * meet tape that is not there: a scrub is not coming back, so
		 * its ring leans the whole way and the pair behind was given
		 * up. The governor eases the record to a crawl; if the crawl
		 * gets to the edge before the pair does, those blocks wait. */
		CHECK(O.scr_stalled <= 4u, "%s: %u blocks stalled", dir ? "backward" : "forward",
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
		CHECK(R.scr_scrubs == 0 && O.scr_struck == 40u,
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

	CASE("tape in hand and tape to be fetched: a flick with its fragment in memory "
	     "is played as written with no read; one without it waits, briefly; near "
	     "the edge of memory the whole tape eases instead of stalling; a late stem "
	     "slows all four alike; slow storage slows the scrub, it does not break it");

	/* ---- TAPE IN HAND. From ordinary playback with a fragment and more
	 * in front of the head, a forward flick is the table from its first
	 * block, storage has no say in it, and not one read is needed for any
	 * of it. */
	{
		uint32_t t, tries = 0u, full = 0u;

		for (t = 0; t < 60u; t++) {
			uint32_t edge = 0u, rw, reads0;
			int64_t x0;

			machine(0, 6000u + t);
			rw = st_xport_runway(S, MB, 1, SONG_SECTORS, pin_lookup, false, 0u, 0u,
					     &edge);
			if (rw < ST_SCR_FLICK_FRAMES + 4u) {
				continue;
			}
			tries++;
			reads0 = ST.reads;
			O.scr_governed = 0u;
			ST.avail_us = 0u;               /* storage does nothing at all */
			x0 = xq16();
			cmd_blocks(CMD_FWD, 1u);
			if (SCR.v_q16 == (int32_t)st_scr_flick_frames[0] * 256) {
				cmd_blocks(CMD_FWD, ST_SCR_FLICK_BLOCKS);
				if (O.scr_governed == 0u && O.scr_uncovered == 0u &&
				    O.scr_stalled == 0u && ST.reads == reads0 &&
				    FLICK_IS(xq16() - x0)) {
					full++;
				}
			}
			check_invariants("a stroke out of memory alone");
		}
		CHECK(tries >= 10u && full == tries,
		      "with its fragment in memory ahead, %u of %u forward flicks were "
		      "played as written with no read", (unsigned)full, (unsigned)tries);
	}

	/* ---- AND FROM ORDINARY PLAYBACK A FIRST PRESS WAITS ONLY AS LONG AS
	 * ITS TAPE TAKES. Playback keeps the batch ahead; a flick needs two
	 * pairs on ONE side of the head, and the ring is moved under it. The
	 * stroke is thrown the block the tape is there, at most
	 * ST_SCR_FLICK_WAIT_BLOCKS later, and when it is thrown it is whole.
	 * THE WAIT IS THIS STORAGE MODEL'S; the device's read time decides it
	 * (STSCR3 wait=). */
	for (dir = 0; dir < 2u; dir++) {
		uint32_t t, wsum = 0u, wmax = 0u, unc = 0u, none = 0u, short_n = 0u;

		for (t = 0; t < 120u; t++) {
			const int64_t x0 = (machine(0, 6000u + t), xq16());
			int64_t d;

			cmd_blocks(dir ? CMD_BACK : CMD_FWD, 2u);
			cmd_blocks(CMD_REST, ST_SCR_FLICK_WAIT_BLOCKS + ST_SCR_FLICK_BLOCKS + 2u);
			d = dir ? x0 - xq16() : xq16() - x0;
			wsum += O.scr_wait_blocks;
			if (O.scr_wait_max > wmax) {
				wmax = O.scr_wait_max;
			}
			if (O.scr_wait_blocks == 0u) {
				none++;
			}
			unc += O.scr_uncovered;
			if (O.scr_flicks != 1u || SCR.v_q16 != 0 ||
			    (O.scr_uncovered == 0u && !FLICK_IS(d))) {
				short_n++;
			}
			check_invariants("a first press from playback");
		}
		printf("    120 first %s presses from ordinary playback: %u thrown at once, "
		       "mean wait %u.%u blocks, longest %u (%u ms), %u thrown without "
		       "their whole fragment\n", dir ? "backward" : "forward ",
		       (unsigned)none, (unsigned)(wsum / 120u),
		       (unsigned)((wsum * 10u / 120u) % 10u), (unsigned)wmax,
		       (unsigned)(wmax * 16u / 3u), (unsigned)unc);
		CHECK(short_n == 0u && wmax <= ST_SCR_FLICK_WAIT_BLOCKS,
		      "%s: %u of 120 first presses were not one whole flick; the longest "
		      "waited %u blocks", dir ? "backward" : "forward", (unsigned)short_n,
		      (unsigned)wmax);
		/* forward, the tape is mostly there already; backward it has
		 * to be fetched, and on healthy storage it arrives in time */
		CHECK(unc * 10u <= 120u,
		      "%s: %u of 120 first presses were thrown without their tape",
		      dir ? "backward" : "forward", (unsigned)unc);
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

			/* (a scrub command: after the flick the hand keeps
			 * pushing, at the scrub's speed, into the edge) */
			cmd_blocks(dir ? CMD_BAKS : CMD_FWDS, 1u);
			used = (uint32_t)(((dir ? x0 - xq16() : xq16() - x0)) >> 16);
			rw = st_xport_runway(S, MB, dir ? -1 : 1, SONG_SECTORS, pin_lookup, false,
					     0u, 0u, &edge);
			/* the crawl (16 frames a block) is allowed to finish the
			 * job; above it, two thirds of what was left at most */
			{
				/* (st75: the governor's cap is this block's speed at
				 * once; there is no brake to allow for) */
				const uint32_t braking = 0u;

				/* st74: pairs under the hand -- four fifths
				 * (ST_XPORT_GOV_MIN2_Q8) */
				/* st75: a flick thrown with its whole fragment in
				 * memory is not the governor's -- it ends inside
				 * what it was measured against */
				if (used > 17u && used * 5u > rwp * 4u + 5u && used > braking &&
				    !(SCR.covered && !SCR.governed && used <= 512u)) {
					over++;
				}
			}
			if (rwp < 500u && (SCR.v_q16 < 0 ? -SCR.v_q16 : SCR.v_q16) >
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
		CHECK(over == 0u, "%s: %u blocks used more than four fifths of the runway",
		      dir ? "backward" : "forward", (unsigned)over);
		CHECK(rising == 0u, "%s: running out of memory the tape sped up %u times",
		      dir ? "backward" : "forward", (unsigned)rising);
		CHECK(O.scr_governed >= 10u && rwp < 200u,
		      "%s: %u blocks were governed and %u frames are left",
		      dir ? "backward" : "forward", (unsigned)O.scr_governed, (unsigned)rwp);
		/* storage comes back: the tape is thrown on, nothing was lost */
		ST.avail_us = 4300u;
		/* (backward climbs back at st74's 1/32 a block: 48 blocks from
		 * a crawl) */
		cmd_blocks(dir ? CMD_BAKS : CMD_FWDS, 70u);
		CHECK((uint32_t)(SCR.v_q16 < 0 ? -SCR.v_q16 : SCR.v_q16) == ST_SCR_SUSTAIN_Q16,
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
		/* (backward, a block still climbing back under its cap is not
		 * counted as governed -- st_scratch.h -- and most of them are) */
		CHECK(O.scr_governed > (dir ? 20u : 50u),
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
		CHECK(O.scr_vpeak[0] == FLICK_PEAK_Q16 && O.scr_vpeak[1] == FLICK_PEAK_Q16,
		      "forty strokes did not reach the flick's peak both ways (%u / %u)",
		      (unsigned)O.scr_vpeak[0], (unsigned)O.scr_vpeak[1]);
		CHECK(O.scr_runs_max <= 8u, "a stroke at the peak took %u runs in one block",
		      (unsigned)O.scr_runs_max);
		check_invariants("strokes at the peak");
	}
}

/* ====================================================================== */
/* B. ONE AUTHORITATIVE POSITION                                           */
/* ====================================================================== */

static uint32_t g_retraced;
static uint32_t exact_n;       /* st74: in-sector retraces that ran free of the governor */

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

	/* A PRESS OF ONE BLOCK IS THE WHOLE FLICK (st75), and the press the
	 * other way is the same tape back. Above 1x a sector join may leave a
	 * run one frame short (st_rs_cursor.h); a fragment crosses four. */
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
			cmd_blocks(CMD_REST, ST_SCR_FLICK_BLOCKS + 1u);
			CHECK(FLICK_IS(x0 - xq16()) || O.scr_governed != gov0,
			      "half %+d: a one-block press back moved %lld Q16, want one "
			      "fragment (%lld)", halves[h], (long long)(x0 - xq16()),
			      (long long)FLICK_Q16);
			cmd_blocks(CMD_FWD, 1u);
			cmd_blocks(CMD_REST, ST_SCR_FLICK_BLOCKS + 1u);
			if (O.scr_governed == gov0) {
				g_retraced++;
				CHECK(xq16() - x0 <= (4 << 16) && x0 - xq16() <= (4 << 16),
				      "half %+d: back and forth landed %lld Q16 from where it "
				      "began", halves[h], (long long)(xq16() - x0));
			}
		}
	}
	CHECK(g_retraced >= 12u, "only %u of 24 retraces ran free of the governor",
	      (unsigned)g_retraced);

	/* AND IT DOES NOT ADD UP. The frames a join costs are a hole a wrong
	 * TURN fits through -- a turn that re-spells the cursor one frame out
	 * is a frame a stroke -- so the same back-and-forth is done thirty
	 * times over, and the record must still be within one fragment's
	 * joins of where it began: sixty strokes, sixty turns, four frames. */
	for (h = 0; h < 4u; h++) {
		uint32_t t;

		for (t = 0; t < 4u; t++) {
			int64_t x0, worst = 0;
			uint32_t g, gov0;

			machine(halves[h], 700u + t * 11u);
			instant_storage();
			cmd_blocks(CMD_REST, 8u);
			x0 = xq16();
			gov0 = O.scr_governed;
			for (g = 0; g < 30u; g++) {
				int64_t e;

				cmd_blocks(CMD_BACK, 1u);
				cmd_blocks(CMD_REST, ST_SCR_FLICK_BLOCKS);
				cmd_blocks(CMD_FWD, 1u);
				cmd_blocks(CMD_REST, ST_SCR_FLICK_BLOCKS);
				e = xq16() - x0;
				if (e < 0) {
					e = -e;
				}
				if (e > worst) {
					worst = e;
				}
			}
			if (O.scr_governed != gov0) {
				continue;       /* storage shaped it: not this check's */
			}
			exact_n++;
			CHECK(worst <= (4 << 16) && FRAC[TRANSPORT] == (uint32_t)(x0 & 0xFFFF),
			      "half %+d: thirty flicks each way strayed %lld Q16 from where "
			      "they began (four frames is one fragment's joins) -- an error a "
			      "turn adds up; the fraction is 0x%x, was 0x%x", halves[h],
			      (long long)worst, (unsigned)FRAC[TRANSPORT],
			      (unsigned)(x0 & 0xFFFF));
			CHECK(O.scr_uncovered == 0u && O.scr_wait_blocks <= ST_SCR_FLICK_WAIT_BLOCKS,
			      "half %+d: %u of sixty alternating flicks did not have their "
			      "tape, and they waited %u blocks in all -- the ring is not "
			      "keeping the stroke's return", halves[h], (unsigned)O.scr_uncovered,
			      (unsigned)O.scr_wait_blocks);
		}
	}
	CHECK(exact_n >= 8u, "only %u of 16 repeated retraces ran free of the governor",
	      (unsigned)exact_n);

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
		/* (st75: a press the other way in the middle of a flick waits a
		 * block or two for its own fragment, so not every one of the
		 * thousand commands gets to turn the record) */
		CHECK(D.turns - turns0 > 400u, "half %+d: only %u turns happened", halves[h],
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

	CASE("storage: sustained backward fetches what forward fetches; an alternating "
	     "scratch costs no reads at all, and nothing ever empties the ring");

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
	printf("    12 s held (flick, then the drag): forward %u reads (%u stalled blocks), backward %u reads "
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

	/* scrub, backward, at the sustained limit: the reads go up with the
	 * speed and no faster, and nothing stalls */
	machine(0, 32000u);
	cmd_blocks(CMD_BACK, 140u);
	ST.reads = 0u;
	O.scr_stalled = 0u;
	cmd_blocks(CMD_BAKS, 2250u);
	CHECK((uint64_t)ST.reads * ST_SCR_DRAG_Q16 <=
	      (uint64_t)reads_back * ST_SCR_SUSTAIN_Q16 * 21u / 20u + 2u * NS * ST_SCR_DRAG_Q16,
	      "backward at the sustained limit took %u reads; at the drag's speed it took %u",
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
		/* (st75: a flick costs nothing once the ring is under it; what
		 * is left is the drag of the longer presses, in pairs) */
		CHECK(reads <= ((uint32_t)(((uint64_t)total * BLK_FRAMES * ST_SCR_DRAG_Q16) >> 16) /
				(FPS * ST_XPORT_SCR_RUN) + 2u) * NS * 51u / 50u + 2u * turns * NS,
		      "alternating every %u blocks: %u reads for %u turns -- more than the "
		      "travel plus a pair either side of a turn", (unsigned)period, (unsigned)reads,
		      (unsigned)turns);
		CHECK(O.scr_stalled * 10u <= total,
		      "alternating every %u blocks: %u of %u blocks stalled", (unsigned)period,
		      (unsigned)O.scr_stalled, (unsigned)total);
		check_invariants("alternation");
	}

	/* st74: A STROKE AND ITS RETURN ARE TAPE ALREADY IN MEMORY. The ring is
	 * kept centred under the hand, so short back-and-forth scratching that
	 * stays inside the pair under the head reads NOTHING -- a turn is not
	 * a reason to go to storage. (st72/st73 swapped the ring's neighbour at
	 * every turn: four reads a turn, 400 for the hundred turns here.) */
	/* st75: the strokes are flicks, two pairs long, and the ring is anchored
	 * over the fragment: once the first stroke each way has placed it, a
	 * hundred more cost nothing -- no read, no wait, no governed block. */
	{
		uint32_t i;
		int64_t x0;

		machine(0, 20000u);
		cmd_blocks(CMD_REST, 4u);
		cmd_blocks(CMD_FWD, 1u);
		cmd_blocks(CMD_REST, 40u);
		cmd_blocks(CMD_BACK, 1u);
		cmd_blocks(CMD_REST, 40u);
		x0 = xq16();
		ST.reads = 0u;
		ST.stale = 0u;
		O.scr_stalled = 0u;
		O.scr_governed = 0u;
		O.scr_wait_blocks = 0u;
		O.scr_uncovered = 0u;
		O.scr_flicks = 0u;
		for (i = 0; i < 100u; i++) {
			cmd_blocks((i & 1u) ? CMD_BACK : CMD_FWD, 1u + i % 3u);
			cmd_blocks(CMD_REST, ST_SCR_FLICK_BLOCKS + i % 5u);
		}
		printf("    100 alternating flicks over one fragment: %u reads, %u blocks "
		       "waited, %u governed, %u stalled, %u without their tape\n",
		       (unsigned)ST.reads, (unsigned)O.scr_wait_blocks,
		       (unsigned)O.scr_governed, (unsigned)O.scr_stalled,
		       (unsigned)O.scr_uncovered);
		CHECK(O.scr_flicks == 100u && xq16() - x0 <= (4 << 16) && x0 - xq16() <= (4 << 16),
		      "setup: %u flicks, and the record ended %lld Q16 from where it began",
		      (unsigned)O.scr_flicks, (long long)(xq16() - x0));
		CHECK(ST.reads == 0u && O.scr_governed == 0u && O.scr_stalled == 0u &&
		      O.scr_wait_blocks == 0u && O.scr_uncovered == 0u,
		      "a hundred alternating flicks cost %u reads, %u waited blocks, %u "
		      "governed blocks and %u stalls; all should be nothing",
		      (unsigned)ST.reads, (unsigned)O.scr_wait_blocks, (unsigned)O.scr_governed,
		      (unsigned)O.scr_stalled);
		check_invariants("alternating flicks over one fragment");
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
		       "stalled (%u.%02u%%), %u reads/s (the 12 s forward hold above: %u)\n",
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
/* D2. THE WHOLE LOOP UNDER THE HAND (st74)                                */
/* ====================================================================== */

/* THE st73 HARDWARE REPORT: "loop scratch appears limited to one subdivision
 * of the active loop, jumping only from one LED dot to the next".
 *
 * What a chase LED is: beat_index of the audible position (st_beat_pulse()),
 * one LED per BEAT of the bar. With a one-bar loop each LED is a quarter of
 * the window -- 24,000 frames at 120 BPM, half a second of tape.
 *
 * Where the limit was: not at the loop's boundary (case_loops above laps it
 * both ways), not in storage (the laps do not stall) and not in the lights
 * (they are this function of this position). It was the st73 STROKE: a
 * press was a burst that fell to 0.75x -- forward through a 0.55x dip -- so
 * a press held right up to the scrub threshold carried the tape about one
 * beat, and anything shorter carried it less. Back-and-forth therefore lived
 * inside one LED and its neighbour. This case is that statement turned
 * round: what the hand can reach in a loop, measured in the LED's own
 * units, through the real control pass. */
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

	CASE("the whole loop under the hand (st74): a held direction crosses every "
	     "beat of the window in order, lap after lap, both ways, at every loop "
	     "length; a stroke moves by its own length and by nothing else");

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
		/* A LOOP IS A RING, AND THE GOVERNOR KNOWS IT. A wrap is not the
		 * edge of memory: what the head lands on is the other end of the
		 * same window. A governor that does not know that slows the hand
		 * into every wrap -- which, held, is the tape hesitating once a
		 * lap. Two blocks a lap is what a wrap is allowed to cost (the
		 * two longer loops; in the short ones a lap is shorter than the
		 * ring and the count is the ring's, not the wrap's). */
		/* st75: ...and in the SHORTEST loop, where a lap is shorter than
		 * the ring and the governed count says nothing, the laps
		 * themselves do: sixteen seconds at 1.5x is 96 of them less
		 * the flick, the drag and the climb at each end. A hand slowed
		 * into every wrap loses a lap in seven. */
		if (li == 0u) {
			CHECK(loop_laps[li] >= 86u,
			      "half-beat loop: only %u laps in sixteen seconds -- the hand is "
			      "being slowed into the wraps", (unsigned)loop_laps[li]);
		}
		if (li >= 2u) {
			CHECK(loop_gov[li] <= 2u * loop_laps[li] + 8u,
			      "%u-beat loop: the governor lowered %u blocks over %u laps -- "
			      "the hand is being slowed into the wraps",
			      (unsigned)st_loop_lengths[li].num, (unsigned)loop_gov[li],
			      (unsigned)loop_laps[li]);
		}
	}

	/* A STROKE IS ITS OWN SIZE -- NOT A BEAT, NOT A LED. In a one-bar loop
	 * the short presses are one fragment each, the longer ones that and
	 * their drag; none of them is rounded to the chase's grid. */
	{
		static const uint32_t ms[] = { 40u, 100u, 240u, 480u, 700u };
		const uint32_t drag_ms = ST_SCR_DRAG_AFTER_BLOCKS * 16u / 3u;
		uint32_t k, last = 0u;

		for (k = 0; k < 5u; k++) {
			uint32_t lo, hi, want, got;
			int64_t x0, x1;

			machine(0, 3000u);
			(void)latch_loop_from_buttons();
			lo = C.lp_lo;
			hi = C.lp_hi;
			/* wait for the head to be early in the window, so that none
			 * of these strokes meets the wrap */
			for (got = 0u; got < 2000u && (master() - lo) > 4000u; got++) {
				run_block();
			}
			R.fn = true;
			run_ms(60u);
			x0 = xq16();
			R.ain1 = A_RUP;
			run_ms(ms[k]);
			R.ain1 = A_IDLE;
			run_ms(160u);
			x1 = xq16();
			got = (uint32_t)((x1 - x0) >> 16);
			want = ST_SCR_FLICK_FRAMES +
			       ((ms[k] > drag_ms)
				? (uint32_t)(((uint64_t)(ms[k] - drag_ms) * 48u * ST_SCR_DRAG_Q16) >> 16)
				: 0u);
			/* the press as the rail saw it: within two control passes and
			 * the block either end */
			/* (...and the two blocks the song plays on before the debounce
			 * hands the rocker to the hand are in `got` too) */
			CHECK(got + 1300u >= want && got <= want + 1300u,
			      "a %u ms press in a one-bar loop moved the tape %u frames; the "
			      "flick and what it then dragged is %u", (unsigned)ms[k],
			      (unsigned)got, (unsigned)want);
			CHECK(got + 4u >= last, "a %u ms press moved the tape %u frames -- less "
			      "than the shorter press before it (%u)", (unsigned)ms[k],
			      (unsigned)got, (unsigned)last);
			CHECK((got % FPB) > 600u && (FPB - (got % FPB)) > 600u,
			      "a %u ms press moved the tape a whole number of beats (%u frames)",
			      (unsigned)ms[k], (unsigned)got);
			last = got;
			CHECK(master() >= lo && master() < hi, "a %u ms press left the window",
			      (unsigned)ms[k]);
			R.fn = false;
			run_ms(200u);
			check_invariants("a stroke inside a loop");
		}
		CHECK(last > 8u * ST_SCR_FLICK_FRAMES, "the longest press before the scrub "
		      "covers %u frames -- its drag did not carry it on (%u is one fragment)",
		      (unsigned)last, (unsigned)ST_SCR_FLICK_FRAMES);
	}
}

/* ====================================================================== */
/* E. REVERSE                                                              */
/* ====================================================================== */

static void case_reverse(void)
{
	unsigned k;
	uint32_t rev_stalled = 0u, rev_blocks = 0u;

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

		/* st74: THE REVERSED STEM'S RING IS STILL THE DIRECTIONAL ONE. The
		 * three forward stems are fed by the centred pairs under a hand
		 * (st_xport_want_scratch()); a reversed stem reads the other way
		 * and is still asked for through st_xport_want(), told the hand's
		 * direction from the COMMAND. If that goes wrong it is the one
		 * stem with no tape, and it stalls all four. Strokes at four
		 * cadences, then each direction held: */
		{
			static const uint32_t cad[] = { 48u, 96u, 152u, 304u };
			const uint32_t st0 = O.scr_stalled;
			uint32_t c, blocks = 0u;

			for (c = 0; c < 4u; c++) {
				uint32_t t;

				for (t = 0; t < 16u; t++) {
					R.ain1 = (t & 1u) ? A_RUP : A_RDOWN;
					run_ms(cad[c]);
					blocks += (cad[c] * 1000u) / BLOCK_US;
				}
			}
			R.ain1 = A_RUP;
			run_ms(700u);
			R.ain1 = A_RDOWN;
			run_ms(700u);
			blocks += (1400u * 1000u) / BLOCK_US;
			rev_stalled += O.scr_stalled - st0;
			rev_blocks += blocks;
			CHECK(S[k].reverse && TRANSPORT != k && n_reversed() == 1u,
			      "stem %u: 64 strokes later it is no longer the reversed stem", k);
		}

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
	printf("    one stem reversed, 256 strokes and 8 holds under the hand: %u of %u blocks "
	       "stalled\n", (unsigned)rev_stalled, (unsigned)rev_blocks);
	CHECK(rev_stalled * 100u <= rev_blocks,
	      "with one stem reversed %u of %u blocks under the hand stalled -- more than "
	      "one in a hundred: the reversed stem is not being fed in the direction the "
	      "hand is taking it", (unsigned)rev_stalled, (unsigned)rev_blocks);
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
		(void)st_scr_xport_block(x, cmd, normal, ST_SCR_CAP_FREE, ST_SCR_RUNWAY_FREE);
	}
}
static uint32_t with_seq(uint32_t cmd, uint32_t seq)
{
	return (cmd & 0xFFu) | ((seq & 0xFFu) << ST_SCR_CMD_SEQ_SHIFT);
}

/* One block of the engine, free of storage; returns the signed velocity. */
static int32_t env_blk(st_scr_xport_t *x, uint32_t cmd, uint32_t normal)
{
	return st_scr_xport_block(x, cmd, normal, ST_SCR_CAP_FREE, ST_SCR_RUNWAY_FREE)
	       ? x->v_q16 : (int32_t)normal;
}

static void case_envelope(void)
{
	st_scr_xport_t x, y;
	uint32_t i, b, bad = 0u, seq = 0u;
	int64_t pos;
	static const uint32_t cmds[] = { CMD_BACK, CMD_FWD, CMD_REST, CMD_BAKS, CMD_FWDS, 0u };

	CASE("the programmed stroke (st75): a press is one flick -- a fixed piece of tape, "
	     "a fixed shape, a cut -- whatever the pitch and however long the press; its "
	     "return is the same tape back; at rest the fader is shut; held on it drags, "
	     "then scrubs; release is the song again");

	st_scr_xport_reset(&x);
	CHECK(!st_scr_xport_block(&x, 0u, ST_RS_ONE, ST_SCR_CAP_FREE, ST_SCR_RUNWAY_FREE) &&
	      !x.active && x.gain_q8 == ST_SCR_GAIN_OPEN,
	      "no command, no hand, and the fader open");

	/* ---- THE FLICK IS THE TABLE: both ways, at every pitch, whether the
	 * rocker is held for one block or for all of it. */
	{
		static const int halves[] = { -12, -7, 0, 3, 5 };
		static const uint32_t held[] = { 1u, 3u, 8u, 20u };
		uint32_t h, d, k;

		for (h = 0; h < 5u; h++) {
			const uint32_t nrm = rate_for_half(halves[h]);

			for (d = 0; d < 2u; d++) {
				for (k = 0; k < 4u; k++) {
					const uint32_t cmd = with_seq(d ? CMD_BACK : CMD_FWD, 1u);
					uint32_t off = 0u, cut = 0u;

					st_scr_xport_reset(&x);
					pos = 0;
					for (b = 0; b < 24u; b++) {
						const int32_t v = env_blk(&x, (b < held[k]) ? cmd
									  : with_seq(CMD_REST, 1u), nrm);
						const int32_t want = (b < ST_SCR_FLICK_BLOCKS)
							? (int32_t)st_scr_flick_frames[b] * 256 : 0;
						const uint32_t gain = (b < ST_SCR_FLICK_BLOCKS)
							? st_scr_flick_gain[b] : 0u;

						pos += v;
						if (v != (d ? -want : want)) {
							off++;
						}
						if (x.gain_q8 != gain) {
							cut++;
						}
					}
					if (off || cut ||
					    pos != (d ? -1 : 1) * (int64_t)ST_SCR_FLICK_FRAMES * 256) {
						bad++;
						if (bad <= 3u) {
							printf("    pitch %+d dir %u held %u: %u blocks "
							       "off the table, %u gains off, moved "
							       "%lld\n", halves[h], (unsigned)d,
							       (unsigned)held[k], (unsigned)off,
							       (unsigned)cut, (long long)(pos / 256));
						}
					}
				}
			}
		}
		CHECK(bad == 0u, "%u of 40 presses (5 pitches, 2 directions, 4 lengths) were not "
		      "the flick as written: %u frames, the table's shape, the table's cut",
		      (unsigned)bad, (unsigned)ST_SCR_FLICK_FRAMES);
	}
	/* the shape itself: up to the resampler's limit and down to nothing,
	 * and the fader shuts WHILE the record is still moving */
	{
		uint32_t peak = 0u, peak_at = 0u, shut_at = ST_SCR_FLICK_BLOCKS;

		for (b = 0; b < ST_SCR_FLICK_BLOCKS; b++) {
			if (st_scr_flick_frames[b] > peak) {
				peak = st_scr_flick_frames[b];
				peak_at = b;
			}
			if (st_scr_flick_gain[b] == 0u && shut_at == ST_SCR_FLICK_BLOCKS) {
				shut_at = b;
			}
		}
		CHECK(peak * 256u > ST_SCR_SUSTAIN_Q16 && peak * 256u <= ST_RS_RATE_MAX && peak_at <= 2u,
		      "the flick peaks at %u frames a block in block %u: faster than the scrub, "
		      "inside the resampler, and early", (unsigned)peak, (unsigned)peak_at);
		CHECK(st_scr_flick_frames[ST_SCR_FLICK_BLOCKS - 1u] * 8u < peak,
		      "it runs down to under an eighth of its peak");
		CHECK(shut_at >= 3u && shut_at < ST_SCR_FLICK_BLOCKS - 1u &&
		      st_scr_flick_frames[shut_at] >= 64u && st_scr_flick_gain[0] == ST_SCR_GAIN_OPEN,
		      "the fader opens with the stroke and shuts in block %u, the record still "
		      "doing %u frames a block: a cut, not a fade to a standstill",
		      (unsigned)shut_at, (unsigned)st_scr_flick_frames[shut_at]);
	}

	/* ---- THE RETURN IS THE SAME TAPE. Forty alternating taps of every
	 * length from one block up, with and without a rest between. */
	bad = 0u;
	for (i = 1u; i <= 30u; i++) {
		st_scr_xport_reset(&x);
		pos = 0;
		seq = 0u;
		for (b = 0; b < 40u; b++) {
			const uint32_t cmd = with_seq((b & 1u) ? CMD_BACK : CMD_FWD, ++seq);
			uint32_t k;
			int64_t before = pos;

			for (k = 0; k < ST_SCR_FLICK_BLOCKS + i; k++) {
				pos += env_blk(&x, (k < i) ? cmd : with_seq(CMD_REST, seq), ST_RS_ONE);
			}
			if (pos - before != ((b & 1u) ? -1 : 1) * (int64_t)ST_SCR_FLICK_FRAMES * 256 ||
			    x.v_q16 != 0 || x.gain_q8 != 0u) {
				bad++;
			}
		}
		if (pos != 0) {
			bad++;
		}
	}
	CHECK(bad == 0u, "%u alternating taps did not each move one fragment and bring the "
	      "record back to the frame it started on, at rest, fader shut", (unsigned)bad);

	/* ---- AT REST: exactly still, and silent. */
	st_scr_xport_reset(&x);
	(void)env_blk(&x, with_seq(CMD_FWD, 1u), ST_RS_ONE);
	bad = 0u;
	for (b = 0; b < 2000u; b++) {
		const int32_t v = env_blk(&x, with_seq(CMD_REST, 1u), ST_RS_ONE);

		if (b >= ST_SCR_FLICK_BLOCKS && (v != 0 || x.gain_q8 != 0u || !x.active)) {
			bad++;
		}
	}
	CHECK(bad == 0u, "at rest for ten seconds the record moved or the fader opened on %u "
	      "blocks", (unsigned)bad);

	/* ---- THE SAME DIRECTION AGAIN IS A NEW FLICK. */
	st_scr_xport_reset(&x);
	pos = 0;
	for (b = 0; b < 12u; b++) {
		pos += env_blk(&x, with_seq(CMD_FWD, 1u), ST_RS_ONE);
	}
	pos += env_blk(&x, with_seq(CMD_FWD, 2u), ST_RS_ONE);
	CHECK(x.struck && x.v_q16 == (int32_t)st_scr_flick_frames[0] * 256 &&
	      x.gain_q8 == ST_SCR_GAIN_OPEN,
	      "the same direction pressed again is a new stroke: thrown again from its first "
	      "block (%d)", (int)x.v_q16);
	for (b = 0; b < 12u; b++) {
		pos += env_blk(&x, with_seq(CMD_FWD, 2u), ST_RS_ONE);
	}
	CHECK(pos == 2 * (int64_t)ST_SCR_FLICK_FRAMES * 256,
	      "two flicks the same way are two fragments (%lld frames)", (long long)(pos / 256));

	/* ---- A PRESS THE OTHER WAY IN THE MIDDLE OF ONE: the new stroke, at
	 * once, never above the resampler's limit. */
	st_scr_xport_reset(&x);
	(void)env_blk(&x, with_seq(CMD_FWD, 1u), ST_RS_ONE);
	(void)env_blk(&x, with_seq(CMD_FWD, 1u), ST_RS_ONE);
	(void)env_blk(&x, with_seq(CMD_BACK, 2u), ST_RS_ONE);
	CHECK(x.struck && x.v_q16 == -(int32_t)st_scr_flick_frames[0] * 256,
	      "a press the other way mid-flick throws the new stroke (%d)", (int)x.v_q16);

	/* ---- HELD ON: nothing, then the drag, then the scrub. */
	{
		uint32_t d;

		for (d = 0; d < 2u; d++) {
			const int sg = d ? -1 : 1;
			uint32_t moved_early = 0u, drag_from = 0u, steps = 0u, climb = 0u;
			int32_t prev = 0;
			bool prep = false, prep_early = false;

			st_scr_xport_reset(&x);
			for (b = 0; b < 141u; b++) {
				const int32_t v = env_blk(&x, with_seq(d ? CMD_BACK : CMD_FWD, 1u),
							  ST_RS_ONE);

				if (b >= ST_SCR_FLICK_BLOCKS && v != 0 && drag_from == 0u) {
					drag_from = b;
				}
				if (b >= ST_SCR_FLICK_BLOCKS && b < ST_SCR_DRAG_AFTER_BLOCKS && v != 0) {
					moved_early++;
				}
				if (drag_from != 0u && (v != sg * (int32_t)ST_SCR_DRAG_Q16 ||
							x.gain_q8 != ST_SCR_GAIN_OPEN)) {
					steps++;
				}
				if (st_scr_follows(&x) && drag_from == 0u) {
					prep = true;
					if (b + ST_SCR_DRAG_PREP_BLOCKS + 1u < ST_SCR_DRAG_AFTER_BLOCKS) {
						prep_early = true;
					}
				}
			}
			CHECK(moved_early == 0u && drag_from == ST_SCR_DRAG_AFTER_BLOCKS && steps == 0u,
			      "%s held: the drag began at block %u (want %u, %u ms after the "
			      "press), the record moved on %u blocks before it, and %u blocks of "
			      "it were not the drag's speed with the fader open",
			      d ? "backward" : "forward", (unsigned)drag_from,
			      (unsigned)ST_SCR_DRAG_AFTER_BLOCKS,
			      (unsigned)(ST_SCR_DRAG_AFTER_BLOCKS * 16u / 3u),
			      (unsigned)moved_early, (unsigned)steps);
			CHECK(prep && !prep_early && st_scr_want_dir(&x) == sg,
			      "%s held: storage is told the drag is coming %u blocks before it "
			      "and no sooner", d ? "backward" : "forward",
			      (unsigned)ST_SCR_DRAG_PREP_BLOCKS);
			/* the scrub */
			prev = x.v_q16;
			steps = 0u;
			for (b = 0; b < 40u; b++) {
				const int32_t v = env_blk(&x, with_seq(d ? CMD_BAKS : CMD_FWDS, 1u),
							  ST_RS_ONE);
				const int32_t dv = (v > prev) ? (v - prev) : (prev - v);

				if (v * sg < prev * sg || x.gain_q8 != ST_SCR_GAIN_OPEN) {
					steps++;      /* it never slows on the way, or cuts */
				}
				if (d && dv > (int32_t)ST_SCR_SCRUB_SLEW_Q16) {
					steps++;      /* backward: a climb, no step */
				}
				if (v != sg * (int32_t)ST_SCR_SUSTAIN_Q16) {
					climb++;
				}
				prev = v;
			}
			CHECK(steps == 0u && prev == sg * (int32_t)ST_SCR_SUSTAIN_Q16 &&
			      (d ? (climb >= 16u && climb <= 32u) : (climb == 0u)),
			      "%s scrub: %u blocks to the sustained speed (%s), %u bad steps, "
			      "ending at %d", d ? "backward" : "forward", (unsigned)climb,
			      d ? "a climb of 16..32" : "forward steps in at once, as st73's did",
			      (unsigned)steps, (int)prev);
			/* the rocker comes up: still, and shut, in one block */
			(void)env_blk(&x, with_seq(CMD_REST, 1u), ST_RS_ONE);
			CHECK(x.v_q16 == 0 && x.gain_q8 == 0u && !st_scr_follows(&x),
			      "%s scrub, rocker up: the record stops and the fader shuts in one "
			      "block (%d)", d ? "backward" : "forward", (int)x.v_q16);
			/* FUNCTION comes up: the song, fader open, within three blocks */
			for (b = 0; b < 8u && x.active; b++) {
				(void)env_blk(&x, 0u, ST_RS_ONE);
				if (x.gain_q8 != ST_SCR_GAIN_OPEN) {
					steps++;
				}
			}
			CHECK(!x.active && b <= 3u && steps == 0u,
			      "release took %u blocks with the fader open from the first",
			      (unsigned)b);
		}
	}
	/* release straight out of a flick at full speed backward */
	st_scr_xport_reset(&x);
	(void)env_blk(&x, with_seq(CMD_BACK, 1u), ST_RS_ONE);
	(void)env_blk(&x, with_seq(CMD_BACK, 1u), ST_RS_ONE);
	for (b = 0; b < 8u && x.active; b++) {
		(void)env_blk(&x, 0u, rate_for_half(5));
	}
	CHECK(!x.active && b <= 3u, "release from the fastest backward block took %u blocks",
	      (unsigned)b);

	/* ---- ALTERNATING NEVER BECOMES A DRAG OR A SCRUB. */
	st_scr_xport_reset(&x);
	bad = 0u;
	seq = 0u;
	for (i = 0; i < 400u; i++) {
		const uint32_t cmd = with_seq((i & 1u) ? CMD_BACK : CMD_FWD, ++seq);

		for (b = 0; b < 20u; b++) {
			(void)env_blk(&x, cmd, ST_RS_ONE);
			if (x.mode == (uint8_t)ST_SCR_MODE_DRAG || x.mode == (uint8_t)ST_SCR_MODE_SCRUB) {
				bad++;
			}
		}
	}
	CHECK(bad == 0u, "alternating 107 ms presses for 43 s dragged or scrubbed on %u blocks",
	      (unsigned)bad);

	/* ---- FORWARD AND BACKWARD ARE THE SAME CODE WITH THE SIGN CHANGED,
	 * and no command sequence takes the velocity past the resampler. */
	st_scr_xport_reset(&x);
	st_scr_xport_reset(&y);
	bad = 0u;
	seq = 0u;
	{
		uint32_t r = 12345u, vmax = 0u, c = 0u, m = 0u, hold = 0u;

		for (i = 0; i < 20000u; i++) {
			if (hold == 0u) {
				r = r * 1664525u + 1013904223u;
				c = cmds[(r >> 16) % 6u];
				hold = 1u + ((r >> 8) % 60u);
				seq++;
				m = c;
				if (c & ST_SCR_CMD_FWD) {
					m = (c & ~ST_SCR_CMD_FWD) | ST_SCR_CMD_BACK;
				} else if (c & ST_SCR_CMD_BACK) {
					m = (c & ~ST_SCR_CMD_BACK) | ST_SCR_CMD_FWD;
				}
			}
			hold--;
			{
				const bool ax = st_scr_xport_block(&x, c ? with_seq(c, seq) : 0u,
						ST_RS_ONE, ST_SCR_CAP_FREE, ST_SCR_RUNWAY_FREE);
				const bool ay = st_scr_xport_block(&y, m ? with_seq(m, seq) : 0u,
						ST_RS_ONE, ST_SCR_CAP_FREE, ST_SCR_RUNWAY_FREE);
				const uint32_t mag = (uint32_t)(x.v_q16 < 0 ? -x.v_q16 : x.v_q16);

				/* (letting go is the song's own forward rate for
				 * both, and takes longer from a backward speed:
				 * that part is not a mirror and is not compared) */
				if (c != 0u && ax && ay &&
				    (x.gain_q8 != y.gain_q8 || x.mode != y.mode)) {
					bad++;
				}
				if (c != 0u && (!ax || !ay)) {
					bad++;
				}
				/* the hand's part mirrors; the song's own rate, on
				 * the way out, is forward for both */
				/* ...and the scrub is the one place they differ by
				 * design: forward steps in, backward climbs */
				if (ax && c != 0u && x.mode != (uint8_t)ST_SCR_MODE_SCRUB &&
				    x.v_q16 != -y.v_q16) {
					bad++;
				}
				if (ax && mag > vmax) {
					vmax = mag;
				}
				if (x.gain_q8 > ST_SCR_GAIN_OPEN) {
					bad++;
				}
			}
		}
		CHECK(bad == 0u, "on %u of 20000 random blocks forward and backward were not "
		      "mirror images", (unsigned)bad);
		CHECK(vmax <= ST_RS_RATE_MAX && vmax == FLICK_PEAK_Q16,
		      "the largest velocity was %u; the flick's peak is %u and the resampler's "
		      "limit %u", (unsigned)vmax, FLICK_PEAK_Q16, (unsigned)ST_RS_RATE_MAX);
	}

	/* ---- A FLICK WAITS FOR ITS TAPE, AND NOT FOR EVER. */
	st_scr_xport_reset(&x);
	for (b = 0; b < 5u; b++) {
		(void)st_scr_xport_block(&x, with_seq(CMD_FWD, 1u), ST_RS_ONE, ST_SCR_CAP_FREE,
					 ST_SCR_FLICK_FRAMES - 1u);
		CHECK(x.v_q16 == 0 && x.gain_q8 == 0u && x.mode == (uint8_t)ST_SCR_MODE_WAIT,
		      "block %u without the fragment in hand: waiting, still and shut (v=%d)",
		      (unsigned)b, (int)x.v_q16);
	}
	(void)st_scr_xport_block(&x, with_seq(CMD_FWD, 1u), ST_RS_ONE, ST_RS_ONE / 4u,
				 ST_SCR_FLICK_FRAMES);
	CHECK(x.v_q16 == (int32_t)st_scr_flick_frames[0] * 256 && x.covered && !x.governed,
	      "the fragment arrives: thrown on that block, as written, and storage has no "
	      "say in it (v=%d governed=%d)", (int)x.v_q16, (int)x.governed);
	st_scr_xport_reset(&x);
	for (b = 0; b < 40u; b++) {
		(void)st_scr_xport_block(&x, with_seq(CMD_BACK, 1u), ST_RS_ONE, ST_RS_ONE / 2u, 100u);
		if (x.v_q16 != 0) {
			break;
		}
	}
	CHECK(b == ST_SCR_FLICK_WAIT_BLOCKS && !x.covered && x.governed &&
	      x.v_q16 == -(int32_t)(ST_RS_ONE / 2u),
	      "tape that never arrives: thrown anyway after %u blocks (want %u), and then the "
	      "governor's cap is the speed (v=%d)", (unsigned)b,
	      (unsigned)ST_SCR_FLICK_WAIT_BLOCKS, (int)x.v_q16);
	/* the cap: on a drag and a scrub always; never below the crawl */
	st_scr_xport_reset(&x);
	env_run(&x, with_seq(CMD_FWD, 1u), ST_SCR_DRAG_AFTER_BLOCKS + 2u, ST_RS_ONE);
	(void)st_scr_xport_block(&x, with_seq(CMD_FWD, 1u), ST_RS_ONE, ST_RS_ONE / 2u,
				 ST_SCR_RUNWAY_FREE);
	CHECK(x.governed && x.v_q16 == (int32_t)(ST_RS_ONE / 2u),
	      "a drag under a cap of 0.5: governed, at the cap, at once (%d)", (int)x.v_q16);
	(void)st_scr_xport_block(&x, with_seq(CMD_FWDS, 1u), ST_RS_ONE, 0u, ST_SCR_RUNWAY_FREE);
	CHECK(x.governed && x.v_q16 == (int32_t)ST_SCR_CRAWL_Q16,
	      "a cap of nothing still lets the record crawl (%d): the transport's own "
	      "starvation policy has to be reachable", (int)x.v_q16);
	(void)st_scr_xport_block(&x, with_seq(CMD_FWDS, 1u), ST_RS_ONE, ST_SCR_CAP_FREE,
				 ST_SCR_RUNWAY_FREE);
	CHECK(!x.governed && x.v_q16 == (int32_t)ST_SCR_SUSTAIN_Q16,
	      "the cap lifted: the scrub's speed, at once (%d)", (int)x.v_q16);

	/* ---- THE GOVERNOR'S DIRECTION outlives the rocker for a flick. */
	st_scr_xport_reset(&x);
	(void)env_blk(&x, with_seq(CMD_BACK, 1u), ST_RS_ONE);
	CHECK(st_scr_gov_dir(&x, with_seq(CMD_REST, 1u)) == -1 &&
	      st_scr_gov_dir(&x, with_seq(CMD_FWD, 2u)) == 1 && st_scr_gov_dir(&x, 0u) == 0,
	      "a flick still running with the rocker up is measured in its own direction");
	env_run(&x, with_seq(CMD_REST, 1u), ST_SCR_FLICK_BLOCKS, ST_RS_ONE);
	CHECK(st_scr_gov_dir(&x, with_seq(CMD_REST, 1u)) == 0, "and at rest in none");

	/* ---- THE FADER'S FOLD. */
	{
		int32_t m0 = 77, md = 0, mv = 200;

		st_scr_fader_fold(&m0, &md, &mv, ST_SCR_GAIN_OPEN, ST_SCR_GAIN_OPEN);
		CHECK(m0 == 77 && md == 0 && mv == 200, "fader open at both ends: nothing touched");
		st_scr_fader_fold(&m0, &md, &mv, ST_SCR_GAIN_OPEN, 0u);
		CHECK(m0 == 200 && md == -200 && mv == 0,
		      "the cut: from the master's level to nothing across the block (%d %d %d)",
		      (int)m0, (int)md, (int)mv);
		m0 = 0; md = 0; mv = 200;
		st_scr_fader_fold(&m0, &md, &mv, 0u, 0u);
		CHECK(md == 0 && mv == 0, "shut at both ends: silence");
		m0 = 100; md = 50; mv = 150;      /* the master itself ramping 100 -> 150 */
		st_scr_fader_fold(&m0, &md, &mv, 0u, ST_SCR_GAIN_OPEN);
		CHECK(m0 == 0 && md == 150 && mv == 150,
		      "opening over a master that is itself moving ends on the master's level "
		      "(%d %d %d)", (int)m0, (int)md, (int)mv);
	}
	/* the two bits st_transport.h restates are the ones it means */
	CHECK(ST_XPORT_CMD_ON == ST_SCR_CMD_ON && ST_XPORT_CMD_SCRUB == ST_SCR_CMD_SCRUB,
	      "st_transport.h's copy of the command bits");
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
	CHECK(st_xport_gov_cap(&g, 2u * batch, 9000u, 1, REFILL) >= ST_SCR_SUSTAIN_Q16,
	      "two batches in hand: a stroke may go at its peak");
	st_xport_gov_reset(&g);
	CHECK(st_xport_gov_cap(&g, 1792u, 9000u, -1, REFILL) >= ST_SCR_SUSTAIN_Q16,
	      "1792 frames in hand is the peak");
	st_xport_gov_reset(&g);
	cap = st_xport_gov_cap(&g, batch, 9000u, 1, REFILL);
	CHECK(cap >= ST_SCR_SUSTAIN_Q16,
	      "one batch in hand, the next just asked for: at or above the sustained "
	      "limit (%u)", (unsigned)cap);
	/* st74: the centred ring's pairs. One pair in hand and the next just
	 * asked for is still above a stroke's speed; and near the edge the
	 * record may use four fifths of what is left, never all of it. */
	st_xport_gov_reset(&g);
	cap = st_xport_gov_cap(&g, ST11_FRAMES_PER_SECTOR * ST_XPORT_SCR_RUN, 9000u, 1,
			       ST_XPORT_SCR_RUN);
	CHECK(cap >= ST_SCR_DRAG_Q16, "one PAIR in hand, the next just asked for: a "
	      "drag is not slowed (%u, a drag is %u)", (unsigned)cap,
	      (unsigned)ST_SCR_DRAG_Q16);
	for (r = 1u; r <= 2u * batch; r += 7u) {
		st_xport_gov_reset(&g);
		for (age = 0u; age < 12u; age++) {
			cap = st_xport_gov_cap(&g, r, 4242u, 1, ST_XPORT_SCR_RUN);
			if ((((uint64_t)cap * BLK_FRAMES) >> 16) * 5u > (uint64_t)r * 4u) {
				over++;
			}
		}
	}
	CHECK(over == 0u, "with pairs the cap let the record use more than four fifths "
	      "of its runway in a block %u times", (unsigned)over);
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
