/*
 * test_fx_compose_gate.c -- FX, LOOP, REVERSE AND VOLUME ON THE SAME BUTTONS
 * (st69).
 *
 * The question this answers: with a loop running and the FX overlay open,
 * does every press do exactly ONE thing, and the thing the player meant?
 *
 * WHAT IS REAL AND WHAT IS MODELLED.
 *
 *   REAL PRODUCTION CODE, linked or included unchanged:
 *     st_fx_ctl.c      the overlay: chord, scope, target, momentary, latch,
 *                      and st69's parameter gesture
 *     st_ctl.c         the loop / track / reverse dispatcher
 *     st_loop.c        the loop engine it drives
 *     st_ladder.c      the PLAY + Track rail decode -- BOTH instances main.c
 *                      keeps: the dispatcher's own and the overlay's
 *     st_vol_route.h   who a Volume press belongs to, and the master step
 *     st_vol_ladder.h  the AIN1 band decode
 *     st_led_mvp.c     the LED frame the device would draw
 *
 *   TRANSCRIBED from main.c's control pass (pinned by the wiring check):
 *     the ORDER -- overlay ladder -> st_vol_route_overlay_in ->
 *     st_fx_ctl_service -> st_vol_route_loop_tap -> consumption ->
 *     st_ctl_service -> the FUNCTION branch's `continue` -> master volume --
 *     and which st_fx_in_t field is fed from where.
 *
 *   MODELLED: the two ADC rails, as one reading per 8 ms pass. Readings are
 *   the measured band centres; edges are instantaneous. test_vol_route_gate.c
 *   is where edges that dwell in a neighbouring band are tested.
 *
 *   NOT HERE: audio. An active effect is a bit in a mask, not a sound.
 *   test_fx_gate.c checks what the rack does with that mask.
 *
 * Built with -DFXC_ST68 this compiles against the st68 overlay (no
 * track_hidden, no loop_owns_volume, no parameters) and transcribes st68's
 * pass. That is the BEFORE: run it to see which of these st68 failed.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "st_ctl.h"
#include "st_fx_ctl.h"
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

#define PASS_MS 8u
#define FPB     30733u
#define SONG    (FPB * 4u * 400u)

typedef struct {
	st_vol_route_t vr;
	st_fx_ctl_t    fx;
	st_fx_out_t    fxo;
	st_ctl_t       ctl;
	st_ctl_out_t   co;
	st_ladder_t    fxlad;        /* the overlay's own ladder */
	uint32_t       now;
	uint32_t       frame;
	int            ain1, ain0;
	bool           fn;
	/* what happened, accumulated */
	int            master_steps, master_events;
	int            resizes, loop_enters, loop_latches, loop_exits;
	int            play_taps, reverse_toggles;
	int            pitch_up, pitch_down;
	int            opens, closes, target_changes;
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
	st_ladder_reset(&r->fxlad);
	r->frame = 1000000u;
	r->ain1 = A_IDLE;
	r->ain0 = T_IDLE;
}

/* ONE control pass, in main.c's order. */
static void pass(rig_t *r)
{
	const int st_trk_raw = r->ain0;
	const int st_vol_raw = r->ain1;
	enum vol_btn st_vraw = st_vol_decode(st_vol_raw);
	enum vol_btn st_vdeb;
	st_fx_in_t fi;
	st_ctl_in_t ci;
	int tap;
	unsigned e;

	st_ladder_update(&r->fxlad, st_trk_raw);

	st_vdeb = st_vol_route_overlay_in(&r->vr, st_vraw, r->co.vol_owned);
	memset(&fi, 0, sizeof(fi));
	{
		const bool chord = (st_vdeb == VOL_BOTH);

		fi.vol_minus_down = chord || (st_vdeb == VOL_DOWN);
		fi.vol_plus_down  = chord || (st_vdeb == VOL_UP);
	}
	fi.function_down = r->fn;
	fi.track_down    = st_ladder_mask(&r->fxlad);
#ifndef FXC_ST68
#ifndef FXC_NO_HIDDEN
	fi.track_hidden     = st_ladder_play(&r->fxlad);
#endif
#ifndef FXC_NO_LOOP_OWNS
	fi.loop_owns_volume = r->co.vol_owned;
#endif
#endif
	fi.now_ms        = r->now;
	st_fx_ctl_service(&r->fx, &fi, &r->fxo);
	tap = st_vol_route_loop_tap(&r->vr, r->fxo.vol_minus_fire, r->fxo.vol_plus_fire,
				    r->co.vol_owned);
	if (r->fxo.vol_minus_consumed || r->fxo.vol_plus_consumed) {
		st_vraw = VOL_NONE;
	}

	memset(&ci, 0, sizeof(ci));
	ci.ladder_raw          = st_trk_raw;
	ci.track_consumed_mask = r->fxo.track_consumed;
	ci.vol_dir         = (st_vraw == VOL_DOWN) ? -1 : (st_vraw == VOL_UP) ? 1 : 0;
	ci.vol_tap_dir     = (int8_t)tap;
	ci.function_down   = r->fn;
	ci.stem_song       = true;
	ci.playing         = true;
	ci.song_frame      = r->frame;
	ci.song_frames     = SONG;
	ci.frames_per_beat = FPB;
	ci.now_ms          = r->now;
	st_ctl_service(&r->ctl, &ci, &r->co);

	if (r->co.loop_resize)    r->resizes++;
	if (r->co.loop_enter)     r->loop_enters++;
	if (r->co.loop_latch)     r->loop_latches++;
	if (r->co.loop_exit)      r->loop_exits++;
	if (r->co.play_tap)       r->play_taps++;
	if (r->co.reverse_toggle) r->reverse_toggles++;
	r->solo_seen |= r->co.track_mask;

	if (r->fxo.opened)         r->opens++;
	if (r->fxo.closed)         r->closes++;
	if (r->fxo.target_changed) r->target_changes++;
#ifndef FXC_ST68
	for (e = 0; e < ST_FX_COUNT; e++) {
		if ((r->fxo.macro_stepped & ST_FX_BIT(e)) != 0u) {
			r->macro_steps[e]++;
		}
	}
#else
	(void)e;
#endif
	if ((r->fxo.active_mask & r->watch) != r->watch) {
		r->watch_dropouts++;
	}

	/* main.c's FUNCTION branch: an unconsumed FUNCTION hold `continue`s the
	 * pass before master volume is serviced at all. */
	if (!(r->fn && !r->co.function_consumed)) {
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

	r->frame += 48u * PASS_MS;
	r->now += PASS_MS;
}

static void run(rig_t *r, uint32_t ms)
{
	uint32_t t;

	for (t = 0; t < ms; t += PASS_MS) {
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

	memset(&in, 0, sizeof(in));
	in.song_selected = true;
	in.playing       = true;
	in.loop_state    = r->co.loop_active
			   ? (r->co.loop_latched ? ST_LED_LOOP_LATCHED
						 : ST_LED_LOOP_MOMENTARY)
			   : ST_LED_LOOP_NONE;
	in.fx_open      = r->fxo.fx_open;
	in.fx_global    = r->fxo.scope == ST_FX_SCOPE_GLOBAL;
	in.fx_target    = r->fxo.target_stem;
	in.fx_momentary = r->fxo.momentary_mask;
	in.fx_latched   = r->fxo.latch_mask;
	in.fx_flash_on  = true;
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
	CHECK(led.level[ST_LED_TRACK_FIRST + ST_FX_FILTER] == ST_LED_MAX,
	      "its Track LED is lit");
	CHECK(led.level[ST_LED_SIDE_FIRST + r.fxo.target_stem] == ST_LED_MAX,
	      "and the targeted stem's side LED");
	for (i = 1; i < ST_LED_TRACK_COUNT; i++) {
		CHECK(led.level[i] == 0u, "Track LED %u, not sounding, is dark", i + 1u);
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
#ifndef FXC_ST68
	CHECK(r.macro_steps[ST_FX_FILTER] == 0,
	      "and the held filter's parameter did not move: FUNCTION was down");
#endif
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
	CHECK(r.target_changes == 2 && r.fxo.target_stem == 2u,
	      "two presses, two stems (changes=%d target=%u)", r.target_changes,
	      (unsigned)r.fxo.target_stem);
	CHECK(r.resizes == 0 && r.master_events == 0,
	      "no resize, no master step (%d, %d)", r.resizes, r.master_events);
#ifndef FXC_ST68
	CHECK(r.macro_steps[ST_FX_FILTER] == 0 &&
	      r.fxo.macro[ST_FX_FILTER] == ST_FX_MACRO_DEFAULT_FILTER,
	      "and the held effect's parameter did not move: FUNCTION makes it a walk");
#endif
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

	/* PLAY: the ladder now reads PLAY, the Track button is invisible */
	r.ain0 = T_PLAY;
	run(&r, 160u);
	CHECK(r.loop_exits == 1 && !r.co.loop_active, "the PLAY press released the loop");
	r.ain0 = T_3;                 /* PLAY lifted, finger still on Track 3 */
	run(&r, 200u);
	CHECK(r.watch_dropouts == 0,
	      "the held distortion stayed engaged through the whole PLAY press "
	      "(%d passes dropped)", r.watch_dropouts);
	CHECK(r.solo_seen == 0u, "and never soloed (0x%x)", r.solo_seen);

	/* PLAY held to a loop with the effect still (invisibly) held: Volume is
	 * the loop's resize, not the held effect's parameter */
	{
		const int resizes0 = r.resizes;

		r.ain0 = T_PLAY;
		run(&r, 700u);
		CHECK(r.co.loop_active, "PLAY held: a momentary loop");
		vol_tap(&r, A_VDOWN, 64u);
		vol_tap(&r, A_VDOWN, 300u);
		CHECK(r.resizes == resizes0 + 2,
		      "PLAY + Vol- twice with an effect held: two resizes (%d)",
		      r.resizes - resizes0);
#ifndef FXC_ST68
		CHECK(r.macro_steps[ST_FX_DIRT] == 0,
		      "and the held distortion's parameter did not move (%d)",
		      r.macro_steps[ST_FX_DIRT]);
#endif
		CHECK(r.master_events == 0, "nor master volume (%d)", r.master_events);
		CHECK(r.watch_dropouts == 0, "the effect is still engaged under PLAY");
	}

	/* now the other way: the finger leaves while PLAY hides it */
	r.ain0 = T_IDLE;              /* both lifted */
	r.watch = 0u;
	run(&r, 200u);
	CHECK(r.fxo.active_mask == 0u,
	      "an effect let go under PLAY is released as soon as the rail can be "
	      "read again (active=0x%x)", r.fxo.active_mask);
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

	CASE("FUNCTION + the Volume chord with a loop latched: GLOBAL scope, loop "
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

#ifndef FXC_ST68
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
#endif /* !FXC_ST68 */

int main(void)
{
	printf("== FX / loop / reverse / volume composition ==\n");
#ifdef FXC_ST68
	printf("(built against the st68 overlay: this is the BEFORE)\n");
#endif
	case_engage_inside_a_latched_loop();
	case_resize_while_fx_is_active();
	case_target_walk_without_a_loop();
	case_play_does_not_drop_a_held_effect();
	case_momentary_loop_resize_with_fx_latched();
	case_global_entry_under_a_latched_loop();
	case_volume_alone_is_still_master_volume();
#ifndef FXC_ST68
	case_parameter_gesture();
	case_rocker_is_always_pitch();
#endif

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
