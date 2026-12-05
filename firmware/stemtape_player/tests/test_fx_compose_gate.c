/*
 * test_fx_compose_gate.c -- FX, LOOP, REVERSE, PITCH AND VOLUME ON THE SAME
 * BUTTONS (st69, rebuilt on the production pass in st70).
 *
 * The question this answers: whatever else is going on -- a loop, a reversed
 * stem, the FX overlay open or shut -- does every press do exactly ONE thing,
 * and the thing the player meant?
 *
 * WHAT IS REAL AND WHAT IS MODELLED.
 *
 *   REAL PRODUCTION CODE, linked or included unchanged:
 *     st_ctl_pass.h    THE CONTROL PASS ITSELF -- the same function main.c's
 *                      loop calls: which module runs when, and which output
 *                      feeds which input (st70; until then this file carried
 *                      a transcription of it, and the transcription is how
 *                      reverse stayed unreachable in FX mode with this gate
 *                      green)
 *     st_fx_ctl.c      the overlay: chord, scope, target, momentary, latch,
 *                      parameter
 *     st_ctl.c         the loop / track / reverse dispatcher
 *     st_loop.c        the loop engine it drives
 *     st_ladder.c      the PLAY + Track rail decode -- BOTH instances
 *     st_vol_route.h   who a Volume press belongs to, and the master step
 *     st_vol_ladder.h  the AIN1 band decode
 *     st_led_mvp.c     the LED frame the device would draw
 *
 *   TRANSCRIBED from main.c, after the pass returns (pinned by the wiring
 *   check, J-6): an unconsumed FUNCTION hold takes main.c's FUNCTION branch,
 *   which `continue`s before master volume and the rocker and sleeps 25 ms
 *   rather than 8 -- so every FUNCTION gesture here is decoded at the slower
 *   cadence the device really decodes it at.
 *
 *   MODELLED: the two ADC rails and the FUNCTION pin, one reading per pass.
 *   Readings are the measured band centres; edges are instantaneous.
 *   test_vol_route_gate.c is where edges that dwell in a neighbouring band
 *   are tested.
 *
 *   NOT HERE: audio. An active effect is a bit in a mask and a reverse is a
 *   toggle request, not a sound. test_fx_gate.c checks what the rack does
 *   with that mask; test_compose_audio_gate.c carries a reverse toggle made
 *   here into the real transport and listens to it.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "st_ctl.h"
#include "st_ctl_pass.h"
#include "st_fx_ctl.h"
#include "st_beat_phase.h"
#include "st_ladder.h"
#include "st_led_mvp.h"
#include "st_loop.h"
#include "st_vol_ladder.h"
#include "st_vol_route.h"

static int g_checks, g_failures, g_cases;

#define CHECK(cond, ...)                                                       \
	do {                                                                   \
		g_checks++;                                                    \
		if (!(cond)) {                                                 \
			g_failures++;                                          \
			printf("  FAIL %s:%d: ", __FILE__, __LINE__);          \
			printf(__VA_ARGS__);                                   \
			printf("\n");                                          \
		}                                                              \
	} while (0)

#define CASE(name)                                                             \
	do {                                                                   \
		g_cases++;                                                     \
		printf("case %d: %s\n", g_cases, (name));                      \
	} while (0)

/* AIN1 (st_vol_ladder.h) */
#define A_IDLE   5
#define A_RDOWN  404
#define A_VDOWN  737
#define A_RUP    1220
#define A_VUP    1825
#define A_BOTH   2024
/* AIN0 (st_ladder.c's measured bands, centres) */
#define T_IDLE   0
#define T_1      205
#define T_2      400
#define T_3      727
#define T_13     868      /* Track 1 + Track 3 */
#define T_4      1213
#define T_PLAY   1813

/*
 * AIN0 FOR THE BUTTONS PHYSICALLY DOWN (st71). One ladder, one voltage: a
 * finger on Track 3 and another on PLAY is not "PLAY" (1813), it is their
 * conductances in parallel. Until st71 this gate pressed PLAY over a held
 * Track by writing 1813 -- a reading the device cannot produce with a Track
 * down -- and so never noticed that the decoder threw the Track away.
 *
 * Track-only sets are the MEASURED centres (docs/ladder-measured.json).
 * Sets that include PLAY are that file's fitted model, V = F*G/(1+G) with
 * each button's conductance taken from its own measured reading.
 */
static int rail0(uint8_t mask, bool play)
{
	static const int meas[16] = { 0, 205, 400, 570, 727, 868, 993, 1104,
				      1213, 1309, 1396, 1480, 1559, 1628, 1695, 1755 };
	const double F = 3636.0;
	double g;

	mask &= 0xFu;
	if (!play) {
		return meas[mask];
	}
	g = 1813.0 / (F - 1813.0);
	if (mask != 0u) {
		g += (double)meas[mask] / (F - (double)meas[mask]);
	}
	return (int)(F * g / (1.0 + g) + 0.5);
}

#define PASS_MS    8u
#define PASS_FN_MS 25u     /* main.c's FUNCTION branch: k_msleep(25) */
#define FPB     30733u
#define SONG    (FPB * 4u * 400u)

typedef struct {
	st_vol_route_t vr;
	st_fx_ctl_t    fx;
	st_fx_out_t    fxo;
	st_ctl_t       ctl;
	st_ctl_out_t   co;
	st_scr_ctl_t   scr;          /* st72: master scratch's gesture */
	st_scr_out_t   so;
	int            scr_engages, scr_releases, scr_turns, scr_scrubs, scr_conflicts;
	int            scr_session_passes;
	st_ladder_t    fxlad;        /* the overlay's own ladder */
	uint32_t       now;
	uint32_t       frame;
	uint32_t       play;         /* the playhead as the audio thread publishes it:
				      * `frame`, wrapped inside a running loop */
	int            ain1, ain0;
	bool           fn;
	/* what happened, accumulated */
	int            master_steps, master_events;
	int            resizes, loop_enters, loop_latches, loop_exits;
	int            play_taps, reverse_toggles;
	uint8_t        reversed;     /* the toggles, applied as the audio thread
				      * applies them: at most one stem reversed */
	int            fn_taps;
	/* main.c's FUNCTION branch, the part a gesture could leak into */
	bool           fnb_open;     /* press_start >= 0 */
	uint32_t       fnb_start;
	bool           combo_seen;
	int            bj_cand, bj_cnt;
	enum vol_btn   cp_cand;
	int            cp_cnt;
	int            legacy_chops;      /* loop-chop commits (FUNCTION + Vol/rocker) */
	int            legacy_tap_tempo;  /* FUNCTION releases read as a tap-tempo tap */
	int            legacy_bank_jumps; /* FUNCTION + Track bank commits (inert with a
					   * stem song: no storage, no audio) */
	int            pitch_up, pitch_down;
	int            opens, closes, target_changes;
	int            target_acks;      /* st73/st74: target statements acknowledged
					  * -- holds and walks, NOT the entry */
	int            target_ack_stem;  /* ... the stem the last one named */
	bool           target_ack_all;   /* ... or that it named the master */
	int            entry_acks;       /* st74: overlay openings acknowledged */
	bool           entry_ack_all;    /* ... on the master */
	uint32_t       ack_pass_ms;      /* st74: when the last statement was made */
	int            exit_acks;        /* st75: overlay closings acknowledged */
	/* main.c's capture, as led_service() is given it: s_fx_ack_live,
	 * s_fx_ack_all, s_fx_ack_stem, s_fx_ack_ms0 */
	bool           ack_live, ack_all;
	uint8_t        ack_stem;
	uint32_t       ack_ms0;
	bool           ack_btn_down;     /* ... and whether a Track was down then */
	int            macro_steps[ST_FX_COUNT];
	uint8_t        solo_seen;    /* any Track bit that reached the mixer */
	/* per-pass observation hooks */
	uint8_t        watch;        /* effect bits being watched */
	int            watch_dropouts; /* passes a watched effect was not active */
} rig_t;

static void rig_init(rig_t *r)
{
	memset(r, 0, sizeof(*r));
	st_vol_route_reset(&r->vr);
	st_fx_ctl_reset(&r->fx);
	st_ctl_reset(&r->ctl);
	st_scr_ctl_reset(&r->scr);
	st_ladder_reset(&r->fxlad);
	r->frame = 1000000u;
	r->play = r->frame;
	r->ain1 = A_IDLE;
	r->ain0 = T_IDLE;
	r->cp_cand = VOL_NONE;
}

/* ONE control pass: the production one. */
static void pass(rig_t *r)
{
	const st_ctl_pass_t p = {
		.fx_ladder = &r->fxlad, .vol = &r->vr, .fx = &r->fx, .fxo = &r->fxo,
		.ctl = &r->ctl, .co = &r->co, .scr = &r->scr, .so = &r->so,
	};
	const int st_vol_raw = r->ain1;
	st_ctl_pass_in_t pi;
	enum vol_btn st_vraw;
	bool fn_branch;
	bool fn_fast = false;        /* st72: this FUNCTION-branch pass sleeps 8 ms */
	unsigned e;

	st_ctl_pass_ladder(&p, r->ain0);

	memset(&pi, 0, sizeof(pi));
	pi.trk_raw         = r->ain0;
	pi.vraw            = st_vol_decode(st_vol_raw);
	pi.function_down   = r->fn;
	pi.now_ms          = r->now;
	pi.stem_song       = true;
	pi.playing         = true;
	pi.song_frame      = r->frame;
	pi.song_frames     = SONG;
	pi.frames_per_beat = FPB;
	st_vraw = st_ctl_pass_route(&p, &pi);

	if (r->co.loop_resize)    r->resizes++;
	if (r->co.loop_enter)     r->loop_enters++;
	if (r->co.loop_latch)     r->loop_latches++;
	if (r->co.loop_exit)      r->loop_exits++;
	if (r->co.play_tap)       r->play_taps++;
	if (r->co.fn_tap)         r->fn_taps++;
	if (r->co.reverse_toggle) {
		const uint8_t bit = (uint8_t)(1u << (r->co.reverse_track & 3u));

		/* stem_audio_block(): a toggle on a forward stem reverses it
		 * and returns any other to the master; on the reversed stem it
		 * releases it. */
		r->reverse_toggles++;
		r->reversed = (r->reversed & bit) ? 0u : bit;
	}
	r->solo_seen |= r->co.track_mask;

	if (r->so.engaged)         r->scr_engages++;
	if (r->so.released)        r->scr_releases++;
	if (r->so.turned)          r->scr_turns++;
	if (r->so.scrub_edge)      r->scr_scrubs++;
	if (r->so.conflict)        r->scr_conflicts++;
	if (r->so.session)         r->scr_session_passes++;

	if (r->fxo.opened)         r->opens++;
	if (r->fxo.closed)         r->closes++;
	if (r->fxo.target_changed) r->target_changes++;
	/* main.c: the acknowledgement's capture */
	if (r->fxo.target_ack || r->fxo.exit_ack) {
#ifdef FCG_EXIT_ACK_ONE_LED   /* mutation: leaving is flashed on the target's LED */
		r->ack_all  = r->fxo.scope == ST_FX_SCOPE_GLOBAL;
#else
		r->ack_all  = r->fxo.exit_ack || r->fxo.scope == ST_FX_SCOPE_GLOBAL;
#endif
		r->ack_stem = r->fxo.target_stem;
		r->ack_ms0  = r->now;
		r->ack_live = true;
	}
	if (r->fxo.exit_ack) {
		r->exit_acks++;
	}
	if (r->fxo.target_ack && r->fxo.opened) {
		r->entry_acks++;
		r->entry_ack_all = r->fxo.scope == ST_FX_SCOPE_GLOBAL;
	} else if (r->fxo.target_ack) {
		r->target_acks++;
		r->target_ack_stem = (int)r->fxo.target_stem;
		r->target_ack_all  = r->fxo.scope == ST_FX_SCOPE_GLOBAL;
		r->ack_pass_ms     = r->now;
		r->ack_btn_down    = st_ladder_mask(&r->fxlad) != 0u;
	}
	for (e = 0; e < ST_FX_COUNT; e++) {
		if ((r->fxo.macro_stepped & ST_FX_BIT(e)) != 0u) {
			r->macro_steps[e]++;
		}
	}
	if ((r->fxo.active_mask & r->watch) != r->watch) {
		r->watch_dropouts++;
	}

	/* main.c's FUNCTION branch: an unconsumed FUNCTION hold `continue`s the
	 * pass before master volume and the rocker are serviced at all, and
	 * sleeps 25 ms. */
	fn_branch = r->fn && !r->co.function_consumed;
	if (fn_branch) {
		/* TRANSCRIBED from main.c's FUNCTION branch: only its commit
		 * counters and the flag that spends the press. */
		if (!r->fnb_open) {
			r->fnb_open = true;
			r->fnb_start = r->now;
		}
#ifndef FXC_FN_NOT_SPENT
		if (r->fxo.function_consumed) {
			r->combo_seen = true;          /* st70 */
		}
#endif
#ifndef FXC_SCR_NOT_SPENT
		if (r->so.session) {
			/* st72: a hand on the tape. The press is spent, the
			 * rest of the branch does not run, and the pass
			 * sleeps 8 ms. */
			r->combo_seen = true;
			fn_fast = true;
		} else
#endif
		if (r->ain0 > 1600) {
			r->combo_seen = true;          /* FUNCTION + PLAY */
		} else if (r->ain0 >= 110 && r->ain0 < 1500) {
			if (r->ain0 == r->bj_cand) {
				r->bj_cnt++;
			} else {
				r->bj_cand = r->ain0;
				r->bj_cnt = 1;
			}
			if (r->bj_cnt == 3) {
				r->combo_seen = true;
				r->legacy_bank_jumps++;
			}
		} else {
			r->bj_cand = 0;
			r->bj_cnt = 0;
			if (st_vraw == VOL_BOTH || st_vraw == VOL_NONE) {
				r->cp_cand = VOL_NONE;
				r->cp_cnt = 0;
			} else {
				if (st_vraw == r->cp_cand) {
					r->cp_cnt++;
				} else {
					r->cp_cand = st_vraw;
					r->cp_cnt = 1;
				}
				if (r->cp_cnt == 3) {
					r->combo_seen = true;
					r->legacy_chops++;
				}
			}
			/* st72: the branch's idle tail -- FUNCTION alone over a
			 * playing stem song -- sleeps 8 ms, not 25. */
			if (!r->combo_seen && st_vraw == VOL_NONE) {
				fn_fast = true;
			}
		}
	} else if (r->fnb_open) {
		/* "just released" -- which main.c also reaches with FUNCTION
		 * still down, the pass a dispatcher consumes it. */
		if (!r->combo_seen && (r->now - r->fnb_start) < 600u) {
			r->legacy_tap_tempo++;
		}
		r->fnb_open = false;
		r->combo_seen = false;
		r->bj_cand = 0;
		r->bj_cnt = 0;
		r->cp_cand = VOL_NONE;
		r->cp_cnt = 0;
	}
	if (!fn_branch) {
		const int step = st_vol_route_master(
			&r->vr, st_vraw, st_vol_decode(st_vol_raw) == VOL_NONE,
			r->fxo.vol_minus_fire, r->fxo.vol_plus_fire,
			r->co.vol_consumed, (int64_t)r->now);

		if (step != 0) {
			r->master_steps += step;
			r->master_events++;
		}
		{
			const enum vol_btn vcommit = r->vr.vcommit;
			const enum vol_btn vbefore = r->vr.vbefore;

			if (vcommit != vbefore) {
				if (vcommit == VOL_TEMPO_UP) {
					r->pitch_up++;
				} else if (vcommit == VOL_TEMPO_DOWN) {
					r->pitch_down++;
				}
			}
		}
	}

	{
		const uint32_t dt = (fn_branch && !fn_fast) ? PASS_FN_MS : PASS_MS;

		r->frame += 48u * dt;
		r->play += 48u * dt;
		if (r->co.loop_active && r->co.loop_end > r->co.loop_start) {
			if (r->play < r->co.loop_start) {
				r->play = r->co.loop_start;
			}
			while (r->play >= r->co.loop_end) {
				r->play -= r->co.loop_end - r->co.loop_start;
			}
		}
		r->now += dt;
	}
}

static void run(rig_t *r, uint32_t ms)
{
	const uint32_t end = r->now + ms;

	while ((int32_t)(end - r->now) > 0) {
		pass(r);
	}
}

/* ---- gestures ---------------------------------------------------------- */
static void vol_tap(rig_t *r, int level, uint32_t ms)
{
	r->ain1 = level;
	run(r, ms);
	r->ain1 = A_IDLE;
	run(r, 200u);
}

static void fx_chord(rig_t *r)
{
	r->ain1 = A_BOTH;
	run(r, 160u);
	r->ain1 = A_IDLE;
	run(r, 200u);
}

/* PLAY held to a momentary loop, FUNCTION latches it, both released. */
static void latch_loop(rig_t *r)
{
	r->ain0 = T_PLAY;
	run(r, 700u);
	r->fn = true;
	run(r, 120u);
	r->fn = false;
	run(r, 80u);
	r->ain0 = T_IDLE;
	run(r, 200u);
}

static bool loop_latched(const rig_t *r)
{
	return r->ctl.loop.state == ST_LOOP_LATCHED;
}

/* The LED frame the device would draw right now, flash phase on. */
static void led_frame(const rig_t *r, st_led_frame_t *f)
{
	st_led_inputs_t in;

	st_beat_timing_t timing;

	memset(&in, 0, sizeof(in));
	in.song_selected = true;
	in.playing       = true;
	/* the same beat main.c's led_service() derives: this song's tempo,
	 * the published playhead */
	(void)st_beat_timing_init(&timing, (uint32_t)((48000ull * 60u * 256u) / FPB), 0u, 48000u);
	st_beat_pulse(&timing, r->play, &in.beat);
	in.loop_state    = r->co.loop_active
			   ? (r->co.loop_latched ? ST_LED_LOOP_LATCHED
						 : ST_LED_LOOP_MOMENTARY)
			   : ST_LED_LOOP_NONE;
	in.fx_open      = r->fxo.fx_open;
	in.fx_filter_pos = r->fxo.macro[ST_FX_FILTER];
	in.fx_momentary = r->fxo.momentary_mask;
	in.fx_latched   = r->fxo.latch_mask;
	in.reverse_mask = r->reversed;
	st_led_mvp_decide(&in, f);
}

/* st75: ...and with the acknowledgement main.c's led_service() would be
 * drawing at this moment, if one is still running. */
static void led_frame_ack(const rig_t *r, st_led_frame_t *f, bool with_ack)
{
	st_led_inputs_t in;
	st_beat_timing_t timing;

	memset(&in, 0, sizeof(in));
	in.song_selected = true;
	in.playing       = true;
	(void)st_beat_timing_init(&timing, (uint32_t)((48000ull * 60u * 256u) / FPB), 0u, 48000u);
	st_beat_pulse(&timing, r->play, &in.beat);
	in.loop_state    = r->co.loop_active
			   ? (r->co.loop_latched ? ST_LED_LOOP_LATCHED
						 : ST_LED_LOOP_MOMENTARY)
			   : ST_LED_LOOP_NONE;
	in.fx_open      = r->fxo.fx_open;
	in.fx_filter_pos = r->fxo.macro[ST_FX_FILTER];
	in.fx_momentary = r->fxo.momentary_mask;
	in.fx_latched   = r->fxo.latch_mask;
	in.reverse_mask = r->reversed;
	if (with_ack && r->ack_live && (uint32_t)(r->now - r->ack_ms0) < ST_LED_ACK_TOTAL_MS) {
		in.fx_ack_on   = true;
		in.fx_ack_all  = r->ack_all;
		in.fx_ack_stem = r->ack_stem;
		in.fx_ack_ms   = r->now - r->ack_ms0;
	}
	st_led_mvp_decide(&in, f);
}

/* ======================================================================== */

static void case_engage_inside_a_latched_loop(void)
{
	rig_t r;
	st_led_frame_t led;
	unsigned i;

	CASE("a latched loop, then the overlay, then an effect: it engages, "
	     "its lights come on, the loop is untouched");
	rig_init(&r);
	latch_loop(&r);
	CHECK(loop_latched(&r) && r.loop_enters == 1 && r.loop_latches == 1,
	      "setup: one loop entered and latched");

	fx_chord(&r);
	CHECK(r.opens == 1 && r.fxo.fx_open, "the chord opens the overlay (opens=%d)", r.opens);
	CHECK(loop_latched(&r) && r.resizes == 0 && r.loop_exits == 0,
	      "opening it neither resized nor released the loop (resizes=%d exits=%d)",
	      r.resizes, r.loop_exits);
	CHECK(r.master_events == 0, "and stepped no master volume (%d)", r.master_events);

	r.ain0 = T_1;
	run(&r, 120u);
	CHECK((r.fxo.active_mask & ST_FX_BIT(ST_FX_FILTER)) != 0u,
	      "Track 1 engages the filter (active=0x%x)", r.fxo.active_mask);
	led_frame(&r, &led);
	CHECK(led.level[ST_LED_TRACK_FIRST + ST_FX_FILTER] >= ST_LED_FX_FLOOR,
	      "its Track LED is lit");
	CHECK(led.level[ST_LED_S1] == ST_LED_MAX && led.level[ST_LED_S2] == 0u &&
	      led.level[ST_LED_S3] == 0u,
	      "and the side row is still the song's: the latched loop's marker on S1, "
	      "nothing of the overlay's (st74)");
	{
		/* st70: the loop is still running, so its chase is still drawn.
		 * Every other Track LED is either dark (its effect is off) or
		 * the one chase LED at full. */
		unsigned chase = 0, stray = 0;

		for (i = 0; i < ST_LED_TRACK_COUNT; i++) {
			if (led.level[i] >= ST_LED_MAX - ST_LED_FX_DIP) {
				chase++;
			} else if (i != ST_FX_FILTER && led.level[i] != 0u) {
				stray++;
			}
		}
		CHECK(chase == 1u, "the latched loop's chase LED is still there (%u at full)",
		      chase);
		CHECK(stray == 0u, "and no effect that is not sounding is lit (%u)", stray);
	}
	CHECK(r.solo_seen == 0u, "the held button never reached the solo handler (0x%x)",
	      r.solo_seen);

	r.ain0 = T_IDLE;
	run(&r, 160u);
	CHECK(r.fxo.active_mask == 0u, "releasing it disengages the effect");
	CHECK(loop_latched(&r) && r.loop_exits == 0 && r.resizes == 0,
	      "and the loop is still latched, unresized");

	/* latch an effect with the loop latched: FUNCTION, then the button */
	r.fn = true;
	run(&r, 80u);
	r.ain0 = T_2;
	run(&r, 120u);
	r.ain0 = T_IDLE;
	run(&r, 120u);
	r.fn = false;
	run(&r, 120u);
	CHECK((r.fxo.latch_mask & ST_FX_BIT(ST_FX_ECHO)) != 0u,
	      "FUNCTION + Track 2 latches the echo");
	CHECK(loop_latched(&r) && r.loop_exits == 0 && r.resizes == 0 &&
	      r.loop_latches == 1,
	      "with the loop exactly as it was (exits=%d resizes=%d latches=%d)",
	      r.loop_exits, r.resizes, r.loop_latches);
	CHECK(r.reverse_toggles == 0, "no stem was reversed by it");

	/* close the overlay: the latch and the loop both survive */
	fx_chord(&r);
	CHECK(!r.fxo.fx_open && (r.fxo.active_mask & ST_FX_BIT(ST_FX_ECHO)) != 0u,
	      "closing the overlay keeps the latched echo sounding");
	CHECK(loop_latched(&r), "and the loop");
	CHECK(r.master_events == 0, "no master-volume step anywhere in this (%d)",
	      r.master_events);
}

static void case_resize_while_fx_is_active(void)
{
	rig_t r;
	uint8_t idx0, target0;

	CASE("loop resizing while an effect is held: FUNCTION + Volume resizes the "
	     "loop, once per press, and walks nothing");
	rig_init(&r);
	latch_loop(&r);
	fx_chord(&r);
	r.ain0 = T_1;
	run(&r, 120u);
	r.watch = ST_FX_BIT(ST_FX_FILTER);
	r.watch_dropouts = 0;
	idx0 = r.ctl.loop.length_index;
	target0 = r.fxo.target_stem;

	/* a quick tap */
	r.fn = true;
	run(&r, 80u);
	vol_tap(&r, A_VDOWN, 64u);
	CHECK(r.resizes == 1 && r.ctl.loop.length_index + 1u == idx0,
	      "a quick FUNCTION + Vol- tap halves the loop, once (resizes=%d)", r.resizes);
	CHECK(r.target_changes == 0 && r.fxo.target_stem == target0,
	      "and does not walk the FX target (changes=%d)", r.target_changes);

	/* a press held well past the chord window */
	r.ain1 = A_VUP;
	run(&r, 400u);
	r.ain1 = A_IDLE;
	run(&r, 200u);
	CHECK(r.resizes == 2 && r.ctl.loop.length_index == idx0,
	      "a held FUNCTION + Vol+ doubles it back, once (resizes=%d)", r.resizes);
	CHECK(r.target_changes == 0 && r.fxo.target_stem == target0,
	      "and still walks nothing (changes=%d)", r.target_changes);
	r.fn = false;
	run(&r, 200u);

	CHECK(r.watch_dropouts == 0,
	      "the held filter never dropped out across either resize (%d passes)",
	      r.watch_dropouts);
	CHECK(loop_latched(&r), "the loop is still latched");
	CHECK(r.master_events == 0, "master volume never moved (%d)", r.master_events);
	CHECK(r.macro_steps[ST_FX_FILTER] == 0,
	      "and the held filter's parameter did not move: FUNCTION was down");
}

static void case_target_walk_without_a_loop(void)
{
	rig_t r;

	CASE("with no loop running, FUNCTION + Volume still walks the FX target");
	rig_init(&r);
	fx_chord(&r);
	r.ain0 = T_1;                 /* an effect held throughout */
	run(&r, 120u);
	r.fn = true;
	run(&r, 80u);
	vol_tap(&r, A_VUP, 64u);
	vol_tap(&r, A_VUP, 300u);
	r.fn = false;
	run(&r, 200u);
	CHECK(r.target_changes == 2 && r.fxo.scope == ST_FX_SCOPE_STEM &&
	      r.fxo.target_stem == 1u,
	      "two presses from the master: stem 1, then stem 2 (changes=%d target=%u)",
	      r.target_changes, (unsigned)r.fxo.target_stem);
	CHECK(r.target_acks == 2 && r.target_ack_stem == 1 && !r.target_ack_all,
	      "and each step of the walk is acknowledged -- it is the only place the "
	      "target is shown (acks=%d)", r.target_acks);
	CHECK(r.resizes == 0 && r.master_events == 0,
	      "no resize, no master step (%d, %d)", r.resizes, r.master_events);
	CHECK(r.macro_steps[ST_FX_FILTER] == 0 &&
	      r.fxo.macro[ST_FX_FILTER] == ST_FX_MACRO_DEFAULT_FILTER,
	      "and the held effect's parameter did not move: FUNCTION makes it a walk");
}

static void case_play_does_not_drop_a_held_effect(void)
{
	rig_t r;

	CASE("PLAY pressed with an effect held -- releasing a latched loop, starting "
	     "another -- does not disengage the effect");
	rig_init(&r);
	latch_loop(&r);
	fx_chord(&r);
	r.ain0 = T_3;
	run(&r, 120u);
	CHECK((r.fxo.active_mask & ST_FX_BIT(ST_FX_DIRT)) != 0u, "setup: distortion held");
	r.watch = ST_FX_BIT(ST_FX_DIRT);
	r.watch_dropouts = 0;

	/* PLAY, with the finger still on Track 3: one voltage for the two */
	r.ain0 = rail0(0x4u, true);
	run(&r, 160u);
	CHECK(r.loop_exits == 1 && !r.co.loop_active, "the PLAY press released the loop");
	r.ain0 = T_3;                 /* PLAY lifted, finger still on Track 3 */
	run(&r, 200u);
	CHECK(r.watch_dropouts == 0,
	      "the held distortion stayed engaged through the whole PLAY press "
	      "(%d passes dropped)", r.watch_dropouts);
	CHECK(r.solo_seen == 0u, "and never soloed (0x%x)", r.solo_seen);

	/* PLAY held to a loop with the effect still held: Volume is the loop's
	 * resize, not the held effect's parameter */
	{
		const int resizes0 = r.resizes;

		r.ain0 = rail0(0x4u, true);
		run(&r, 700u);
		CHECK(r.co.loop_active, "PLAY held: a momentary loop");
		vol_tap(&r, A_VDOWN, 64u);
		vol_tap(&r, A_VDOWN, 300u);
		CHECK(r.resizes == resizes0 + 2,
		      "PLAY + Vol- twice with an effect held: two resizes (%d)",
		      r.resizes - resizes0);
		CHECK(r.macro_steps[ST_FX_DIRT] == 0,
		      "and the held distortion's parameter did not move (%d)",
		      r.macro_steps[ST_FX_DIRT]);
		CHECK(r.master_events == 0, "nor master volume (%d)", r.master_events);
		CHECK(r.watch_dropouts == 0, "the effect is still engaged under PLAY");
	}

	/* now the other way: the finger leaves Track 3 while PLAY stays down.
	 * st71: the ladder reads that (PLAY alone is its own voltage), so the
	 * effect is released THEN, not when PLAY is finally lifted. */
	r.ain0 = rail0(0u, true);
	r.watch = 0u;
	run(&r, 120u);
	CHECK(r.fxo.active_mask == 0u && r.co.loop_active,
	      "an effect let go under PLAY is released at once, and the loop PLAY is "
	      "holding goes on (active=0x%x)", r.fxo.active_mask);
	r.ain0 = T_IDLE;
	run(&r, 200u);
}

static void case_momentary_loop_resize_with_fx_latched(void)
{
	rig_t r;
	uint8_t idx0;

	CASE("a momentary loop under PLAY, an effect latched: PLAY + Volume resizes, "
	     "the effect stays");
	rig_init(&r);
	fx_chord(&r);
	r.fn = true;
	run(&r, 80u);
	r.ain0 = T_1;
	run(&r, 120u);
	r.ain0 = T_IDLE;
	run(&r, 120u);
	r.fn = false;
	run(&r, 160u);
	CHECK((r.fxo.latch_mask & ST_FX_BIT(ST_FX_FILTER)) != 0u, "setup: filter latched");
	r.watch = ST_FX_BIT(ST_FX_FILTER);
	r.watch_dropouts = 0;

	r.ain0 = T_PLAY;
	run(&r, 700u);
	CHECK(r.loop_enters == 1 && r.co.loop_active, "PLAY held: a loop");
	idx0 = r.ctl.loop.length_index;
	vol_tap(&r, A_VDOWN, 64u);
	vol_tap(&r, A_VDOWN, 300u);
	CHECK(r.resizes == 2 && r.ctl.loop.length_index + 2u == idx0,
	      "two Vol- presses, two halvings (resizes=%d)", r.resizes);
	r.ain0 = T_IDLE;
	run(&r, 200u);
	CHECK(r.loop_exits == 1, "releasing PLAY releases the momentary loop");
	CHECK(r.watch_dropouts == 0 && (r.fxo.latch_mask & ST_FX_BIT(ST_FX_FILTER)) != 0u,
	      "the latched filter never dropped and is still latched");
	CHECK(r.master_events == 0 && r.target_changes == 0,
	      "no master step, no target walk (%d, %d)", r.master_events, r.target_changes);
}

static void case_global_entry_under_a_latched_loop(void)
{
	rig_t r;

	CASE("FUNCTION + the Volume chord with a loop latched: on the master, loop "
	     "untouched");
	rig_init(&r);
	latch_loop(&r);
	r.fn = true;
	run(&r, 80u);
	fx_chord(&r);
	r.fn = false;
	run(&r, 200u);
	CHECK(r.opens == 1 && r.fxo.scope == ST_FX_SCOPE_GLOBAL,
	      "the overlay opens in GLOBAL scope (opens=%d)", r.opens);
	CHECK(loop_latched(&r) && r.resizes == 0,
	      "the loop is still latched and was not resized (%d)", r.resizes);
	CHECK(r.master_events == 0, "no master step (%d)", r.master_events);
}

static void case_volume_alone_is_still_master_volume(void)
{
	rig_t r;

	CASE("overlay open, no effect held: Volume is still master volume");
	rig_init(&r);
	fx_chord(&r);
	vol_tap(&r, A_VUP, 64u);
	vol_tap(&r, A_VDOWN, 64u);
	vol_tap(&r, A_VDOWN, 64u);
	CHECK(r.master_events == 3 && r.master_steps == -1,
	      "three taps, three steps (events=%d sum=%d)", r.master_events, r.master_steps);
	r.ain1 = A_VUP;
	run(&r, 1200u);
	r.ain1 = A_IDLE;
	run(&r, 200u);
	CHECK(r.master_events > 5, "and a hold repeats (%d events)", r.master_events);
	CHECK(r.resizes == 0 && r.target_changes == 0, "nothing else moved");
}

static void case_parameter_gesture(void)
{
	rig_t r;
	const uint8_t f0 = ST_FX_MACRO_DEFAULT_FILTER;
	const uint8_t d0 = ST_FX_MACRO_DEFAULT_DIRT;
	int i;

	CASE("an effect held + Volume: that effect's parameter, and nothing else");
	rig_init(&r);
	latch_loop(&r);
	fx_chord(&r);
	r.ain0 = T_1;
	run(&r, 120u);

	vol_tap(&r, A_VUP, 64u);
	CHECK(r.fxo.macro[ST_FX_FILTER] == f0 + 1u && r.macro_steps[ST_FX_FILTER] == 1,
	      "a Vol+ tap is one step up (%u)", (unsigned)r.fxo.macro[ST_FX_FILTER]);
	vol_tap(&r, A_VDOWN, 64u);
	vol_tap(&r, A_VDOWN, 64u);
	CHECK(r.fxo.macro[ST_FX_FILTER] == f0 - 1u,
	      "two Vol- taps are two steps down (%u)", (unsigned)r.fxo.macro[ST_FX_FILTER]);

	/* a hold: one step when the chord window rules the chord out, then
	 * repeats from 450 ms at 120 ms */
	r.macro_steps[ST_FX_FILTER] = 0;
	r.ain1 = A_VUP;
	run(&r, 1000u);
	r.ain1 = A_IDLE;
	run(&r, 200u);
	CHECK(r.macro_steps[ST_FX_FILTER] >= 5 && r.macro_steps[ST_FX_FILTER] <= 7,
	      "a 1 s hold steps 5..7 times (%d)", r.macro_steps[ST_FX_FILTER]);

	/* the ends are ends */
	r.ain1 = A_VUP;
	run(&r, 4000u);
	r.ain1 = A_IDLE;
	run(&r, 200u);
	CHECK(r.fxo.macro[ST_FX_FILTER] == ST_FX_MACRO_MAX,
	      "it stops at the top (%u)", (unsigned)r.fxo.macro[ST_FX_FILTER]);
	r.ain1 = A_VDOWN;
	run(&r, 4000u);
	r.ain1 = A_IDLE;
	run(&r, 200u);
	CHECK(r.fxo.macro[ST_FX_FILTER] == 0u,
	      "and at the bottom (%u)", (unsigned)r.fxo.macro[ST_FX_FILTER]);

	CHECK(r.fxo.macro[ST_FX_ECHO] == ST_FX_MACRO_DEFAULT_ECHO &&
	      r.fxo.macro[ST_FX_DIRT] == d0 &&
	      r.fxo.macro[ST_FX_STUTTER] == ST_FX_MACRO_DEFAULT_STUTTER,
	      "the three effects not held kept their parameters");
	CHECK(r.master_events == 0, "master volume never moved (%d)", r.master_events);
	CHECK(r.resizes == 0 && loop_latched(&r), "the loop was not resized (%d)", r.resizes);
	CHECK(r.target_changes == 0, "the target did not walk");
	CHECK((r.fxo.active_mask & ST_FX_BIT(ST_FX_FILTER)) != 0u, "the filter is still held");

	/* the effect button lifted BEFORE the Volume button: the rest of that
	 * press must not become a master-volume hold */
	r.ain1 = A_VUP;
	run(&r, 200u);
	r.ain0 = T_IDLE;
	run(&r, 1200u);
	r.ain1 = A_IDLE;
	run(&r, 200u);
	CHECK(r.master_events == 0,
	      "letting go of the effect first does not turn the press into master "
	      "volume (%d)", r.master_events);

	/* two effects held move together */
	r.ain0 = T_13;
	run(&r, 120u);
	for (i = 0; i < 3; i++) {
		vol_tap(&r, A_VUP, 64u);
	}
	CHECK(r.fxo.macro[ST_FX_DIRT] == d0 + 3u,
	      "Track 1 + Track 3 held: distortion moved 3 (%u)",
	      (unsigned)r.fxo.macro[ST_FX_DIRT]);
	CHECK(r.fxo.macro[ST_FX_FILTER] == 4u,
	      "and the filter with it (%u)", (unsigned)r.fxo.macro[ST_FX_FILTER]);
	r.ain0 = T_IDLE;
	run(&r, 200u);

	/* a parameter survives the overlay closing */
	fx_chord(&r);
	CHECK(!r.fxo.fx_open && r.fxo.macro[ST_FX_DIRT] == d0 + 3u,
	      "closing the overlay keeps every parameter");
	/* and with it closed the same hands are master volume and solo again */
	r.ain0 = T_1;
	run(&r, 120u);
	vol_tap(&r, A_VUP, 64u);
	r.ain0 = T_IDLE;
	run(&r, 200u);
	CHECK(r.master_events == 1 && r.fxo.macro[ST_FX_FILTER] == 4u,
	      "overlay closed: Track 1 + Vol+ is a solo and a volume step, not a "
	      "parameter (events=%d)", r.master_events);
}

static void case_rocker_is_always_pitch(void)
{
	rig_t r;
	unsigned e;
	uint8_t before[ST_FX_COUNT];

	CASE("the pitch rocker with an effect held and a loop latched: pitch, only");
	rig_init(&r);
	latch_loop(&r);
	fx_chord(&r);
	r.ain0 = T_4;
	run(&r, 120u);
	memcpy(before, r.fxo.macro, sizeof(before));
	vol_tap(&r, A_RUP, 64u);
	vol_tap(&r, A_RUP, 400u);
	vol_tap(&r, A_RDOWN, 64u);
	CHECK(r.pitch_up == 2 && r.pitch_down == 1,
	      "three rocker clicks, three pitch steps (up=%d down=%d)", r.pitch_up,
	      r.pitch_down);
	for (e = 0; e < ST_FX_COUNT; e++) {
		CHECK(r.fxo.macro[e] == before[e], "parameter %u did not move", e);
	}
	CHECK(r.master_events == 0 && r.resizes == 0 && r.target_changes == 0,
	      "no master step, no resize, no target walk");
	CHECK((r.fxo.active_mask & ST_FX_BIT(ST_FX_STUTTER)) != 0u && loop_latched(&r),
	      "the held effect and the loop are both still there");
}

/* ======================================================================== */
/* st70                                                                      */
/* ======================================================================== */

static const int T_BTN[4] = { T_1, T_2, T_3, T_4 };

/* A Track tap, as a finger does it: 100 ms down, 100 ms up. */
static void trk_tap(rig_t *r, unsigned k)
{
	r->ain0 = T_BTN[k];
	run(r, 100u);
	r->ain0 = T_IDLE;
	run(r, 100u);
}

/* FUNCTION + a double tap of Track k+1: the reverse gesture. */
static void reverse_gesture(rig_t *r, unsigned k)
{
	r->fn = true;
	run(r, 80u);
	trk_tap(r, k);
	trk_tap(r, k);
	r->fn = false;
	run(r, 160u);
}

/* FUNCTION + ONE tap of Track k+1: the latch gesture. */
static void latch_gesture(rig_t *r, unsigned k)
{
	r->fn = true;
	run(r, 80u);
	trk_tap(r, k);
	r->fn = false;
	run(r, 160u);
}

static void rocker_click(rig_t *r, int level)
{
	vol_tap(r, level, 80u);
}

static void case_fx_without_a_loop(void)
{
	rig_t r;
	unsigned k;

	CASE("ordinary playback, no loop at any point: the chord opens the overlay "
	     "and every effect engages, releases and latches");
	rig_init(&r);
	fx_chord(&r);
	CHECK(r.opens == 1 && r.fxo.fx_open && r.fxo.scope == ST_FX_SCOPE_GLOBAL,
	      "the chord alone opens the overlay, on the master (opens=%d)", r.opens);
	CHECK(r.entry_acks == 1 && r.entry_ack_all && r.target_acks == 0,
	      "and that is acknowledged once, as the master (entry acks=%d)", r.entry_acks);
	CHECK(r.fxo.active_mask == 0u, "and engages nothing");
	for (k = 0; k < 4u; k++) {
		r.ain0 = T_BTN[k];
		run(&r, 120u);
		CHECK(r.fxo.active_mask == ST_FX_BIT(k),
		      "Track %u held engages effect %u and only it (active=0x%x)", k + 1u, k,
		      r.fxo.active_mask);
		r.ain0 = T_IDLE;
		run(&r, 120u);
		CHECK(r.fxo.active_mask == 0u, "and releasing it disengages it");
	}
	for (k = 0; k < 4u; k++) {
		latch_gesture(&r, k);
		CHECK((r.fxo.latch_mask & ST_FX_BIT(k)) != 0u &&
		      (r.fxo.active_mask & ST_FX_BIT(k)) != 0u,
		      "FUNCTION + one tap of Track %u latches effect %u (latch=0x%x)", k + 1u,
		      k, r.fxo.latch_mask);
	}
	CHECK(r.fxo.latch_mask == 0xFu, "all four latched together (0x%x)", r.fxo.latch_mask);
	CHECK(r.loop_enters == 0 && r.loop_latches == 0 && !r.co.loop_active,
	      "no loop was ever entered or latched (%d, %d)", r.loop_enters, r.loop_latches);
	CHECK(r.solo_seen == 0u && r.play_taps == 0 && r.reverse_toggles == 0,
	      "nothing soloed, the transport was not tapped, nothing reversed "
	      "(solo=0x%x taps=%d rev=%d)", r.solo_seen, r.play_taps, r.reverse_toggles);
	CHECK(r.master_events == 0 && r.pitch_up == 0 && r.pitch_down == 0,
	      "no master-volume or pitch step (%d, %d, %d)", r.master_events, r.pitch_up,
	      r.pitch_down);
	CHECK(r.legacy_chops == 0 && r.legacy_tap_tempo == 0,
	      "and nothing reached the legacy FUNCTION gestures (chop=%d tap=%d)",
	      r.legacy_chops, r.legacy_tap_tempo);

	/* GLOBAL entry with no loop: FUNCTION held, so the chord is decoded at
	 * the FUNCTION branch's 25 ms cadence */
	rig_init(&r);
	r.fn = true;
	run(&r, 100u);
	fx_chord(&r);
	r.fn = false;
	run(&r, 200u);
	CHECK(r.opens == 1 && r.fxo.scope == ST_FX_SCOPE_GLOBAL,
	      "FUNCTION + the chord, no loop: GLOBAL scope (opens=%d)", r.opens);
	r.ain0 = T_3;
	run(&r, 120u);
	CHECK(r.fxo.active_mask == ST_FX_BIT(ST_FX_DIRT), "and an effect engages there too");
	r.ain0 = T_IDLE;
	run(&r, 120u);
	CHECK(r.legacy_tap_tempo == 0 && r.legacy_chops == 0 && r.master_events == 0,
	      "the FUNCTION press was spent on the chord: no tap-tempo tap, no chop, "
	      "no volume (%d, %d, %d)", r.legacy_tap_tempo, r.legacy_chops, r.master_events);
}

static void case_a_loop_released_leaves_fx_alone(void)
{
	rig_t r;

	CASE("an effect latched and one held, then a loop entered, latched and "
	     "released: both effects are untouched throughout");
	rig_init(&r);
	fx_chord(&r);
	latch_gesture(&r, ST_FX_ECHO);
	r.watch = ST_FX_BIT(ST_FX_ECHO);
	r.watch_dropouts = 0;

	latch_loop(&r);
	CHECK(loop_latched(&r), "setup: a loop latched with the echo already latched");
	r.ain0 = T_PLAY;                /* PLAY releases a latched loop */
	run(&r, 160u);
	r.ain0 = T_IDLE;
	run(&r, 200u);
	CHECK(r.loop_exits == 1 && !r.co.loop_active, "PLAY released the loop");
	CHECK(r.watch_dropouts == 0 && (r.fxo.latch_mask & ST_FX_BIT(ST_FX_ECHO)) != 0u,
	      "the latched echo never dropped out and is still latched (%d passes)",
	      r.watch_dropouts);
	CHECK(r.fxo.fx_open, "and the overlay is still open");

	/* a momentary loop, with an effect held under it */
	r.ain0 = T_1;
	run(&r, 120u);
	r.watch = ST_FX_BIT(ST_FX_ECHO) | ST_FX_BIT(ST_FX_FILTER);
	r.watch_dropouts = 0;
	r.ain0 = rail0(0x1u, true);     /* PLAY down, finger still on Track 1 */
	run(&r, 700u);
	CHECK(r.co.loop_active, "PLAY held: a momentary loop");
	r.ain0 = T_1;                   /* PLAY lifted, finger still on Track 1 */
	run(&r, 200u);
	CHECK(!r.co.loop_active && r.loop_exits == 2, "PLAY lifted: the loop is released");
	CHECK(r.watch_dropouts == 0,
	      "the held filter and the latched echo both stayed engaged (%d passes)",
	      r.watch_dropouts);
	r.ain0 = T_IDLE;
	run(&r, 160u);
	CHECK(r.fxo.active_mask == ST_FX_BIT(ST_FX_ECHO),
	      "lifting Track 1 releases only the filter (active=0x%x)", r.fxo.active_mask);
}

static void case_reverse_inside_fx_mode(void)
{
	rig_t r;

	CASE("FX mode open: FUNCTION + a double tap of a Track reverses that stem, "
	     "and latches nothing");
	rig_init(&r);
	fx_chord(&r);
	latch_gesture(&r, ST_FX_FILTER);
	CHECK(r.fxo.latch_mask == ST_FX_BIT(ST_FX_FILTER), "setup: the filter latched");

	reverse_gesture(&r, 1u);
	CHECK(r.reverse_toggles == 1 && r.reversed == 0x2u,
	      "FUNCTION + Track 2 twice: stem 2 is asked to reverse (toggles=%d "
	      "reversed=0x%x)", r.reverse_toggles, r.reversed);
	CHECK(r.fxo.latch_mask == ST_FX_BIT(ST_FX_FILTER),
	      "the echo on that button was NOT latched, and the filter still is "
	      "(latch=0x%x)", r.fxo.latch_mask);
	CHECK(r.fxo.momentary_mask == 0u && r.fxo.active_mask == ST_FX_BIT(ST_FX_FILTER),
	      "nor engaged for a moment (active=0x%x)", r.fxo.active_mask);

	reverse_gesture(&r, 2u);
	CHECK(r.reverse_toggles == 2 && r.reversed == 0x4u,
	      "the same gesture on Track 3 switches the reverse to stem 3 (0x%x)",
	      r.reversed);
	reverse_gesture(&r, 2u);
	CHECK(r.reverse_toggles == 3 && r.reversed == 0u,
	      "and again on Track 3 releases it (0x%x)", r.reversed);
	CHECK(r.fxo.latch_mask == ST_FX_BIT(ST_FX_FILTER) && r.fxo.fx_open,
	      "the overlay and its latch are exactly as they were (latch=0x%x)",
	      r.fxo.latch_mask);
	CHECK(r.solo_seen == 0u, "no Track press soloed (0x%x)", r.solo_seen);
	CHECK(r.loop_enters == 0 && r.play_taps == 0 && r.master_events == 0 &&
	      r.pitch_up == 0 && r.pitch_down == 0 && r.target_changes == 0,
	      "no loop, transport, volume, pitch or target side effect");
	CHECK(r.legacy_tap_tempo == 0 && r.legacy_chops == 0,
	      "and no legacy FUNCTION gesture (tap=%d chop=%d)", r.legacy_tap_tempo,
	      r.legacy_chops);

	/* with a loop latched as well */
	latch_loop(&r);
	reverse_gesture(&r, 0u);
	CHECK(r.reverse_toggles == 4 && r.reversed == 0x1u,
	      "with a loop latched too: stem 1 reverses (0x%x)", r.reversed);
	CHECK(loop_latched(&r) && r.resizes == 0 && r.loop_exits == 0 && r.loop_latches == 1,
	      "and the loop is untouched (resizes=%d exits=%d latches=%d)", r.resizes,
	      r.loop_exits, r.loop_latches);
	reverse_gesture(&r, 0u);
	CHECK(r.reversed == 0u && r.fxo.latch_mask == ST_FX_BIT(ST_FX_FILTER),
	      "released again; the latch never moved");
}

static void case_one_tap_latches_two_reverse(void)
{
	rig_t r;

	CASE("FUNCTION + Track in FX mode: one tap is the latch, two are the reverse, "
	     "and the two are never both");
	rig_init(&r);
	fx_chord(&r);

	/* one tap, FUNCTION lifted straight after: the latch lands at once */
	r.fn = true;
	run(&r, 80u);
	trk_tap(&r, 2u);
	CHECK(r.fxo.latch_mask == 0u,
	      "while FUNCTION is still down and the window open, nothing is decided yet");
	r.fn = false;
	run(&r, 60u);
	CHECK(r.fxo.latch_mask == ST_FX_BIT(ST_FX_DIRT),
	      "FUNCTION lifted: the latch lands within 60 ms (latch=0x%x)", r.fxo.latch_mask);
	CHECK(r.reverse_toggles == 0, "and it is not a reverse");

	/* one tap, FUNCTION kept down: the latch lands when the window closes */
	r.fn = true;
	run(&r, 80u);
	trk_tap(&r, 3u);
	run(&r, 250u);
	CHECK((r.fxo.latch_mask & ST_FX_BIT(ST_FX_STUTTER)) == 0u,
	      "FUNCTION held, 350 ms after the tap: still open");
	run(&r, 250u);
	CHECK((r.fxo.latch_mask & ST_FX_BIT(ST_FX_STUTTER)) != 0u,
	      "by 600 ms the window has closed and the stutter is latched");
	/* a tap after that is a NEW first tap, not the second of a pair */
	trk_tap(&r, 3u);
	r.fn = false;
	run(&r, 160u);
	CHECK((r.fxo.latch_mask & ST_FX_BIT(ST_FX_STUTTER)) == 0u && r.reverse_toggles == 0,
	      "a later tap unlatches it; it did not pair with the first into a reverse "
	      "(latch=0x%x rev=%d)", r.fxo.latch_mask, r.reverse_toggles);

	/* two taps: reverse, and the latch on that button does not move */
	reverse_gesture(&r, 2u);
	CHECK(r.reverse_toggles == 1 && r.fxo.latch_mask == ST_FX_BIT(ST_FX_DIRT),
	      "two taps of Track 3: a reverse, the distortion's latch untouched "
	      "(rev=%d latch=0x%x)", r.reverse_toggles, r.fxo.latch_mask);

	/* two DIFFERENT buttons under one FUNCTION hold: two latches */
	r.fn = true;
	run(&r, 80u);
	trk_tap(&r, 0u);
	trk_tap(&r, 1u);
	r.fn = false;
	run(&r, 160u);
	CHECK((r.fxo.latch_mask & (ST_FX_BIT(ST_FX_FILTER) | ST_FX_BIT(ST_FX_ECHO))) ==
	      (ST_FX_BIT(ST_FX_FILTER) | ST_FX_BIT(ST_FX_ECHO)) && r.reverse_toggles == 1,
	      "Track 1 then Track 2 under one FUNCTION hold: both latched, no reverse "
	      "(latch=0x%x rev=%d)", r.fxo.latch_mask, r.reverse_toggles);

	/* overlay shut: FUNCTION + one tap is not a latch (and is not a solo) */
	fx_chord(&r);
	{
		const uint8_t latch0 = r.fxo.latch_mask;

		latch_gesture(&r, 3u);
		CHECK(r.fxo.latch_mask == latch0,
		      "overlay shut: FUNCTION + one tap latches nothing (0x%x)",
		      r.fxo.latch_mask);
	}
	CHECK(r.master_events == 0 && r.legacy_chops == 0,
	      "no volume step or chop anywhere in this");
}

/* FUNCTION + Track k+1 HELD past ST_CTL_FN_HOLD_MS: the target gesture (st72). */
static void target_gesture(rig_t *r, unsigned k, uint32_t hold_ms)
{
	r->fn = true;
	run(r, 80u);
	r->ain0 = T_BTN[k];
	run(r, hold_ms);
	r->ain0 = T_IDLE;
	run(r, 100u);
	r->fn = false;
	run(r, 160u);
}

static void case_target_walk_in_a_loop(void)
{
	rig_t r;
	uint8_t idx0, latch0;

	CASE("a loop latched and the overlay open: FUNCTION + a held Track names the FX "
	     "target, FUNCTION + Volume still resizes the loop, FUNCTION + rocker is the "
	     "tape's");
	rig_init(&r);
	latch_loop(&r);
	fx_chord(&r);
	CHECK(r.fxo.scope == ST_FX_SCOPE_GLOBAL && r.entry_acks == 1 && r.entry_ack_all,
	      "the overlay opens on the master, acknowledged once (entry acks=%d)",
	      r.entry_acks);
	latch_gesture(&r, ST_FX_FILTER);        /* an effect running throughout */
	r.watch = ST_FX_BIT(ST_FX_FILTER);
	r.watch_dropouts = 0;
	idx0 = r.ctl.loop.length_index;
	latch0 = r.fxo.latch_mask;

	/* st74: THE HOLD COMMITS WHILE THE BUTTON IS STILL DOWN. */
	{
		uint32_t t0;

		r.fn = true;
		run(&r, 80u);
		r.ain0 = T_BTN[2];
		t0 = r.now;
		run(&r, ST_CTL_FN_HOLD_MS - 80u);
		CHECK(r.target_changes == 0 && r.target_acks == 0,
		      "FUNCTION + Track 3, %u ms in: nothing yet (changes=%d)",
		      ST_CTL_FN_HOLD_MS - 80u, r.target_changes);
		run(&r, 200u);
		CHECK(r.target_changes == 1 && r.fxo.scope == ST_FX_SCOPE_STEM &&
		      r.fxo.target_stem == 2u,
		      "%u ms in, the button STILL DOWN: the target is stem 3 (changes=%d "
		      "target=%u)", ST_CTL_FN_HOLD_MS + 120u, r.target_changes,
		      (unsigned)r.fxo.target_stem);
		CHECK(r.target_acks == 1 && r.target_ack_stem == 2 && !r.target_ack_all &&
		      r.ack_btn_down,
		      "and it was acknowledged then, with the button down, for stem %d "
		      "(acks=%d)", r.target_ack_stem + 1, r.target_acks);
		/* the settled press is the ladder's debounce after the edge;
		 * the commit is the threshold after that, to within two passes
		 * and the pass the verdict takes to reach the overlay */
		CHECK(r.ack_pass_ms - t0 >= ST_CTL_FN_HOLD_MS &&
		      r.ack_pass_ms - t0 <= ST_CTL_FN_HOLD_MS + 80u,
		      "the commit came %u ms after the button went down (threshold %u)",
		      (unsigned)(r.ack_pass_ms - t0), ST_CTL_FN_HOLD_MS);
		/* held on, for seconds: once per hold */
		run(&r, 3000u);
		CHECK(r.target_changes == 1 && r.target_acks == 1,
		      "three more seconds of holding commit nothing more (changes=%d "
		      "acks=%d)", r.target_changes, r.target_acks);
		/* and the release is nothing at all */
		r.ain0 = T_IDLE;
		run(&r, 100u);
		r.fn = false;
		run(&r, 700u);
		CHECK(r.target_changes == 1 && r.target_acks == 1 &&
		      r.fxo.scope == ST_FX_SCOPE_STEM && r.fxo.target_stem == 2u,
		      "letting go changes nothing and acknowledges nothing (changes=%d "
		      "acks=%d)", r.target_changes, r.target_acks);
		CHECK(r.fxo.latch_mask == latch0 && r.reversed == 0u && r.reverse_toggles == 0 &&
		      r.solo_seen == 0u,
		      "and latched nothing, reversed nothing, soloed nothing (latch 0x%x, "
		      "reversed 0x%x, solo 0x%x)", r.fxo.latch_mask, r.reversed, r.solo_seen);
		CHECK((r.fxo.momentary_mask & ST_FX_BIT(2u)) == 0u,
		      "nor was Track 3's own effect ever engaged by the press");
	}

	/* st74: THE SAME STEM AGAIN IS THE WAY HOME. */
	target_gesture(&r, 2u, 700u);
	CHECK(r.target_changes == 2 && r.fxo.scope == ST_FX_SCOPE_GLOBAL,
	      "FUNCTION + Track 3 held again: the target is the master (changes=%d)",
	      r.target_changes);
	CHECK(r.target_acks == 2 && r.target_ack_all,
	      "acknowledged as the master (acks=%d)", r.target_acks);
	CHECK(r.fxo.latch_mask == latch0 && r.watch_dropouts == 0,
	      "and the latched filter came with the rack, never dropping out");

	/* a different stem is direct, from a stem as from the master */
	target_gesture(&r, 0u, 700u);
	CHECK(r.target_changes == 3 && r.fxo.scope == ST_FX_SCOPE_STEM &&
	      r.fxo.target_stem == 0u && r.target_acks == 3 && r.target_ack_stem == 0 &&
	      !r.target_ack_all,
	      "FUNCTION + Track 1 held, from the master: stem 1 (target=%u acks=%d)",
	      (unsigned)r.fxo.target_stem, r.target_acks);
	target_gesture(&r, 3u, 700u);
	CHECK(r.target_changes == 4 && r.fxo.scope == ST_FX_SCOPE_STEM &&
	      r.fxo.target_stem == 3u && r.target_ack_stem == 3,
	      "FUNCTION + Track 4 held, from stem 1: stem 4 directly, not via the master "
	      "(target=%u)", (unsigned)r.fxo.target_stem);
	CHECK(r.fxo.latch_mask == latch0,
	      "still no latch from a hold -- Track 1 is the filter's own button (0x%x)",
	      r.fxo.latch_mask);

	/* FUNCTION let go FIRST, the Track still down: the hold has been
	 * committed and what is left of the press is nothing -- not an effect */
	r.fn = true;
	run(&r, 80u);
	r.ain0 = T_BTN[1];
	run(&r, 800u);
	CHECK(r.target_changes == 5 && r.fxo.target_stem == 1u, "FUNCTION + Track 2 held");
	r.fn = false;
	run(&r, 600u);
	CHECK(r.fxo.momentary_mask == 0u && r.fxo.active_mask == latch0,
	      "FUNCTION lifted with Track 2 still down: Track 2's effect is not engaged "
	      "(momentary 0x%x)", r.fxo.momentary_mask);
	r.ain0 = T_IDLE;
	run(&r, 700u);
	CHECK(r.target_changes == 5 && r.target_acks == 5 && r.fxo.latch_mask == latch0 &&
	      r.reverse_toggles == 0 && r.solo_seen == 0u,
	      "and its release committed, latched, reversed and soloed nothing (changes=%d "
	      "acks=%d latch 0x%x)", r.target_changes, r.target_acks, r.fxo.latch_mask);

	/* back to stem 1 for what follows */
	target_gesture(&r, 0u, 700u);
	CHECK(r.target_changes == 6 && r.fxo.target_stem == 0u && r.target_acks == 6,
	      "setup: stem 1");
#define ST74_HOLD_CHANGES 6
#define ST74_HOLD_ACKS    6

	/* a press that is NOT held is still what it always was */
	target_gesture(&r, 2u, 300u);
	CHECK(r.target_changes == ST74_HOLD_CHANGES && (r.fxo.latch_mask ^ latch0) == ST_FX_BIT(2u),
	      "FUNCTION + Track 3 for 300 ms is a latch, not a target (changes=%d latch "
	      "0x%x)", r.target_changes, r.fxo.latch_mask);
	latch_gesture(&r, 2u);
	CHECK(r.fxo.latch_mask == latch0, "and a tap unlatches it again");
	reverse_gesture(&r, 3u);
	CHECK(r.reversed == 0x8u && r.target_changes == ST74_HOLD_CHANGES,
	      "two taps are still a reverse, and move no target (0x%x)", r.reversed);
	reverse_gesture(&r, 3u);
	CHECK(r.target_acks == ST74_HOLD_ACKS,
	      "a latch, an unlatch and two reverses acknowledged nothing (acks=%d)",
	      r.target_acks);

	r.fn = true;
	run(&r, 100u);
	vol_tap(&r, A_VDOWN, 100u);
	CHECK(r.resizes == 1 && r.ctl.loop.length_index + 1u == idx0,
	      "FUNCTION + Vol- : the loop halves, once (resizes=%d)", r.resizes);
	CHECK(r.target_changes == ST74_HOLD_CHANGES, "and the target does not move with it");
	CHECK(r.target_acks == ST74_HOLD_ACKS, "nor is a resize acknowledged as a target (acks=%d)",
	      r.target_acks);

	/* FUNCTION + rocker, in the same hold: a hand on the tape. FUNCTION is
	 * then let go while the rocker is still down. */
	rocker_click(&r, A_RUP);
	rocker_click(&r, A_RUP);
	CHECK(r.scr_engages == 1 && r.scr_turns == 0,
	      "FUNCTION + rocker: ONE scratch session, two pushes the same way "
	      "(engages=%d turns=%d)", r.scr_engages, r.scr_turns);
	r.ain1 = A_RDOWN;
	run(&r, 100u);
	CHECK(r.scr_turns == 1, "the other way is a turn (turns=%d)", r.scr_turns);
	r.fn = false;
	run(&r, 400u);
	r.ain1 = A_IDLE;
	run(&r, 200u);
	CHECK(r.scr_releases == 1 && !r.so.session && !r.so.rocker_consumed,
	      "FUNCTION released: the session is over (releases=%d)", r.scr_releases);
	CHECK(r.target_changes == ST74_HOLD_CHANGES, "the rocker under FUNCTION moved no target (changes=%d)",
	      r.target_changes);
	CHECK(r.pitch_up == 0 && r.pitch_down == 0,
	      "no rocker press under FUNCTION became a pitch step, even with FUNCTION "
	      "released first (up=%d down=%d)", r.pitch_up, r.pitch_down);
	CHECK(r.legacy_chops == 0 && r.legacy_tap_tempo == 0,
	      "nor a loop chop or tap-tempo tap in the FUNCTION branch (chop=%d tap=%d)",
	      r.legacy_chops, r.legacy_tap_tempo);
	CHECK(r.master_events == 0 && r.macro_steps[ST_FX_FILTER] == 0,
	      "nor master volume, nor an effect's parameter");
	CHECK(r.watch_dropouts == 0 && loop_latched(&r),
	      "the latched effect and the loop are both still there");
	rocker_click(&r, A_RUP);
	CHECK(r.pitch_up == 1, "and the bare rocker, afterwards, is pitch (up=%d)", r.pitch_up);

	/* opened with FUNCTION down: the master too, and the hold works from it */
	rig_init(&r);
	r.fn = true;
	run(&r, 100u);
	fx_chord(&r);
	r.fn = false;
	run(&r, 200u);
	CHECK(r.fxo.scope == ST_FX_SCOPE_GLOBAL && r.entry_acks == 1 && r.entry_ack_all,
	      "FUNCTION + the chord: the master, acknowledged once");
	target_gesture(&r, 2u, 700u);
	rocker_click(&r, A_RUP);
	CHECK(r.target_acks == 1 && r.target_ack_stem == 2 && !r.target_ack_all,
	      "from the master a held FUNCTION + Track 3 names stem 3 (acks=%d)",
	      r.target_acks);
	CHECK(r.fxo.scope == ST_FX_SCOPE_STEM && r.pitch_up == 1 && r.target_changes == 1,
	      "and the bare rocker is still pitch (up=%d changes=%d)", r.pitch_up,
	      r.target_changes);

	/* st74: WHERE THE OVERLAY OPENS DOES NOT DEPEND ON WHERE IT WAS LEFT.
	 * Sent to a stem, shut, opened again: the master, acknowledged as the
	 * master. And with an effect LATCHED on that stem the one exception:
	 * it is left where it is sounding, and the acknowledgement says so. */
	rig_init(&r);
	fx_chord(&r);
	target_gesture(&r, 1u, 700u);
	CHECK(r.fxo.scope == ST_FX_SCOPE_STEM && r.fxo.target_stem == 1u, "setup: on stem 2");
	fx_chord(&r);
	CHECK(!r.fxo.fx_open && r.closes == 1, "setup: the overlay is shut");
	fx_chord(&r);
	CHECK(r.fxo.fx_open && r.fxo.scope == ST_FX_SCOPE_GLOBAL,
	      "reopened with nothing latched: the master, not the stem it was left on");
	CHECK(r.entry_acks == 2 && r.entry_ack_all,
	      "and acknowledged as the master (entry acks=%d)", r.entry_acks);
	target_gesture(&r, 1u, 700u);
	latch_gesture(&r, ST_FX_ECHO);
	CHECK(r.fxo.latch_mask == ST_FX_BIT(ST_FX_ECHO) && r.fxo.scope == ST_FX_SCOPE_STEM,
	      "setup: echo latched on stem 2");
	fx_chord(&r);
	r.watch = ST_FX_BIT(ST_FX_ECHO);
	r.watch_dropouts = 0;
	fx_chord(&r);
	CHECK(r.fxo.fx_open && r.fxo.scope == ST_FX_SCOPE_STEM && r.fxo.target_stem == 1u,
	      "reopened with an effect latched: the rack is left on the stem it is "
	      "sounding on (target=%u)", (unsigned)r.fxo.target_stem);
	CHECK(r.entry_acks == 3 && !r.entry_ack_all,
	      "and the acknowledgement names that stem, not the master (entry acks=%d)",
	      r.entry_acks);
	CHECK(r.fxo.latch_mask == ST_FX_BIT(ST_FX_ECHO) && r.watch_dropouts == 0,
	      "the latched echo never dropped out across the close and the reopen (%d "
	      "passes)", r.watch_dropouts);

	/* overlay shut: a long FUNCTION + Track press is what it was before st72 */
	rig_init(&r);
	target_gesture(&r, 1u, 700u);
	CHECK(r.target_changes == 0 && r.fxo.latch_mask == 0u && r.target_acks == 0,
	      "overlay shut: a held FUNCTION + Track is not a target, not a latch, and "
	      "not acknowledged");
	r.fn = true;
	run(&r, 80u);
	r.ain0 = T_BTN[1];
	run(&r, 700u);
	r.ain0 = T_IDLE;
	run(&r, 100u);
	trk_tap(&r, 1u);
	r.fn = false;
	run(&r, 160u);
	CHECK(r.reversed == 0x2u,
	      "overlay shut: a long press then a tap is still the reverse it always was "
	      "(0x%x)", r.reversed);
}

static void case_overlay_entry_and_exit_touch_nothing(void)
{
	rig_t r;
	int i;

	CASE("opening and closing the overlay six times over a latched loop, a "
	     "reversed stem and a moved pitch changes none of them");
	rig_init(&r);
	latch_loop(&r);
	reverse_gesture(&r, 3u);
	rocker_click(&r, A_RUP);
	CHECK(loop_latched(&r) && r.reversed == 0x8u && r.pitch_up == 1,
	      "setup: loop latched, stem 4 reversed, pitch up one");
	{
		const uint8_t idx0 = r.ctl.loop.length_index;
		const int rev0 = r.reverse_toggles;

		for (i = 0; i < 6; i++) {
			fx_chord(&r);
		}
		CHECK(r.opens == 3 && r.closes == 3, "three opens, three closes (%d, %d)",
		      r.opens, r.closes);
		CHECK(loop_latched(&r) && r.ctl.loop.length_index == idx0 && r.resizes == 0 &&
		      r.loop_exits == 0,
		      "the loop: still latched, same length");
		CHECK(r.reverse_toggles == rev0 && r.reversed == 0x8u, "the reverse: untouched");
		CHECK(r.pitch_up == 1 && r.pitch_down == 0, "the pitch: untouched");
		CHECK(r.play_taps == 0 && r.master_events == 0 && r.solo_seen == 0u,
		      "no transport tap, no volume step, no solo (%d, %d, 0x%x)", r.play_taps,
		      r.master_events, r.solo_seen);
	}
}

/*
 * st75: LEAVING FX MODE IS ANSWERED AS ENTERING IT IS. All eight LEDs, twice,
 * whatever the target was -- it is the mode that is being stated -- and then
 * ordinary playback's lights with nothing of the overlay left on them.
 */
static void case_exit_is_acknowledged(void)
{
	rig_t r;
	st_led_frame_t led, plain;
	uint32_t t0, i;
	unsigned flashes = 0u, on_all = 0u, on_some = 0u, dark_all = 0u;
	bool was_on = false, differs_after = false;
	int entry0, target0;

	CASE("leaving FX mode: all eight LEDs flash twice, as on entry, whatever the "
	     "target was; then the lights are ordinary playback's at once");
	rig_init(&r);
	fx_chord(&r);
	/* name a stem, so that the target is NOT the master when we leave */
	r.fn = true;
	run(&r, 40u);
	r.ain0 = T_3;
	run(&r, ST_CTL_FN_HOLD_MS + 80u);
	r.ain0 = T_IDLE;
	run(&r, 60u);
	r.fn = false;
	run(&r, 400u);
	CHECK(r.fxo.fx_open && r.fxo.scope == ST_FX_SCOPE_STEM && r.fxo.target_stem == 2u &&
	      r.exit_acks == 0,
	      "setup: FX mode open, the target is stem 3 (scope %d stem %u), nothing "
	      "acknowledged as an exit yet (%d)", (int)r.fxo.scope,
	      (unsigned)r.fxo.target_stem, r.exit_acks);
	entry0 = r.entry_acks;
	target0 = r.target_acks;

	/* the chord, by hand, so the passes after it can be watched */
	r.ain1 = A_BOTH;
	run(&r, 160u);
	r.ain1 = A_IDLE;
	for (i = 0; i < 40u && r.fxo.fx_open; i++) {
		pass(&r);
	}
	CHECK(!r.fxo.fx_open && r.closes == 1 && r.exit_acks == 1,
	      "the chord closed the overlay and that was stated once (closes=%d exit "
	      "acks=%d)", r.closes, r.exit_acks);
	CHECK(r.ack_live && r.ack_all && r.entry_acks == entry0 && r.target_acks == target0,
	      "on ALL EIGHT -- not on stem 3's LED -- and as an exit: no entry and no "
	      "target statement was counted (all=%d entry %d->%d target %d->%d)",
	      (int)r.ack_all, entry0, r.entry_acks, target0, r.target_acks);
	CHECK(r.fxo.scope == ST_FX_SCOPE_STEM && r.fxo.target_stem == 2u,
	      "and leaving moved nothing: the target is still stem 3");
	t0 = r.ack_ms0;
	while ((uint32_t)(r.now - t0) < ST_LED_ACK_TOTAL_MS) {
		unsigned lit = 0u, k;

		led_frame_ack(&r, &led, true);
		for (k = 0; k < ST_LED_COUNT; k++) {
			if (led.level[k] == ST_LED_MAX) {
				lit++;
			}
		}
		if (lit == ST_LED_COUNT) {
			on_all++;
			if (!was_on) {
				flashes++;
			}
			was_on = true;
		} else {
			unsigned any = 0u;

			for (k = 0; k < ST_LED_COUNT; k++) {
				any += led.level[k] != 0u;
			}
			if (any != 0u) {
				on_some++;
			} else {
				dark_all++;
			}
			was_on = false;
		}
		pass(&r);
	}
	CHECK(flashes == 2u && on_some == 0u && on_all >= 4u && dark_all >= 4u,
	      "over its %u ms: %u flashes (want 2), each on all eight at full brightness "
	      "(%u frames), dark between and around them (%u), and no frame with only "
	      "some of the LEDs lit (%u)", (unsigned)ST_LED_ACK_TOTAL_MS, flashes, on_all,
	      dark_all, on_some);
	/* afterwards: exactly what playback draws with no overlay and no ack */
	for (i = 0; i < 60u; i++) {
		pass(&r);
		led_frame_ack(&r, &led, true);
		led_frame_ack(&r, &plain, false);
		if (memcmp(&led, &plain, sizeof(led)) != 0) {
			differs_after = true;
		}
	}
	CHECK(!differs_after && !r.fxo.fx_open,
	      "after it the frame is ordinary playback's, on the first pass and every one "
	      "after");
	/* and entering again is still the entry's statement, not an exit's */
	run(&r, 300u);
	fx_chord(&r);
	CHECK(r.fxo.fx_open && r.entry_acks == entry0 + 1 && r.exit_acks == 1,
	      "opening again is an entry (entry acks %d, exit acks %d)", r.entry_acks,
	      r.exit_acks);
}

/*
 * st71: FX DURING A MOMENTARY LOOP. The hardware finding was exact: FX works
 * in ordinary playback and in a latched loop, and cannot be used while PLAY
 * is holding a momentary one. PLAY is the top of the Track ladder and the
 * decoder read everything at or above it as "PLAY, Tracks unknown".
 *
 * Every reading below is one the ladder can physically produce: rail0().
 */
static void case_fx_during_a_momentary_loop(void)
{
	rig_t r;
	unsigned k;

	CASE("a momentary loop held with PLAY: each effect engages and releases under "
	     "it, and the loop is PLAY's throughout");
	rig_init(&r);
	fx_chord(&r);
	r.ain0 = rail0(0u, true);
	run(&r, 700u);
	CHECK(r.co.loop_active && !r.co.loop_latched && r.loop_enters == 1,
	      "setup: PLAY held, a momentary loop, overlay open");

	for (k = 0; k < 4u; k++) {
		r.ain0 = rail0((uint8_t)(1u << k), true);
		run(&r, 120u);
		CHECK(r.fxo.active_mask == ST_FX_BIT(k),
		      "Track %u pressed under PLAY (rail %d) engages effect %u (active=0x%x)",
		      k + 1u, rail0((uint8_t)(1u << k), true), k, r.fxo.active_mask);
		CHECK(r.co.loop_active && r.loop_exits == 0,
		      "and the loop is still being held");
		r.ain0 = rail0(0u, true);
		run(&r, 120u);
		CHECK(r.fxo.active_mask == 0u, "released under PLAY: effect %u off", k);
	}
	CHECK(r.loop_enters == 1 && r.loop_exits == 0 && r.play_taps == 0,
	      "one loop, never exited, the transport never tapped (%d, %d, %d)",
	      r.loop_enters, r.loop_exits, r.play_taps);
	CHECK(r.solo_seen == 0u && r.master_events == 0 && r.pitch_up == 0 &&
	      r.pitch_down == 0 && r.resizes == 0,
	      "no solo, volume, pitch or resize from any of it");

	/* the hand order a player actually uses: effect down, THEN PLAY lifted */
	r.ain0 = rail0(0x2u, true);
	run(&r, 120u);
	r.watch = ST_FX_BIT(ST_FX_ECHO);
	r.watch_dropouts = 0;
	r.ain0 = T_2;                   /* PLAY lifted, finger still on Track 2 */
	run(&r, 200u);
	CHECK(!r.co.loop_active && r.loop_exits == 1,
	      "PLAY lifted with the echo still held: the momentary loop is released");
	CHECK(r.watch_dropouts == 0, "and the echo never dropped across it (%d passes)",
	      r.watch_dropouts);
	r.ain0 = T_IDLE;
	run(&r, 160u);
	CHECK(r.fxo.active_mask == 0u, "Track 2 lifted: off");

	/* Volume under PLAY is the loop's, even with an effect held under PLAY */
	r.watch = 0u;
	r.ain0 = rail0(0u, true);
	run(&r, 700u);
	r.ain0 = rail0(0x1u, true);
	run(&r, 120u);
	{
		const int rz = r.resizes;

		vol_tap(&r, A_VDOWN, 150u);
		CHECK(r.resizes == rz + 1 && r.macro_steps[ST_FX_FILTER] == 0,
		      "PLAY + Track 1 + Vol-: the loop halves; the filter's parameter does "
		      "not move (resizes +%d, steps %d)", r.resizes - rz,
		      r.macro_steps[ST_FX_FILTER]);
	}
	CHECK((r.fxo.active_mask & ST_FX_BIT(ST_FX_FILTER)) != 0u, "the filter is still held");

	/* TWO Tracks under PLAY is a voltage the decoder does not claim: PLAY
	 * stays PLAY, and what was held stays held -- nothing is invented */
	r.ain0 = rail0(0x5u, true);
	run(&r, 160u);
	CHECK(r.co.loop_active && r.fxo.active_mask == ST_FX_BIT(ST_FX_FILTER),
	      "PLAY + Track 1 + Track 3 (rail %d): still the loop, still only the filter "
	      "(active=0x%x)", rail0(0x5u, true), r.fxo.active_mask);
	r.ain0 = rail0(0x1u, true);
	run(&r, 120u);
	r.ain0 = rail0(0u, true);
	run(&r, 120u);
	CHECK(r.fxo.active_mask == 0u && r.co.loop_active, "both lifted under PLAY: off");
	r.ain0 = T_IDLE;
	run(&r, 200u);

	/* Two effects held as a chord, THEN PLAY over them: a voltage with no
	 * row. Both must stay exactly as they were for as long as PLAY hides
	 * them, and still be there when it lifts. */
	r.ain0 = T_13;
	run(&r, 120u);
	CHECK(r.fxo.active_mask == (ST_FX_BIT(ST_FX_FILTER) | ST_FX_BIT(ST_FX_DIRT)),
	      "setup: Track 1 + Track 3 held (active=0x%x)", r.fxo.active_mask);
	r.watch = ST_FX_BIT(ST_FX_FILTER) | ST_FX_BIT(ST_FX_DIRT);
	r.watch_dropouts = 0;
	r.ain0 = rail0(0x5u, true);
	run(&r, 700u);
	CHECK(r.co.loop_active, "PLAY over the chord: a momentary loop");
	r.ain0 = T_13;
	run(&r, 200u);
	CHECK(r.watch_dropouts == 0,
	      "the two held effects never dropped while PLAY hid them (%d passes)",
	      r.watch_dropouts);
	r.watch = 0u;
	r.ain0 = T_IDLE;
	run(&r, 200u);
	CHECK(r.fxo.active_mask == 0u, "and both release when the chord is lifted");

	/* overlay shut: the same buttons under PLAY are solos again */
	fx_chord(&r);
	r.solo_seen = 0u;
	r.ain0 = rail0(0u, true);
	run(&r, 700u);
	r.ain0 = rail0(0x4u, true);
	run(&r, 120u);
	CHECK(!r.fxo.fx_open && r.co.track_mask == 0x4u && r.co.loop_active,
	      "overlay shut, PLAY + Track 3: stem 3 soloed inside the momentary loop "
	      "(mask 0x%x)", r.co.track_mask);
	r.ain0 = rail0(0u, true);
	run(&r, 120u);
	CHECK(r.co.track_mask == 0u, "released under PLAY: the solo ends");
	r.ain0 = T_IDLE;
	run(&r, 200u);
	CHECK(r.play_taps == 0, "and none of those PLAY holds was a transport tap (%d)",
	      r.play_taps);
}

/*
 * THE LOOP CHASE THROUGH FX MODE. Two devices given the same loop; one of
 * them also opens the overlay, holds and latches effects, and closes it
 * again. At every control pass the chase LED must be the same LED on both.
 */
#define CHASE_PASSES 1500
static void chase_run(bool with_fx, int8_t *chase, uint8_t *open_at, uint32_t *play_at)
{
	rig_t r;
	st_led_frame_t led;
	int i, k;

	rig_init(&r);
	latch_loop(&r);
	for (i = 0; i < CHASE_PASSES; i++) {
		if (with_fx) {
			/* a scripted performance, none of it on the loop's controls */
			if (i == 100)  r.ain1 = A_BOTH;          /* open */
			if (i == 120)  r.ain1 = A_IDLE;
			if (i == 200)  r.ain0 = T_2;             /* hold the echo */
			if (i == 420)  r.ain0 = T_IDLE;
			if (i == 500)  r.ain0 = T_13;            /* filter + distortion */
			if (i == 530)  r.ain1 = A_VUP;           /* ...and their parameter */
			if (i == 560)  r.ain1 = A_IDLE;
			if (i == 700)  r.ain0 = T_IDLE;
			if (i == 800)  r.ain1 = A_BOTH;          /* close */
			if (i == 820)  r.ain1 = A_IDLE;
			if (i == 1000) r.ain1 = A_BOTH;          /* open again */
			if (i == 1020) r.ain1 = A_IDLE;
			if (i == 1100) r.ain0 = T_4;
			if (i == 1300) r.ain0 = T_IDLE;
		}
		pass(&r);
		led_frame(&r, &led);
		/* THE CHASE LED: at or above ST_LED_MAX - ST_LED_FX_DIP (full,
		 * or full less the dip of an effect sharing it -- st71), which
		 * no effect's own light can reach. */
		chase[i] = -1;
		for (k = 0; k < 4; k++) {
			if (led.level[k] >= ST_LED_MAX - ST_LED_FX_DIP) {
				chase[i] = (chase[i] < 0) ? (int8_t)k : (int8_t)-2;
			}
		}
		open_at[i] = r.fxo.fx_open ? 1u : 0u;
		play_at[i] = r.play;
	}
}

static void case_loop_chase_through_fx_mode(void)
{
	static int8_t  chase_a[CHASE_PASSES], chase_b[CHASE_PASSES];
	static uint8_t open_a[CHASE_PASSES], open_b[CHASE_PASSES];
	static uint32_t play_a[CHASE_PASSES], play_b[CHASE_PASSES];
	int i, differ = 0, none = 0, multi = 0, open_passes = 0, steps = 0, first_bad = -1;

	CASE("the loop chase with the overlay opened, used and closed over it: the same "
	     "LED, on every pass, as a device that never opened it");
	chase_run(false, chase_a, open_a, play_a);
	chase_run(true, chase_b, open_b, play_b);
	for (i = 0; i < CHASE_PASSES; i++) {
		if (chase_a[i] != chase_b[i] || play_a[i] != play_b[i]) {
			differ++;
			if (first_bad < 0) first_bad = i;
		}
		if (chase_b[i] == -1) none++;
		if (chase_b[i] == -2) multi++;
		if (open_b[i]) open_passes++;
		if (i > 0 && chase_a[i] != chase_a[i - 1]) steps++;
	}
	CHECK(open_passes > 600, "setup: the overlay was open for %d of %d passes", open_passes,
	      CHASE_PASSES);
	CHECK(steps >= 12, "setup: the chase stepped %d times (12 s of loop)", steps);
	CHECK(differ == 0,
	      "the chase LED and the playhead are identical on all %d passes (%d differ, "
	      "first at pass %d: LED %d vs %d)", CHASE_PASSES, differ, first_bad,
	      first_bad >= 0 ? chase_a[first_bad] : 0, first_bad >= 0 ? chase_b[first_bad] : 0);
	CHECK(none == 0, "there is a chase LED on every pass, overlay open or shut (%d "
	      "without)", none);
	CHECK(multi == 0, "and exactly one LED is in the chase's brightness range: the "
	      "effects' lights stay under it (%d passes with two)", multi);
}

/*
 * st71: THE CHASE SHOWS THE DIVISION THAT IS ACTUALLY LOOPING. From the st70
 * hardware session: "the LED indication initially shows all four
 * subdivisions, but after increasing or decreasing the loop length, I cannot
 * return to that original state". The chase is the playhead's beat, so it
 * visits as many LEDs as the loop has beats -- provided every press that was
 * meant to resize it did.
 */
static unsigned chase_leds_seen(rig_t *r, uint32_t ms)
{
	const uint32_t end = r->now + ms;
	st_led_frame_t led;
	unsigned seen = 0, k;

	while ((int32_t)(end - r->now) > 0) {
		pass(r);
		led_frame(r, &led);
		for (k = 0; k < 4u; k++) {
			if (led.level[k] >= ST_LED_MAX - ST_LED_FX_DIP) {
				seen |= 1u << k;
			}
		}
	}
	return seen;
}

static unsigned bits(unsigned v)
{
	unsigned n = 0;

	for (; v != 0u; v &= v - 1u) {
		n++;
	}
	return n;
}

static void case_chase_shows_the_division(void)
{
	static const uint32_t press_ms[] = { 90u, 150u, 190u, 400u };
	unsigned p;

	CASE("the chase visits four LEDs for a bar, two for half, one for a quarter -- "
	     "and four again after resizing back, whatever the press length");
	for (p = 0; p < 4u; p++) {
		rig_t r;
		unsigned n;

		rig_init(&r);
		latch_loop(&r);
		n = bits(chase_leds_seen(&r, 6000u));
		CHECK(n == 4u, "%u ms presses: one bar shows %u LEDs", (unsigned)press_ms[p], n);
		r.fn = true;
		run(&r, 100u);
		vol_tap(&r, A_VDOWN, press_ms[p]);
		n = bits(chase_leds_seen(&r, 6000u));
		/* a loop that starts mid-beat straddles one more beat than it
		 * is long, so half a bar is two or three LEDs */
		CHECK(r.ctl.loop.length_index == 2u && (n == 2u || n == 3u),
		      "%u ms: after Vol-, half a bar shows %u LEDs (division %u)",
		      (unsigned)press_ms[p], n, (unsigned)r.ctl.loop.length_index);
		vol_tap(&r, A_VDOWN, press_ms[p]);
		n = bits(chase_leds_seen(&r, 6000u));
		CHECK(r.ctl.loop.length_index == 1u && (n == 1u || n == 2u),
		      "%u ms: after Vol- again, a quarter bar shows %u LED(s)",
		      (unsigned)press_ms[p], n);
		vol_tap(&r, A_VUP, press_ms[p]);
		vol_tap(&r, A_VUP, press_ms[p]);
		n = bits(chase_leds_seen(&r, 6000u));
		CHECK(r.ctl.loop.length_index == 3u && n == 4u,
		      "%u ms: after Vol+ twice, one bar again: %u LEDs (division %u)",
		      (unsigned)press_ms[p], n, (unsigned)r.ctl.loop.length_index);
		CHECK(r.resizes == 4, "%u ms: four presses, four resizes (%d)",
		      (unsigned)press_ms[p], r.resizes);
	}
}

/*
 * EVERY COMBINATION of the four layers -- pitch moved, a loop latched, a stem
 * reversed, an effect latched -- and from each one, every capability the
 * contract names is exercised and must still do its one thing.
 */
static void case_every_combination(void)
{
	unsigned combo;

	CASE("all 16 combinations of pitch / loop / reverse / FX: from each, every "
	     "control still does exactly its own thing");
	for (combo = 0; combo < 16u; combo++) {
		const bool with_pitch = (combo & 1u) != 0u;
		const bool with_loop  = (combo & 2u) != 0u;
		const bool with_rev   = (combo & 4u) != 0u;
		const bool with_fx    = (combo & 8u) != 0u;
		rig_t r;
		int ev;

		rig_init(&r);
		if (with_pitch) {
			rocker_click(&r, A_RDOWN);
		}
		if (with_loop) {
			latch_loop(&r);
		}
		if (with_rev) {
			reverse_gesture(&r, 1u);
		}
		if (with_fx) {
			fx_chord(&r);
			latch_gesture(&r, ST_FX_ECHO);
			fx_chord(&r);                /* shut again: the latch stays */
		}
		CHECK(r.pitch_down == (with_pitch ? 1 : 0) && loop_latched(&r) == with_loop &&
		      r.reversed == (with_rev ? 0x2u : 0u) &&
		      r.fxo.latch_mask == (with_fx ? ST_FX_BIT(ST_FX_ECHO) : 0u) &&
		      !r.fxo.fx_open && r.master_events == 0 && r.solo_seen == 0u,
		      "combo %u: setup is exactly pitch=%d loop=%d rev=%d fx=%d", combo,
		      with_pitch, with_loop, with_rev, with_fx);

		/* 1. pitch */
		ev = r.pitch_up;
		rocker_click(&r, A_RUP);
		CHECK(r.pitch_up == ev + 1, "combo %u: the rocker is a pitch step", combo);

		/* 2. master volume, overlay shut */
		ev = r.master_events;
		vol_tap(&r, A_VUP, 64u);
		CHECK(r.master_events == ev + 1 && r.resizes == 0,
		      "combo %u: Vol+ alone is one master step", combo);

		/* 3. reverse, overlay shut: switch to stem 4, then release */
		reverse_gesture(&r, 3u);
		CHECK(r.reversed == 0x8u, "combo %u: reverse engages / switches (0x%x)", combo,
		      r.reversed);
		reverse_gesture(&r, 3u);
		CHECK(r.reversed == 0u, "combo %u: and releases", combo);

		/* 4. the overlay, and everything inside it */
		fx_chord(&r);
		CHECK(r.fxo.fx_open, "combo %u: the chord opens the overlay", combo);
		r.ain0 = T_1;
		run(&r, 120u);
		CHECK((r.fxo.active_mask & ST_FX_BIT(ST_FX_FILTER)) != 0u,
		      "combo %u: Track 1 engages the filter", combo);
		ev = r.macro_steps[ST_FX_FILTER];
		vol_tap(&r, A_VUP, 64u);
		CHECK(r.macro_steps[ST_FX_FILTER] == ev + 1,
		      "combo %u: effect + Vol+ is its parameter", combo);
		r.ain0 = T_IDLE;
		run(&r, 120u);
		CHECK((r.fxo.active_mask & ST_FX_BIT(ST_FX_FILTER)) == 0u,
		      "combo %u: and it releases", combo);
		latch_gesture(&r, ST_FX_DIRT);
		CHECK((r.fxo.latch_mask & ST_FX_BIT(ST_FX_DIRT)) != 0u,
		      "combo %u: FUNCTION + one tap latches", combo);
		reverse_gesture(&r, 0u);
		CHECK(r.reversed == 0x1u, "combo %u: reverse engages with the overlay open",
		      combo);
		ev = r.target_changes;
		target_gesture(&r, 2u, 700u);
		CHECK(r.target_changes == ev + 1 && r.fxo.scope == ST_FX_SCOPE_STEM &&
		      r.fxo.target_stem == 2u,
		      "combo %u: FUNCTION + a held Track names the FX target", combo);
		{
			const int e0 = r.scr_engages, p0 = r.pitch_up + r.pitch_down;
			const int c0 = r.legacy_chops, t0 = r.legacy_tap_tempo;

			ev = r.target_changes;
			r.fn = true;
			run(&r, 100u);
			rocker_click(&r, A_RUP);
			r.fn = false;
			run(&r, 160u);
			CHECK(r.scr_engages == e0 + 1 && r.scr_releases == r.scr_engages,
			      "combo %u: FUNCTION + rocker is a hand on the tape, and lets go "
			      "(engages %d releases %d)", combo, r.scr_engages, r.scr_releases);
			CHECK(r.target_changes == ev && r.pitch_up + r.pitch_down == p0 &&
			      r.legacy_chops == c0 && r.legacy_tap_tempo == t0,
			      "combo %u: and is nothing else -- no target, pitch, chop or tap "
			      "tempo", combo);
		}
		ev = r.pitch_up;
		rocker_click(&r, A_RUP);
		CHECK(r.pitch_up == ev + 1, "combo %u: the bare rocker is still pitch", combo);

		/* 5. the loop, with the overlay open */
		if (with_loop) {
			ev = r.resizes;
			r.fn = true;
			run(&r, 100u);
			vol_tap(&r, A_VDOWN, 100u);
			r.fn = false;
			run(&r, 160u);
			CHECK(r.resizes == ev + 1, "combo %u: FUNCTION + Vol- resizes the loop",
			      combo);
			r.ain0 = T_PLAY;
			run(&r, 160u);
			r.ain0 = T_IDLE;
			run(&r, 200u);
			CHECK(!r.co.loop_active, "combo %u: PLAY releases the loop", combo);
		} else {
			latch_loop(&r);
			CHECK(loop_latched(&r), "combo %u: a loop can be entered and latched",
			      combo);
			ev = r.resizes;
			r.ain0 = T_PLAY;
			run(&r, 200u);
			r.ain0 = T_IDLE;
			run(&r, 200u);
			CHECK(!r.co.loop_active && r.resizes == ev,
			      "combo %u: and released", combo);
		}

		/* what must have survived all of that */
		CHECK(r.fxo.fx_open && r.reversed == 0x1u &&
		      (r.fxo.latch_mask & ST_FX_BIT(ST_FX_DIRT)) != 0u &&
		      ((r.fxo.latch_mask & ST_FX_BIT(ST_FX_ECHO)) != 0u) == with_fx,
		      "combo %u: overlay open, stem 1 reversed, both latches as left "
		      "(latch=0x%x rev=0x%x)", combo, r.fxo.latch_mask, r.reversed);
		CHECK(r.master_events == 1 && r.solo_seen == 0u && r.legacy_chops == 0 &&
		      r.pitch_down == (with_pitch ? 1 : 0),
		      "combo %u: exactly the one intended volume step; no solo, no chop, no "
		      "stray pitch (events=%d solo=0x%x chop=%d down=%d)", combo,
		      r.master_events, r.solo_seen, r.legacy_chops, r.pitch_down);
	}
}

int main(void)
{
	printf("== FX / loop / reverse / volume composition ==\n");
	case_engage_inside_a_latched_loop();
	case_resize_while_fx_is_active();
	case_target_walk_without_a_loop();
	case_play_does_not_drop_a_held_effect();
	case_momentary_loop_resize_with_fx_latched();
	case_global_entry_under_a_latched_loop();
	case_volume_alone_is_still_master_volume();
	case_parameter_gesture();
	case_rocker_is_always_pitch();
	case_fx_without_a_loop();
	case_a_loop_released_leaves_fx_alone();
	case_reverse_inside_fx_mode();
	case_one_tap_latches_two_reverse();
	case_target_walk_in_a_loop();
	case_overlay_entry_and_exit_touch_nothing();
	case_fx_during_a_momentary_loop();
	case_loop_chase_through_fx_mode();
	case_chase_shows_the_division();
	case_exit_is_acknowledged();
	case_every_combination();

	printf("\n");
	if (g_failures != 0) {
		printf("FX COMPOSITION GATE FAILED (%d cases, %d checks, %d failures)\n",
		       g_cases, g_checks, g_failures);
		return 1;
	}
	printf("FX COMPOSITION GATE PASSED (%d cases, %d checks, 0 failures)\n", g_cases,
	       g_checks);
	printf("NOTE: control routing only -- real overlay, dispatcher, loop engine,\n"
	       "ladders and LED decision; the ADC is modelled and nothing is heard.\n");
	return 0;
}
