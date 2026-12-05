/*
 * test_fx_ctl.c — the FX control overlay, driving the REAL st_fx_ctl.c.
 *
 * Every case in the directive's proof list is here, plus the ones that decide
 * whether the overlay can corrupt normal mode: a withheld volume press must
 * still reach master volume, and a Track button the overlay owns must never
 * also reach the solo/chord handler.
 *
 *   cc -std=c11 -Wall -Wextra -Werror -Ifirmware/stemtape_player/src \
 *      firmware/stemtape_player/src/st_fx_ctl.c \
 *      firmware/stemtape_player/tests/test_fx_ctl.c -o test_fx_ctl
 */

#include <stdio.h>
#include <string.h>

#include "st_fx_ctl.h"

static int g_checks, g_failures, g_cases;

#define CHECK(cond, ...) do { \
		g_checks++; \
		if (cond) { printf("[OK  ] " __VA_ARGS__); printf("\n"); } \
		else { g_failures++; printf("[FAIL] " __VA_ARGS__); \
		       printf("  (%s:%d: %s)\n", __FILE__, __LINE__, #cond); } \
	} while (0)

/* ---------------------------------------------------------------------- *
 * A tiny driver: hold the button picture, step time, service.
 * ---------------------------------------------------------------------- */
typedef struct {
	st_fx_ctl_t  s;
	st_fx_in_t   in;
	st_fx_out_t  out;
	/* Accumulated across a scenario so a one-pass edge cannot be missed. */
	int          opens, closes, target_changes, pairings, ambiguous;
	int exit_acks;          /* st75: closings the lights are to answer */
	int          vol_minus_fires, vol_plus_fires;
} drv_t;

static uint8_t g_drv_prev_track, g_drv_fn_press;

static void drv_init(drv_t *d)
{
	memset(d, 0, sizeof(*d));
	g_drv_prev_track = 0u;
	g_drv_fn_press = 0u;
	st_fx_ctl_reset(&d->s);
}

/* st70: THE DISPATCHER'S HALF, STOOD IN FOR. A FUNCTION + Track tap is a latch
 * only once st_ctl.c reports it as a SINGLE tap (it may have been the first
 * half of a reverse double-tap). This driver has no dispatcher, so it reports
 * every FUNCTION-held tap as single on the pass after its release -- which is
 * what the real one does with fn_tap_resolves_on_release once FUNCTION lifts,
 * minus the wait. The timing, and the double tap that must NOT latch, are
 * tests/test_ctl.c's and tests/test_fx_compose_gate.c's, with the real one. */
static void step(drv_t *d, uint32_t dt_ms)
{
	const uint8_t down = (uint8_t)(d->in.track_down & ~g_drv_prev_track);
	const uint8_t up = (uint8_t)(g_drv_prev_track & ~d->in.track_down);

	if (d->in.function_down) {
		g_drv_fn_press |= down;
	}
	d->in.fn_tap_mask = (uint8_t)(up & g_drv_fn_press);
	g_drv_fn_press &= (uint8_t)~up;
	g_drv_prev_track = d->in.track_down;

	d->in.now_ms += dt_ms;
	st_fx_ctl_service(&d->s, &d->in, &d->out);
	if (d->out.opened) d->opens++;
	if (d->out.closed) d->closes++;
	if (d->out.exit_ack) d->exit_acks++;
	if (d->out.target_changed) d->target_changes++;
	if (d->out.pairing) d->pairings++;
	if (d->out.ambiguous) d->ambiguous++;
	if (d->out.vol_minus_fire) d->vol_minus_fires++;
	if (d->out.vol_plus_fire) d->vol_plus_fires++;
}

/* Run the arrival window out, one 10 ms scan at a time. */
static void settle(drv_t *d, uint32_t ms)
{
	uint32_t t;

	for (t = 0; t < ms; t += 10u) {
		step(d, 10u);
	}
}

/* ====================================================================== */
static void case_signal_order(void)
{
	g_cases++;
	printf("\n-- DSP order is Stutter, Filter, Distortion, Echo -- NOT button order\n");
	CHECK(st_fx_signal_order[0] == ST_FX_STUTTER,
	      "1st in the chain is the Stutter (T4) -- it is a source, the rest "
	      "process what it repeats");
	CHECK(st_fx_signal_order[1] == ST_FX_FILTER, "2nd is Filter (T1)");
	CHECK(st_fx_signal_order[2] == ST_FX_DIRT,   "3rd is Distortion (T3)");
	CHECK(st_fx_signal_order[3] == ST_FX_ECHO,
	      "4th is Delay/Echo (T2) -- it repeats the completed processed sound");
}

static void case_enter_minus_first(void)
{
	drv_t d; drv_init(&d);
	g_cases++;
	printf("\n-- Volume- then Volume+ (inside the 120 ms window)\n");

	d.in.vol_minus_down = true;  step(&d, 1);
	CHECK(!d.out.vol_minus_fire, "the lone press is WITHHELD, not dispatched");
	step(&d, 40);
	d.in.vol_plus_down = true;   step(&d, 1);
	CHECK(d.s.chord == ST_FX_CHORD_ARMED, "chord armed at 41 ms arrival");
	d.in.vol_minus_down = false; step(&d, 30);

	CHECK(d.opens == 1, "exactly one open");
	CHECK(d.out.fx_open, "FX mode is open");
	CHECK(d.out.scope == ST_FX_SCOPE_GLOBAL, "on the MASTER (st74: FX mode opens there)");
	CHECK(d.vol_minus_fires == 0 && d.vol_plus_fires == 0,
	      "NEITHER volume action was dispatched -- volume cannot change");
}

static void case_enter_plus_first(void)
{
	drv_t d; drv_init(&d);
	g_cases++;
	printf("\n-- Volume+ then Volume- (symmetric)\n");

	d.in.vol_plus_down = true;   step(&d, 1);
	step(&d, 60);
	d.in.vol_minus_down = true;  step(&d, 1);
	d.in.vol_plus_down = false;  step(&d, 20);

	CHECK(d.opens == 1, "exactly one open");
	CHECK(d.vol_minus_fires == 0 && d.vol_plus_fires == 0, "no volume change");
}

static void case_same_scan(void)
{
	drv_t d; drv_init(&d);
	g_cases++;
	printf("\n-- both detected in the SAME scan (arrival 0)\n");

	d.in.vol_minus_down = true;
	d.in.vol_plus_down = true;
	step(&d, 1);
	CHECK(d.s.chord == ST_FX_CHORD_ARMED, "armed immediately");
	d.in.vol_minus_down = false;
	d.in.vol_plus_down = false;
	step(&d, 20);
	CHECK(d.opens == 1, "exactly one open");
	CHECK(d.vol_minus_fires == 0 && d.vol_plus_fires == 0, "no volume change");
}

static void case_single_button(void)
{
	drv_t d;
	g_cases++;
	printf("\n-- either Volume button ALONE still does its ordinary job\n");

	drv_init(&d);
	d.in.vol_minus_down = true;
	settle(&d, 200);
	CHECK(d.vol_minus_fires == 1,
	      "Volume- dispatched exactly once after the window expired");
	CHECK(d.opens == 0, "and no FX toggle");
	d.in.vol_minus_down = false;
	settle(&d, 50);
	CHECK(d.vol_minus_fires == 1, "still exactly once after release");

	drv_init(&d);
	d.in.vol_plus_down = true;
	settle(&d, 200);
	d.in.vol_plus_down = false;
	settle(&d, 50);
	CHECK(d.vol_plus_fires == 1, "Volume+ alone dispatched exactly once");

	/* A short tap that never reaches the window still has to act. */
	drv_init(&d);
	d.in.vol_plus_down = true;  step(&d, 10);
	d.in.vol_plus_down = false; step(&d, 10);
	CHECK(d.vol_plus_fires == 1,
	      "a 10 ms tap dispatches on release -- the window is a ceiling, "
	      "not a required wait");
}

static void case_arrival_too_wide(void)
{
	drv_t d; drv_init(&d);
	g_cases++;
	printf("\n-- second button arrives AFTER 120 ms: two singles, no chord\n");

	d.in.vol_minus_down = true;
	settle(&d, 200);
	CHECK(d.vol_minus_fires == 1, "the first became an ordinary press");
	d.in.vol_plus_down = true;
	step(&d, 10);
	CHECK(d.vol_plus_fires == 1, "the second is its own ordinary press");
	CHECK(d.opens == 0, "no FX toggle at a 200 ms arrival");
}

static void case_held_chord(void)
{
	drv_t d; drv_init(&d);
	g_cases++;
	printf("\n-- holding both buttons emits exactly ONE toggle\n");

	d.in.vol_minus_down = true; step(&d, 1);
	d.in.vol_plus_down = true;  step(&d, 1);
	settle(&d, 400);
	CHECK(d.opens == 0, "nothing fires while both are still held");
	d.in.vol_minus_down = false; step(&d, 1);
	CHECK(d.opens == 1, "the first release resolves it");
	d.in.vol_plus_down = false;  settle(&d, 100);
	CHECK(d.opens == 1, "and the second release adds nothing");
}

static void case_bounce(void)
{
	drv_t d; drv_init(&d);
	int i;
	g_cases++;
	printf("\n-- contact bounce cannot retrigger\n");

	d.in.vol_minus_down = true;
	d.in.vol_plus_down = true;
	step(&d, 1);
	d.in.vol_minus_down = false; step(&d, 1);   /* resolves */
	CHECK(d.opens == 1, "one open");
	/* Now bounce Volume- for a while with Volume+ still down. */
	for (i = 0; i < 12; i++) {
		d.in.vol_minus_down = (i & 1) != 0;
		step(&d, 2);
	}
	CHECK(d.opens == 1 && d.closes == 0,
	      "12 bounce edges with the other button still down produce NOTHING");
	d.in.vol_minus_down = false;
	d.in.vol_plus_down = false;
	settle(&d, 50);
	CHECK(d.opens == 1 && d.closes == 0, "and still nothing after both lift");
}

static void case_staggered_release(void)
{
	drv_t d; drv_init(&d);
	g_cases++;
	printf("\n-- releasing one long before the other\n");

	d.in.vol_minus_down = true;  step(&d, 1);
	d.in.vol_plus_down = true;   step(&d, 1);
	d.in.vol_minus_down = false; step(&d, 1);
	CHECK(d.opens == 1, "resolved on the first release");
	settle(&d, 500);
	d.in.vol_plus_down = false;
	settle(&d, 50);
	CHECK(d.opens == 1 && d.closes == 0, "the late release changes nothing");
	CHECK(d.vol_plus_fires == 0,
	      "and the long-held second button never becomes a volume step");
}

static void case_rapid_toggle(void)
{
	drv_t d; drv_init(&d);
	int i;
	g_cases++;
	printf("\n-- rapid intentional off/on toggles\n");

	for (i = 0; i < 6; i++) {
		d.in.vol_minus_down = true;
		d.in.vol_plus_down = true;
		step(&d, 2);
		d.in.vol_minus_down = false;
		d.in.vol_plus_down = false;
		step(&d, 2);
		step(&d, 20);
	}
	CHECK(d.opens == 3 && d.closes == 3,
	      "6 chords = 3 opens + 3 closes (%d/%d)", d.opens, d.closes);
	CHECK(!d.out.fx_open, "and it ends closed");
	CHECK(d.vol_minus_fires == 0 && d.vol_plus_fires == 0,
	      "with no volume change anywhere");
}

static void case_global_scope(void)
{
	drv_t d; drv_init(&d);
	g_cases++;
	printf("\n-- FUNCTION FIRST + both Volume = GLOBAL scope\n");

	d.in.function_down = true;   step(&d, 20);
	d.in.vol_minus_down = true;  step(&d, 1);
	d.in.vol_plus_down = true;   step(&d, 1);
	d.in.vol_minus_down = false; step(&d, 1);

	CHECK(d.opens == 1, "opened");
	CHECK(d.out.scope == ST_FX_SCOPE_GLOBAL, "in GLOBAL scope");
	CHECK(d.out.function_consumed,
	      "FUNCTION is consumed -- its own tap/hold row must not also fire");
}

static void case_function_after_chord_does_not_convert(void)
{
	drv_t d; drv_init(&d);
	g_cases++;
	printf("\n-- FUNCTION pressed AFTER the chord begins: still opens on the master\n");

	d.in.vol_minus_down = true;  step(&d, 1);   /* chord begins, FN is up */
	d.in.function_down = true;   step(&d, 1);   /* FN arrives late */
	d.in.vol_plus_down = true;   step(&d, 1);
	d.in.vol_minus_down = false; step(&d, 1);

	CHECK(d.opens == 1, "opened");
	CHECK(d.out.scope == ST_FX_SCOPE_GLOBAL,
	      "on the master (st74): FUNCTION no longer chooses where the overlay opens");
}

static void case_pairing_and_ambiguous(void)
{
	drv_t d;
	g_cases++;
	printf("\n-- the 600-2000 ms no-op band and the 2000 ms pairing gesture\n");

	drv_init(&d);
	d.in.vol_minus_down = true;
	d.in.vol_plus_down = true;
	step(&d, 1);
	settle(&d, 900);
	d.in.vol_minus_down = false;
	step(&d, 1);
	CHECK(d.opens == 0 && d.ambiguous == 1,
	      "900 ms overlap is the diagnostics-only no-op, not a toggle");

	drv_init(&d);
	d.in.vol_minus_down = true;
	d.in.vol_plus_down = true;
	step(&d, 1);
	settle(&d, 2100);
	CHECK(d.pairings == 1, "2100 ms reaches the pairing gesture");
	CHECK(d.opens == 0, "and never toggles FX");
}

/* Open the overlay with the two-Volume chord, FUNCTION up. */
static void open_overlay(drv_t *d)
{
	d->in.vol_minus_down = true;
	d->in.vol_plus_down = true;
	step(d, 1);
	d->in.vol_minus_down = false;
	d->in.vol_plus_down = false;
	settle(d, 30);
}

/* One FUNCTION + Volume press. */
static void walk(drv_t *d, bool up)
{
	if (up) d->in.vol_plus_down = true; else d->in.vol_minus_down = true;
	settle(d, 200);
	d->in.vol_plus_down = false;
	d->in.vol_minus_down = false;
	settle(d, 30);
}

static void case_target_walking(void)
{
	drv_t d; drv_init(&d);
	g_cases++;
	printf("\n-- FUNCTION + Volume walks the one rack round MASTER, 1, 2, 3, 4 (st74)\n");

	open_overlay(&d);
	CHECK(d.out.fx_open && d.out.scope == ST_FX_SCOPE_GLOBAL, "open, on the master");

	d.in.function_down = true;
	walk(&d, true);
	CHECK(d.out.scope == ST_FX_SCOPE_STEM && d.out.target_stem == 0,
	      "one Volume+ from the master -> stem 0 (Vocal)");
	walk(&d, true);
	walk(&d, true);
	walk(&d, true);
	CHECK(d.out.scope == ST_FX_SCOPE_STEM && d.out.target_stem == 3,
	      "three more -> stem 3 (Instrument)");
	CHECK(d.target_changes == 4, "exactly four target changes");
	CHECK(d.vol_plus_fires == 0,
	      "and master volume never moved -- the presses were consumed");

	walk(&d, true);
	CHECK(d.out.scope == ST_FX_SCOPE_GLOBAL, "and one more wraps 3 -> master");
	walk(&d, false);
	CHECK(d.out.scope == ST_FX_SCOPE_STEM && d.out.target_stem == 3,
	      "and master -> 3 backwards");
	walk(&d, false);
	walk(&d, false);
	walk(&d, false);
	walk(&d, false);
	CHECK(d.out.scope == ST_FX_SCOPE_GLOBAL && d.target_changes == 10,
	      "four more back: 2, 1, 0, master");
}

static void case_walk_from_the_master(void)
{
	drv_t d; drv_init(&d);
	int acks = 0;
	uint32_t t;
	g_cases++;
	printf("\n-- the walk starts from the master, and every step is acknowledged (st74)\n");

	d.in.function_down = true;   step(&d, 20);
	d.in.vol_minus_down = true;  step(&d, 1);
	d.in.vol_plus_down = true;   step(&d, 1);
	d.in.vol_minus_down = false;
	d.in.vol_plus_down = false;  settle(&d, 30);
	CHECK(d.out.scope == ST_FX_SCOPE_GLOBAL, "FUNCTION + chord opens on the master too");

	d.in.vol_plus_down = true;
	for (t = 0; t < 200u; t += 10u) {
		step(&d, 10u);
		acks += d.out.target_ack ? 1 : 0;
	}
	CHECK(d.target_changes == 1 && d.out.scope == ST_FX_SCOPE_STEM &&
	      d.out.target_stem == 0u, "one press: master -> stem 0");
	CHECK(acks == 1, "acknowledged, once (%d)", acks);
	CHECK(d.vol_plus_fires == 0, "and the press was the overlay's, not master volume's");
}

/* st74: WHERE FX MODE OPENS, AND WHAT OPENING DOES. */
static void case_entry(void)
{
	drv_t d; drv_init(&d);
	int acks = 0;
	uint32_t t;
	g_cases++;
	printf("\n-- entering FX mode: the master, acknowledged once, nothing engaged (st74)\n");

	/* count the acknowledgement across the whole chord */
	d.in.vol_minus_down = true;
	d.in.vol_plus_down = true;
	step(&d, 1);
	d.in.vol_minus_down = false;
	d.in.vol_plus_down = false;
	for (t = 0; t < 400u; t += 10u) {
		step(&d, 10u);
		acks += d.out.target_ack ? 1 : 0;
	}
	CHECK(d.opens == 1 && d.out.fx_open, "open");
	CHECK(d.out.scope == ST_FX_SCOPE_GLOBAL, "the target is the master");
	CHECK(acks == 1, "the entry is acknowledged exactly once (%d)", acks);
	CHECK(d.out.active_mask == 0u && d.out.latch_mask == 0u && d.out.momentary_mask == 0u,
	      "and opening engaged nothing");

	/* send the rack to a stem, close, reopen: with nothing latched it is
	 * the master again */
	d.in.function_down = true;
	d.in.fn_hold_mask = 0x4u;
	step(&d, 10);
	d.in.fn_hold_mask = 0u;
	d.in.function_down = false;
	settle(&d, 50);
	CHECK(d.out.scope == ST_FX_SCOPE_STEM && d.out.target_stem == 2u, "sent to stem 2");
	open_overlay(&d);               /* the chord again: closes */
	CHECK(!d.out.fx_open && d.out.scope == ST_FX_SCOPE_STEM,
	      "closing leaves the target where it is");
	open_overlay(&d);
	CHECK(d.out.fx_open && d.out.scope == ST_FX_SCOPE_GLOBAL,
	      "reopening with nothing latched: the master again, whatever it was on before");

	/* now latch an effect on a stem, close, reopen: it is left on that stem */
	d.in.function_down = true;
	d.in.fn_hold_mask = 0x2u;
	step(&d, 10);
	d.in.fn_hold_mask = 0u;
	d.in.track_down = ST_FX_BIT(ST_FX_ECHO);   /* FUNCTION + tap: latch */
	settle(&d, 60);
	d.in.track_down = 0u;
	settle(&d, 60);
	d.in.function_down = false;
	settle(&d, 60);
	CHECK(d.out.latch_mask == ST_FX_BIT(ST_FX_ECHO) && d.out.scope == ST_FX_SCOPE_STEM &&
	      d.out.target_stem == 1u, "echo latched on stem 1");
	{
	const int exits0 = d.exit_acks, closes0 = d.closes;

	CHECK(exits0 == closes0, "so far every closing, and nothing else, was an exit "
	      "(%d of %d)", exits0, closes0);
	open_overlay(&d);
	CHECK(!d.out.fx_open && d.out.latch_mask == ST_FX_BIT(ST_FX_ECHO),
	      "closed, still latched");
	/* st75: closing is stated, once, and is not a target statement */
	CHECK(d.exit_acks == exits0 + 1 && d.closes == closes0 + 1 && !d.out.target_ack,
	      "closing the overlay raised the exit acknowledgement once (%d -> %d)", exits0,
	      d.exit_acks);
	acks = 0;
	d.in.vol_minus_down = true;
	d.in.vol_plus_down = true;
	step(&d, 1);
	d.in.vol_minus_down = false;
	d.in.vol_plus_down = false;
	for (t = 0; t < 200u; t += 10u) {
		step(&d, 10u);
		acks += d.out.target_ack ? 1 : 0;
	}
	CHECK(d.out.fx_open && d.out.scope == ST_FX_SCOPE_STEM && d.out.target_stem == 1u,
	      "reopening with an effect LATCHED: the rack stays on the stem it is sounding on");
	CHECK(d.out.latch_mask == ST_FX_BIT(ST_FX_ECHO) && d.out.active_mask == ST_FX_BIT(ST_FX_ECHO),
	      "the latch is exactly as it was");
	CHECK(acks == 1, "and the entry is still acknowledged once (%d)", acks);
	CHECK(d.exit_acks == exits0 + 1, "and opening is not an exit (%d)", d.exit_acks);
	}
}

/* st74: THE HOLD'S THREE OUTCOMES. The verdict itself (one pass, at the
 * threshold, once per hold) is the dispatcher's and is tested with the real
 * one in tests/test_ctl.c and tests/test_fx_compose_gate.c. */
static void case_hold_target(void)
{
	drv_t d; drv_init(&d);
	int acks = 0;
	g_cases++;
	printf("\n-- FUNCTION + Track hold: a stem directly; the same stem again -> master (st74)\n");

	/* closed: a verdict is nothing */
	d.in.function_down = true;
	d.in.fn_hold_mask = 0x1u;
	step(&d, 10);
	d.in.fn_hold_mask = 0u;
	CHECK(d.target_changes == 0 && !d.out.target_ack && d.out.scope == ST_FX_SCOPE_GLOBAL,
	      "overlay shut: a hold verdict changes nothing");
	d.in.function_down = false;
	settle(&d, 30);

	open_overlay(&d);
#define HOLD(mask) do { d.in.function_down = true; d.in.fn_hold_mask = (mask); \
			step(&d, 10); acks += d.out.target_ack ? 1 : 0; \
			d.in.fn_hold_mask = 0u; step(&d, 10); \
			acks += d.out.target_ack ? 1 : 0; } while (0)
	HOLD(0x8u);
	CHECK(d.out.scope == ST_FX_SCOPE_STEM && d.out.target_stem == 3u && acks == 1,
	      "from the master: stem 3, acknowledged");
	HOLD(0x1u);
	CHECK(d.out.scope == ST_FX_SCOPE_STEM && d.out.target_stem == 0u && acks == 2,
	      "a DIFFERENT stem: straight there, not via the master");
	HOLD(0x1u);
	CHECK(d.out.scope == ST_FX_SCOPE_GLOBAL && acks == 3,
	      "the SAME stem again: back to the master, acknowledged");
	HOLD(0x1u);
	CHECK(d.out.scope == ST_FX_SCOPE_STEM && d.out.target_stem == 0u && acks == 4,
	      "and again: that stem");
	CHECK(d.target_changes == 4, "four statements, four changes");

	/* a latch survives every move, and nothing is engaged by one */
	d.in.track_down = ST_FX_BIT(ST_FX_FILTER);
	settle(&d, 60);
	d.in.track_down = 0u;
	settle(&d, 60);
	CHECK(d.out.latch_mask == ST_FX_BIT(ST_FX_FILTER), "filter latched on stem 0");
	HOLD(0x4u);
	HOLD(0x4u);
	HOLD(0x2u);
	CHECK(d.out.latch_mask == ST_FX_BIT(ST_FX_FILTER) && d.out.momentary_mask == 0u &&
	      d.out.active_mask == ST_FX_BIT(ST_FX_FILTER),
	      "three target changes later the latch is the same one bit and nothing else is on");
#undef HOLD
}

static void case_momentary(void)
{
	drv_t d; drv_init(&d);
	g_cases++;
	printf("\n-- momentary: hold a Track, that effect sounds until release\n");

	d.in.vol_minus_down = true;
	d.in.vol_plus_down = true;
	step(&d, 1);
	d.in.vol_minus_down = false;
	d.in.vol_plus_down = false;
	settle(&d, 30);

	d.in.track_down = ST_FX_BIT(ST_FX_FILTER);
	step(&d, 5);
	CHECK(d.out.active_mask == ST_FX_BIT(ST_FX_FILTER), "T1 -> Filter active");
	CHECK((d.out.track_consumed & ST_FX_BIT(ST_FX_FILTER)) != 0,
	      "and the Track button is CONSUMED, so no solo/chord handler sees it");

	/* All four at once, independently. */
	d.in.track_down = 0x0Fu;
	step(&d, 5);
	CHECK(d.out.active_mask == 0x0Fu, "all four held together are all active");

	d.in.track_down = ST_FX_BIT(ST_FX_ECHO) | ST_FX_BIT(ST_FX_STUTTER);
	step(&d, 5);
	CHECK(d.out.active_mask == (ST_FX_BIT(ST_FX_ECHO) | ST_FX_BIT(ST_FX_STUTTER)),
	      "releasing two clears only those two");

	d.in.track_down = 0u;
	step(&d, 5);
	CHECK(d.out.active_mask == 0u, "releasing all clears all");
}

static void case_latch(void)
{
	drv_t d; drv_init(&d);
	g_cases++;
	printf("\n-- latch: FUNCTION first, then a Track button\n");

	d.in.vol_minus_down = true;
	d.in.vol_plus_down = true;
	step(&d, 1);
	d.in.vol_minus_down = false;
	d.in.vol_plus_down = false;
	settle(&d, 30);

	d.in.function_down = true;   step(&d, 10);
	d.in.track_down = ST_FX_BIT(ST_FX_DIRT);
	step(&d, 5);
	CHECK(d.out.latch_mask == 0u && d.out.momentary_mask == 0u,
	      "FUNCTION + T3 down: neither a latch yet nor a momentary -- it may "
	      "still be half of a reverse double-tap");
	CHECK((d.out.track_consumed & ST_FX_BIT(ST_FX_DIRT)) != 0u,
	      "but the button is claimed, so it does not solo");
	d.in.track_down = 0u;        step(&d, 5);
	CHECK(d.out.latch_mask == ST_FX_BIT(ST_FX_DIRT),
	      "the dispatcher reports it as a single tap: Distortion latches");
	CHECK(d.out.active_mask == ST_FX_BIT(ST_FX_DIRT),
	      "it keeps sounding after the Track button is released");

	/* Latch a second one; both run. */
	d.in.track_down = ST_FX_BIT(ST_FX_STUTTER);
	step(&d, 5);
	d.in.track_down = 0u;        step(&d, 5);
	CHECK(d.out.latch_mask == (ST_FX_BIT(ST_FX_DIRT) | ST_FX_BIT(ST_FX_STUTTER)),
	      "several effects latch simultaneously in the one rack");

	/* A momentary hold of an ALREADY LATCHED effect must not disable it. */
	d.in.function_down = false;
	d.in.track_down = ST_FX_BIT(ST_FX_DIRT);
	step(&d, 5);
	d.in.track_down = 0u;        step(&d, 5);
	CHECK((d.out.latch_mask & ST_FX_BIT(ST_FX_DIRT)) != 0,
	      "holding and releasing a latched effect leaves it latched");

	/* Unlatch. */
	d.in.function_down = true;
	d.in.track_down = ST_FX_BIT(ST_FX_DIRT);
	step(&d, 5);
	d.in.track_down = 0u;        step(&d, 5);
	CHECK(d.out.latch_mask == ST_FX_BIT(ST_FX_STUTTER),
	      "FUNCTION + T3 again unlatches ONLY Distortion");
}

static void case_close_keeps_latches(void)
{
	drv_t d; drv_init(&d);
	g_cases++;
	printf("\n-- closing the overlay keeps latches and ends momentary\n");

	d.in.vol_minus_down = true;
	d.in.vol_plus_down = true;
	step(&d, 1);
	d.in.vol_minus_down = false;
	d.in.vol_plus_down = false;
	settle(&d, 30);

	d.in.function_down = true;
	d.in.track_down = ST_FX_BIT(ST_FX_ECHO);
	step(&d, 5);
	d.in.track_down = 0u;
	d.in.function_down = false;
	step(&d, 5);
	CHECK(d.out.latch_mask == ST_FX_BIT(ST_FX_ECHO), "Echo latched");

	/* hold a momentary, then close while it is still held */
	d.in.track_down = ST_FX_BIT(ST_FX_FILTER);
	step(&d, 5);
	CHECK(d.out.active_mask == (ST_FX_BIT(ST_FX_ECHO) | ST_FX_BIT(ST_FX_FILTER)),
	      "latched Echo + momentary Filter both active");

	d.in.vol_minus_down = true;
	d.in.vol_plus_down = true;
	step(&d, 1);
	d.in.vol_minus_down = false;
	d.in.vol_plus_down = false;
	settle(&d, 30);
	CHECK(d.closes == 1, "closed");
	CHECK(d.out.latch_mask == ST_FX_BIT(ST_FX_ECHO),
	      "the LATCHED effect survives -- it keeps sounding with the overlay shut");
	CHECK(d.out.momentary_mask == 0u, "the momentary does not");
	CHECK(d.out.track_consumed == 0u,
	      "and with the overlay closed the Track button is released back to "
	      "normal mode");

	/* Reopening restores the latch. */
	d.in.track_down = 0u;
	d.in.vol_minus_down = true;
	d.in.vol_plus_down = true;
	step(&d, 1);
	d.in.vol_minus_down = false;
	d.in.vol_plus_down = false;
	settle(&d, 30);
	CHECK(d.out.latch_mask == ST_FX_BIT(ST_FX_ECHO), "reopening restores it");
}

static void case_boot_default(void)
{
	drv_t d; drv_init(&d);
	g_cases++;
	printf("\n-- boot default\n");
	step(&d, 1);
	CHECK(!d.out.fx_open, "FX mode is CLOSED after reset");
	CHECK(d.out.latch_mask == 0u && d.out.momentary_mask == 0u, "nothing active");
	CHECK(d.out.scope == ST_FX_SCOPE_GLOBAL, "the rack's home is the master (st74)");
}


/* ======================================================================
 * THE REGRESSION THAT KILLED MASTER VOLUME ON HARDWARE.
 *
 * An ordinary Volume press must be RELEASED back to the rail once the
 * arrival window has ruled out a chord. The overlay used to keep claiming it
 * for as long as the button was down, in every non-IDLE state including
 * SINGLE. main.c honours vol_*_consumed by zeroing its own reading, so every
 * volume press was swallowed: the level never moved off the 45/256 power-on
 * default and the device simply sounded quiet.
 *
 * The vol_*_fire edge could not rescue it -- main.c debounces the rail over
 * three passes and repeats on hold, and a one-pass pulse survives neither.
 *
 * These assertions are about CONSUMPTION OVER TIME, which is exactly what
 * the existing single-button case did not check: it verified the fire edge
 * and stopped there.
 * ====================================================================== */
static void case_ordinary_volume_is_released(void)
{
	drv_t d;
	int held_and_claimed = 0;
	int i;

	g_cases++;
	printf("\n-- an ordinary Volume press is handed back after the window\n");

	drv_init(&d);
	d.in.vol_plus_down = true;
	step(&d, 10u);
	CHECK(d.out.vol_plus_consumed,
	      "inside the arrival window it IS claimed -- the chord is still possible");

	/* Run past the window and keep holding, as a player does. */
	settle(&d, ST_FX_CHORD_ARRIVAL_MS + 40u);
	CHECK(!d.out.vol_plus_consumed,
	      "once the window expires the press is released to master volume");

	for (i = 0; i < 40; i++) {           /* ~400 ms of continued hold */
		step(&d, 10u);
		if (d.out.vol_plus_consumed) held_and_claimed++;
	}
	CHECK(held_and_claimed == 0,
	      "and stays released for the whole hold, so hold-to-repeat works "
	      "(%d of 40 passes still claimed it)", held_and_claimed);

	/* Same for Volume-, and it must not have opened the overlay. */
	drv_init(&d);
	d.in.vol_minus_down = true;
	settle(&d, ST_FX_CHORD_ARRIVAL_MS + 40u);
	CHECK(!d.out.vol_minus_consumed, "Volume- is released the same way");
	CHECK(!d.out.fx_open, "and a single button never opens the overlay");
	CHECK(d.opens == 0, "no open edge was emitted");

	/* THE CLAIM THAT MUST SURVIVE: a real two-button chord is still held
	 * for the whole gesture, so entering FX never nudges the volume. */
	drv_init(&d);
	d.in.vol_minus_down = true;
	step(&d, 10u);
	d.in.vol_plus_down = true;
	step(&d, 10u);
	settle(&d, 300u);
	CHECK(d.out.vol_minus_consumed && d.out.vol_plus_consumed,
	      "a genuine chord keeps BOTH buttons claimed while it is held");
	d.in.vol_minus_down = false;
	d.in.vol_plus_down = false;
	step(&d, 10u);
	CHECK(d.opens == 1, "and it opened the overlay exactly once");
}


/* ======================================================================
 * ONE CLICK, ONE STEP -- the contract main.c's master volume now rests on.
 *
 * Volume shares its buttons with the FX entry chord, so every press is
 * withheld for the 120 ms arrival window while this machine decides whether a
 * second button is joining. A press RELEASED INSIDE that window never reaches
 * main.c's level-based volume path at all: by the time the rail is handed
 * back, the button is already up.
 *
 * That is why volume behaved like a slider you had to hold. The fix reads
 * vol_*_fire as one step, so what must be true here is that a press produces
 * EXACTLY ONE fire -- never zero (the click is lost) and never two (the click
 * double-steps). Asserted for both shapes of press, because main.c cannot
 * distinguish them and must be safe under either.
 * ====================================================================== */
static void case_one_click_one_fire(void)
{
	drv_t d;
	int i;

	g_cases++;
	printf("\n-- a Volume press fires exactly once, tapped or held\n");

	/* A QUICK TAP, released well inside the arrival window. */
	drv_init(&d);
	d.in.vol_plus_down = true;
	step(&d, 10u);
	step(&d, 20u);                    /* 30 ms: still inside the window */
	d.in.vol_plus_down = false;
	step(&d, 10u);
	settle(&d, 200u);
	CHECK(d.vol_plus_fires == 1,
	      "a 30 ms tap fires exactly once (%d)", d.vol_plus_fires);
	CHECK(d.opens == 0, "and does not open the overlay");

	/* A HELD PRESS, past the window and well beyond. Still exactly one
	 * fire: main.c takes the repeat from the rail, not from more edges. */
	drv_init(&d);
	d.in.vol_minus_down = true;
	settle(&d, 800u);
	CHECK(d.vol_minus_fires == 1,
	      "an 800 ms hold also fires exactly once (%d)", d.vol_minus_fires);
	d.in.vol_minus_down = false;
	settle(&d, 100u);
	CHECK(d.vol_minus_fires == 1,
	      "and releasing adds no second fire (%d)", d.vol_minus_fires);

	/* REPEATED TAPS each produce their own click -- a volume button is
	 * pressed many times in a row in real use. */
	drv_init(&d);
	for (i = 0; i < 5; i++) {
		d.in.vol_plus_down = true;
		step(&d, 10u);
		step(&d, 20u);
		d.in.vol_plus_down = false;
		step(&d, 10u);
		settle(&d, 60u);
	}
	CHECK(d.vol_plus_fires == 5,
	      "five taps give five clicks (%d)", d.vol_plus_fires);
	CHECK(d.opens == 0, "and none of them opened the overlay");

	/* THE CHORD IS STILL NOT A CLICK. Both buttons together must open FX
	 * and must NOT step the volume, or entering FX would nudge the level. */
	drv_init(&d);
	d.in.vol_minus_down = true;
	step(&d, 10u);
	d.in.vol_plus_down = true;
	step(&d, 10u);
	settle(&d, 200u);
	d.in.vol_minus_down = false;
	d.in.vol_plus_down = false;
	settle(&d, 100u);
	CHECK(d.opens == 1, "the chord opened the overlay");
	CHECK(d.vol_minus_fires == 0 && d.vol_plus_fires == 0,
	      "and fired no volume click (%d, %d)",
	      d.vol_minus_fires, d.vol_plus_fires);
}

/* st69: the parameters exist from boot, at the committed defaults, and the
 * gesture that moves them is an overlay gesture. The composed behaviour --
 * against the loop, master volume and the target walk -- is
 * test_fx_compose_gate.c's, with the real dispatcher beside it. */
static void case_parameters(void)
{
	drv_t d;

	g_cases++;
	printf("\n-- st69: one parameter per effect\n");
	drv_init(&d);
	step(&d, 10u);
	CHECK(d.out.macro[ST_FX_FILTER] == ST_FX_MACRO_DEFAULT_FILTER &&
	      d.out.macro[ST_FX_ECHO] == ST_FX_MACRO_DEFAULT_ECHO &&
	      d.out.macro[ST_FX_DIRT] == ST_FX_MACRO_DEFAULT_DIRT &&
	      d.out.macro[ST_FX_STUTTER] == ST_FX_MACRO_DEFAULT_STUTTER,
	      "boot defaults are published before the overlay was ever opened");

	/* overlay closed: an effect button + Volume is not a parameter */
	d.in.track_down = ST_FX_BIT(ST_FX_FILTER);
	settle(&d, 50u);
	d.in.vol_plus_down = true;
	settle(&d, 300u);
	d.in.vol_plus_down = false;
	settle(&d, 100u);
	d.in.track_down = 0u;
	settle(&d, 50u);
	CHECK(d.out.macro[ST_FX_FILTER] == ST_FX_MACRO_DEFAULT_FILTER && d.vol_plus_fires == 1,
	      "overlay closed: the press is an ordinary volume fire and the "
	      "parameter stays (%u, fires=%d)", (unsigned)d.out.macro[ST_FX_FILTER],
	      d.vol_plus_fires);

	/* open, hold the echo, one tap */
	d.in.vol_minus_down = d.in.vol_plus_down = true;
	settle(&d, 100u);
	d.in.vol_minus_down = d.in.vol_plus_down = false;
	settle(&d, 100u);
	CHECK(d.out.fx_open, "overlay opened");
	d.in.track_down = ST_FX_BIT(ST_FX_ECHO);
	settle(&d, 50u);
	d.vol_plus_fires = 0;
	d.in.vol_plus_down = true;
	settle(&d, 60u);
	d.in.vol_plus_down = false;
	settle(&d, 100u);
	CHECK(d.out.macro[ST_FX_ECHO] == ST_FX_MACRO_DEFAULT_ECHO + 1u,
	      "an effect held + a Vol+ tap: that parameter, one step (%u)",
	      (unsigned)d.out.macro[ST_FX_ECHO]);
	CHECK(d.vol_plus_fires == 0,
	      "and the tap was NOT also published as a volume fire (%d)", d.vol_plus_fires);

	/* PLAY hides the Track rail: the held effect stays held */
	d.in.track_down = 0u;
	d.in.track_hidden = true;
	settle(&d, 200u);
	CHECK((d.out.momentary_mask & ST_FX_BIT(ST_FX_ECHO)) != 0u &&
	      (d.out.track_consumed & ST_FX_BIT(ST_FX_ECHO)) != 0u,
	      "track_hidden: the echo stays momentary and stays claimed");
	d.in.track_hidden = false;
	settle(&d, 50u);
	CHECK(d.out.momentary_mask == 0u,
	      "rail readable again and idle: the echo is released");
}

int main(void)
{
	printf("== Stem Tape FX CONTROL OVERLAY ==\n");
	printf("driving the REAL st_fx_ctl.c; chord window %u ms, release %u ms, "
	       "pairing %u ms\n",
	       ST_FX_CHORD_ARRIVAL_MS, ST_FX_CHORD_RELEASE_MS, ST_FX_CHORD_PAIRING_MS);

	case_signal_order();
	case_boot_default();
	case_enter_minus_first();
	case_enter_plus_first();
	case_same_scan();
	case_single_button();
	case_ordinary_volume_is_released();
	case_one_click_one_fire();
	case_parameters();
	case_arrival_too_wide();
	case_held_chord();
	case_bounce();
	case_staggered_release();
	case_rapid_toggle();
	case_global_scope();
	case_function_after_chord_does_not_convert();
	case_pairing_and_ambiguous();
	case_target_walking();
	case_walk_from_the_master();
	case_entry();
	case_hold_target();
	case_momentary();
	case_latch();
	case_close_keeps_latches();

	printf("\n");
	if (g_failures) {
		printf("FX CONTROL FAILED (%d cases, %d checks, %d failures)\n",
		       g_cases, g_checks, g_failures);
		return 1;
	}
	printf("FX CONTROL PASSED (%d cases, %d checks, 0 failures)\n",
	       g_cases, g_checks);
	printf("NOTE: this proves the CONTROL GRAMMAR. It is not audio and not "
	       "physical verification.\n");
	return 0;
}
