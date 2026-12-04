/*
 * test_vol_route_gate.c -- MASTER VOLUME MAY CHANGE ONLY WHEN SOMEONE MEANT IT
 * (st68).
 *
 * WHAT IS REAL AND WHAT IS MODELLED.
 *
 *   REAL PRODUCTION CODE, linked or included unchanged:
 *     st_vol_route.h   who a Volume-rail press belongs to, and the master step
 *     st_vol_ladder.h  the AIN1 band decode
 *     st_fx_ctl.c      the FX overlay's chord machine (the thing that fired)
 *     st_ctl.c         the loop/track dispatcher
 *     st_loop.c        the loop engine it drives
 *     st_ladder.c      the PLAY/Track rail decode
 *
 *   TRANSCRIBED from main.c's control pass (pinned by the wiring check, J-6):
 *     the ORDER: decode -> st_vol_route_overlay_in -> st_fx_ctl_service ->
 *     consumption -> st_vol_route_loop_tap -> st_ctl_service ->
 *     st_vol_route_master; and the pitch rocker's fresh-click test, which reads
 *     the route's vcommit/vbefore.
 *
 *   MODELLED: the ADC. A press or release is a sequence of one reading per
 *   8 ms control pass, and the sequences here put one or two readings of an
 *   edge IN THE Vol- BAND -- what a resistor ladder does when the rail moves
 *   from idle to rocker-up (~1220) or Vol+ (~1825) and back. Whether real
 *   edges dwell there for one pass, two, or never is a hardware fact this gate
 *   cannot know; it tests both, and a dwell of three or more passes is
 *   indistinguishable from a real Vol- press by any means.
 *
 *   NOT HERE: audio. A master-volume step is counted, not heard. The
 *   transport gate checks that the loop seam's attenuation recovers.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "st_ctl.h"
#include "st_fx_ctl.h"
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

/* AIN1 levels (st_vol_ladder.h) */
#define A_IDLE   5
#define A_RDOWN  404
#define A_VDOWN  737
#define A_RUP    1220
#define A_VUP    1825
#define A_BOTH   2024
/* AIN0: PLAY (test_ctl.c's measured value) */
#define T_IDLE   0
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
	uint32_t       now;
	uint32_t       frame;
	int            ain1;         /* the AIN1 reading this pass */
	int            ain0;         /* the AIN0 reading this pass */
	bool           fn;           /* FUNCTION physically down */
	/* what happened */
	int            master_steps; /* sum of applied steps */
	int            master_events;
	int            resizes;
	int            pitch_up, pitch_down;
	int            fx_opens;
	bool           fx_was_open;
} rig_t;

static void rig_init(rig_t *r)
{
	memset(r, 0, sizeof(*r));
	st_vol_route_reset(&r->vr);
	st_ctl_reset(&r->ctl);
	r->frame = 1000000u;
	r->ain1 = A_IDLE;
	r->ain0 = T_IDLE;
}

/* ONE control pass, in main.c's order. */
static void pass(rig_t *r)
{
	enum vol_btn st_vraw = st_vol_decode(r->ain1);
	const int st_vol_raw = r->ain1;
	enum vol_btn st_vdeb;
	st_fx_in_t fi;
	st_ctl_in_t ci;
	int tap, step;

#ifdef VR_RAW_TO_OVERLAY
	st_vdeb = st_vraw;
	(void)st_vol_route_overlay_in(&r->vr, st_vraw, r->co.vol_owned);
#else
	st_vdeb = st_vol_route_overlay_in(&r->vr, st_vraw, r->co.vol_owned);
#endif
	memset(&fi, 0, sizeof(fi));
	{
		const bool chord = (st_vdeb == VOL_BOTH);

		fi.vol_minus_down = chord || (st_vdeb == VOL_DOWN);
		fi.vol_plus_down  = chord || (st_vdeb == VOL_UP);
	}
	fi.function_down = r->fn;
	fi.track_down    = 0u;
	fi.now_ms        = r->now;
	st_fx_ctl_service(&r->fx, &fi, &r->fxo);
	if (r->fxo.vol_minus_consumed || r->fxo.vol_plus_consumed) {
		st_vraw = VOL_NONE;
	}
	tap = st_vol_route_loop_tap(&r->vr, r->fxo.vol_minus_fire, r->fxo.vol_plus_fire,
				    r->co.vol_owned);

	memset(&ci, 0, sizeof(ci));
	ci.ladder_raw      = r->ain0;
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
	if (r->co.loop_resize) {
		r->resizes++;
	}

	step = st_vol_route_master(&r->vr, st_vraw, st_vol_decode(st_vol_raw) == VOL_NONE,
				   r->fxo.vol_minus_fire, r->fxo.vol_plus_fire,
				   r->co.vol_consumed, (int64_t)r->now);
	if (step != 0) {
		r->master_steps += step;
		r->master_events++;
	}

	/* main.c's pitch rocker: a fresh commit of a rocker band is a click */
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

	if (r->fx.open && !r->fx_was_open) {
		r->fx_opens++;
	}
	r->fx_was_open = r->fx.open;
	r->frame += 48u * PASS_MS;
	r->now += PASS_MS;
}

static void hold(rig_t *r, uint32_t passes)
{
	while (passes--) {
		pass(r);
	}
}

/*
 * Move AIN1 to `to`, passing through `via` (0..2 readings) on the way, then
 * hold `to` for `n` passes.
 */
static void ain1_to(rig_t *r, int to, const int *via, int nvia, uint32_t n)
{
	int i;

	for (i = 0; i < nvia; i++) {
		r->ain1 = via[i];
		pass(r);
	}
	r->ain1 = to;
	hold(r, n);
}

/* Press a button on AIN1 for `down` passes and release it, with the edge
 * readings given for the press and the release. */
static void press(rig_t *r, int level, uint32_t down, const int *via_in, int nin,
		  const int *via_out, int nout)
{
	ain1_to(r, level, via_in, nin, down);
	ain1_to(r, A_IDLE, via_out, nout, 20u);
}

/* edges that cross the Vol- band */
static const int V_UP1[]  = { 760 };          /* idle -> 1220: one Vol- reading */
static const int V_UP2[]  = { 620, 880 };     /* two Vol- readings */
static const int V_DN1[]  = { 820 };          /* 1220 -> idle: one */
static const int V_DN2[]  = { 900, 640 };     /* two */
static const int V_VUP2[] = { 700, 1300 };    /* idle -> Vol+: Vol-, rocker-up */
static const int V_VUPR[] = { 1300, 700 };    /* Vol+ -> idle */

static void enter_momentary_loop(rig_t *r)
{
	r->ain0 = T_IDLE;
	hold(r, 5u);
	r->ain0 = T_PLAY;
	hold(r, (ST_LOOP_HOLD_MS / PASS_MS) + 12u);
	CHECK(r->co.loop_active && !r->co.loop_latched, "momentary loop did not start");
}

static void enter_latched_loop(rig_t *r)
{
	enter_momentary_loop(r);
	r->fn = true;
	hold(r, 5u);
	r->fn = false;
	r->ain0 = T_IDLE;
	hold(r, 25u);
	CHECK(r->co.loop_active && r->co.loop_latched, "loop did not latch");
}

/* ------------------------------------------------------------------ cases */

static void test_pitch_sweep_never_touches_volume(void)
{
	static const struct { const int *in; int nin; const int *out; int nout; const char *n; }
	edges[] = {
		{ NULL, 0, NULL, 0, "clean edges" },
		{ V_UP1, 1, V_DN1, 1, "one Vol- reading on each edge" },
		{ V_UP2, 2, V_DN2, 2, "two Vol- readings on each edge" },
		{ V_UP1, 1, NULL, 0, "press edge only" },
		{ NULL, 0, V_DN2, 2, "release edge only" },
	};
	uint32_t e, i;

	CASE("pitch: unity -> minimum -> back up, every edge shape; volume never moves");
	for (e = 0; e < sizeof(edges) / sizeof(edges[0]); e++) {
		rig_t r;

		rig_init(&r);
		for (i = 0; i < 30u; i++) {              /* down to the floor */
			press(&r, A_RDOWN, 6u, NULL, 0, NULL, 0);
		}
		for (i = 0; i < 40u; i++) {              /* and all the way up */
			press(&r, A_RUP, 4u + (i % 5u), edges[e].in, edges[e].nin,
			      edges[e].out, edges[e].nout);
		}
		CHECK(r.master_events == 0, "%s: master volume stepped %d time(s) (net %d) during "
		      "a pitch sweep", edges[e].n, r.master_events, r.master_steps);
		CHECK(r.pitch_down == 30 && r.pitch_up == 40, "%s: pitch clicks %d down / %d up, "
		      "want 30 / 40", edges[e].n, r.pitch_down, r.pitch_up);
		CHECK(r.resizes == 0 && r.fx_opens == 0, "%s: a pitch click resized or opened FX",
		      edges[e].n);
	}
	{
		rig_t r;

		rig_init(&r);
		for (i = 0; i < 50u; i++) {               /* held rocker, released through Vol- */
			press(&r, A_RUP, 80u, V_UP2, 2, V_DN2, 2);
		}
		CHECK(r.master_events == 0, "held rocker-up: master volume stepped %d time(s)",
		      r.master_events);
	}
}

static void loop_resize_case(bool latched, bool quick, const int *vin, int nin,
			     const int *vout, int nout, const char *what)
{
	rig_t r;
	int i, presses = 0;

	rig_init(&r);
	if (latched) {
		enter_latched_loop(&r);
		r.fn = true;
		hold(&r, 3u);
	} else {
		enter_momentary_loop(&r);
	}
	for (i = 0; i < 8; i++) {
		const int lvl = (i & 1) ? A_VUP : A_VDOWN;
		const uint32_t down = quick ? 4u + (uint32_t)(i % 3) : 30u;

		press(&r, lvl, down, (lvl == A_VUP) ? vin : NULL, (lvl == A_VUP) ? nin : 0,
		      (lvl == A_VUP) ? vout : NULL, (lvl == A_VUP) ? nout : 0);
		presses++;
	}
	CHECK(r.master_events == 0, "%s: master volume stepped %d time(s) (net %d) while the "
	      "loop owned Volume", what, r.master_events, r.master_steps);
	CHECK(r.resizes == presses, "%s: %d resizes for %d presses", what, r.resizes, presses);
	CHECK(r.co.loop_active, "%s: the loop stopped", what);
}

static void test_loop_resize_never_touches_volume(void)
{
	CASE("loop resize (PLAY held, momentary): quick taps and held presses, clean and swept");
	loop_resize_case(false, true, NULL, 0, NULL, 0, "momentary, taps, clean");
	loop_resize_case(false, false, NULL, 0, NULL, 0, "momentary, holds, clean");
	loop_resize_case(false, true, V_VUP2, 2, V_VUPR, 2, "momentary, taps, Vol+ swept");
	loop_resize_case(false, false, V_VUP2, 2, V_VUPR, 2, "momentary, holds, Vol+ swept");
	CASE("loop resize (FUNCTION held, latched): the same");
	loop_resize_case(true, true, NULL, 0, NULL, 0, "latched, taps, clean");
	loop_resize_case(true, false, V_VUP2, 2, V_VUPR, 2, "latched, holds, Vol+ swept");
}

static void test_modifier_released_first(void)
{
	rig_t r;

	CASE("a Volume press the loop took stays the loop's when the modifier is let go first");
	rig_init(&r);
	enter_latched_loop(&r);
	r.fn = true;
	hold(&r, 3u);
	r.ain1 = A_VDOWN;
	hold(&r, 30u);
	r.fn = false;                  /* FUNCTION up, Vol- still held ... */
	hold(&r, 150u);                /* ... for 1.2 s: past hold-to-repeat */
	r.ain1 = A_IDLE;
	hold(&r, 20u);
	CHECK(r.master_events == 0, "master volume stepped %d time(s) after the modifier was "
	      "released with the loop's press still down", r.master_events);
	CHECK(r.resizes == 1, "%d resizes for one press", r.resizes);
	/* and the next bare press is master volume again */
	press(&r, A_VDOWN, 4u, NULL, 0, NULL, 0);
	CHECK(r.master_events == 1 && r.master_steps == -1, "the next bare Vol- tap is not "
	      "master volume (%d events, net %d)", r.master_events, r.master_steps);
}

static void test_deliberate_volume_still_works(void)
{
	rig_t r;
	int i;

	CASE("deliberate master volume: taps, holds with repeat, clean and swept edges");
	rig_init(&r);
	for (i = 0; i < 5; i++) {
		press(&r, A_VDOWN, 5u, NULL, 0, NULL, 0);
	}
	CHECK(r.master_steps == -5 && r.master_events == 5, "five Vol- taps: net %d in %d events",
	      r.master_steps, r.master_events);
	for (i = 0; i < 5; i++) {
		press(&r, A_VUP, 5u, V_VUP2, 2, V_VUPR, 2);
	}
	CHECK(r.master_steps == 0 && r.master_events == 10, "five Vol+ taps back: net %d in %d "
	      "events", r.master_steps, r.master_events);
	press(&r, A_VDOWN, 150u, NULL, 0, NULL, 0);      /* 1.2 s hold */
	/* hold-to-repeat, timing unchanged from main.c (whose first repeat
	 * comes ~360 ms after the first step, not 500 -- pre-existing, kept) */
	CHECK(r.master_steps <= -6 && r.master_steps >= -12, "a 1.2 s Vol- hold repeated to %d",
	      r.master_steps);

	CASE("a loop running but its modifier NOT held: Volume is master volume");
	rig_init(&r);
	enter_latched_loop(&r);
	press(&r, A_VDOWN, 5u, NULL, 0, NULL, 0);
	press(&r, A_VDOWN, 5u, NULL, 0, NULL, 0);
	CHECK(r.master_steps == -2 && r.resizes == 0, "bare Vol- with a latched loop: net %d, "
	      "%d resizes", r.master_steps, r.resizes);
}

static void test_fx_chord_still_works(void)
{
	rig_t r;

	CASE("the FX chord still opens the overlay, loop running or not, with no volume step");
	rig_init(&r);
	ain1_to(&r, A_VDOWN, NULL, 0, 4u);
	ain1_to(&r, A_BOTH, NULL, 0, 30u);   /* 240 ms: inside the 600 ms open window */
	ain1_to(&r, A_IDLE, NULL, 0, 20u);
	CHECK(r.fx_opens == 1 && r.master_events == 0, "chord: %d opens, %d master steps",
	      r.fx_opens, r.master_events);

	rig_init(&r);
	enter_momentary_loop(&r);
	ain1_to(&r, A_VDOWN, NULL, 0, 4u);
	ain1_to(&r, A_BOTH, NULL, 0, 30u);   /* 240 ms: inside the 600 ms open window */
	ain1_to(&r, A_IDLE, NULL, 0, 20u);
	CHECK(r.fx_opens == 1 && r.master_events == 0 && r.resizes == 0, "chord under PLAY "
	      "in a loop: %d opens, %d master steps, %d resizes", r.fx_opens, r.master_events,
	      r.resizes);
}

int main(void)
{
	test_pitch_sweep_never_touches_volume();
	test_loop_resize_never_touches_volume();
	test_modifier_released_first();
	test_deliberate_volume_still_works();
	test_fx_chord_still_works();

	printf("\n");
	if (g_failures != 0) {
		printf("VOLUME ROUTE GATE FAILED (%d cases, %d checks, %d failures)\n", g_cases,
		       g_checks, g_failures);
		return 1;
	}
	printf("VOLUME ROUTE GATE PASSED (%d cases, %d checks, 0 failures)\n", g_cases, g_checks);
	printf("NOTE: real st_vol_route / st_fx_ctl / st_ctl / st_loop against MODELLED ADC "
	       "edges. Counts steps; does not hear them.\n");
	return 0;
}
