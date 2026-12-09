/*
 * test_song_nav.c -- song navigation: the gesture, who owns it, and the
 * escape hatch above it (st78).
 *
 * Links the production st_songnav.h, st_fx_ctl.c and st_pwr_hold.c and
 * drives them with the same control pass main.c runs: power first, on its
 * own clock, from the pins; then the FX overlay's chord machine, which is
 * where a Volume press becomes ONE `fire` edge; then ownership; then -- only
 * if navigation owns FUNCTION + Volume -- the press.
 *
 * This is a model of the CONTROL PASS, at its real 25 ms period. It is not
 * the device: it says nothing about ladder decoding or how a button feels.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "st_fx.h"
#include "st_fx_ctl.h"
#include "st_mash_gest.h"
#include "st_pwr_hold.h"
#include "st_songnav.h"

static int g_checks, g_failures, g_cases;

#define CHECK(cond, ...) do { \
	g_checks++; \
	if (!(cond)) { \
		g_failures++; \
		printf("  FAIL %s:%d: ", __FILE__, __LINE__); \
		printf(__VA_ARGS__); \
		printf("\n"); \
	} \
} while (0)
#define RUN(fn) do { g_cases++; printf("\n-- %s\n", #fn); fn(); } while (0)

#define PASS_MS 25
#define VOL_BOTH_DOWN 2

/* ---- the rig ---------------------------------------------------------- */

static struct {
	st_nav_t    nav;
	st_pwr_t    pw;
	st_fx_ctl_t fx;
	st_fx_out_t fxo;
	int64_t     now;
	uint32_t    pos, count;
	uint8_t     track;          /* Track buttons down this pass */
	uint8_t     prev_track, fn_press;
	/* what happened */
	unsigned    n_next, n_prev, n_restart, n_empty, n_actions;
	unsigned    n_opens, n_fires;
	st_nav_action_t last;
	int64_t     last_ms;
	bool        off;
	int64_t     off_ms;
	bool        nav_disabled;   /* control run: the gesture exists but does nothing */
	/* st83: FUNCTION + VOL+ is a tap or a hold (st_mash.h) */
	st_mash_gest_t mg;
	bool        mash_armed;     /* a transition is armed (main.c: s_mash_armed == 1u) */
	unsigned    n_arms, n_cancels;
	int64_t     arm_ms;
} R;

static void rig(uint32_t count, uint32_t pos)
{
	memset(&R, 0, sizeof(R));
	st_nav_reset(&R.nav);
	st_pwr_init_on(&R.pw);
	st_fx_ctl_reset(&R.fx);
	st_mash_gest_reset(&R.mg);
	R.count = count;
	R.pos = pos;
	R.now = 100000;
}

/* main.c: song_nav_press(). */
static void nav_act(int dir)
{
	uint32_t np;
	const st_nav_action_t a =
		st_nav_press(&R.nav, dir, (uint32_t)R.now, R.pos, R.count, &np);

	R.pos = np;
	R.last = a;
	R.last_ms = R.now;
	R.n_actions++;
	R.n_next += (a == ST_NAV_NEXT);
	R.n_prev += (a == ST_NAV_PREV);
	R.n_restart += (a == ST_NAV_RESTART);
	R.n_empty += (a == ST_NAV_EMPTY);
}

/* One control pass. vol: +1 VOL+, -1 VOL-, VOL_BOTH_DOWN both, 0 none. */
static void pass(bool fn, int vol, bool loop_active)
{
	st_pwr_in_t wi;
	st_pwr_out_t wo;
	st_fx_in_t fi;
	const uint8_t up = (uint8_t)(R.prev_track & ~R.track);

	/* main.c: power_hold_service(), above everything, from the pins. */
	memset(&wi, 0, sizeof(wi));
	wi.fn_down = fn;
	wi.ain0_active = (R.track != 0u);
	wi.ain1_active = (vol != 0);
	wi.fader_raw = -1;
	wi.now_ms = R.now;
	st_pwr_service(&R.pw, &wi, &wo);
	if (wo.off_due && !R.off) {
		R.off = true;
		R.off_ms = R.now;
	}

	/* main.c: st_ctl_pass_route() -> st_fx_ctl_service(). The dispatcher's
	 * FUNCTION + Track tap is stood in for as tests/test_fx_ctl.c does. */
	memset(&fi, 0, sizeof(fi));
	fi.vol_minus_down = (vol == -1 || vol == VOL_BOTH_DOWN);
	fi.vol_plus_down = (vol == 1 || vol == VOL_BOTH_DOWN);
	fi.function_down = fn;
	fi.track_down = R.track;
	fi.loop_owns_volume = loop_active;
	if (fn) {
		R.fn_press |= (uint8_t)(R.track & ~R.prev_track);
	}
	fi.fn_tap_mask = (uint8_t)(up & R.fn_press);
	R.fn_press &= (uint8_t)~up;
	R.prev_track = R.track;
	fi.now_ms = (uint32_t)R.now;
	st_fx_ctl_service(&R.fx, &fi, &R.fxo);
	R.n_opens += R.fxo.opened;
	R.n_fires += R.fxo.vol_plus_fire + R.fxo.vol_minus_fire;

	/* main.c: song_nav_housekeeping(), every pass ... */
	if (st_fnvol_owner(loop_active, R.fxo.fx_open) != ST_FNVOL_NAV) {
		st_nav_cancel(&R.nav);
	}
	/* ... and the FUNCTION branch's navigation block. st83: VOL+ is a tap
	 * or a hold -- st_mash_gest_fnvol(), in the same call main.c makes. */
	if (fn && !R.nav_disabled) {
		st_mash_gest_out_t mg;

		st_mash_gest_fnvol(&R.mg,
			st_fnvol_owner(loop_active, R.fxo.fx_open) == ST_FNVOL_NAV,
			vol == 1, vol == -1,
			R.fxo.vol_minus_fire,
			R.mash_armed, (uint32_t)R.now, &mg);
		if (mg.arm) {
			R.n_arms++;
			R.arm_ms = R.now;
		}
		if (mg.cancel) {
			R.n_cancels++;
		}
		if (mg.nav_dir != 0) {
			nav_act(mg.nav_dir);
		}
	} else if (!fn && !R.nav_disabled) {
		/* main.c: the pass with FUNCTION up */
		const int fn_nav = st_mash_gest_fn_up(&R.mg);

		if (fn_nav != 0) {
			nav_act(fn_nav);
		}
	}
	R.now += PASS_MS;
}

/* A device that is on and has seen FUNCTION released since it woke: the
 * state every gesture below starts from (st_pwr_hold.c owes a release
 * after the wake before a hold can mean OFF). */
static void rig_on(uint32_t count, uint32_t pos)
{
	rig(count, pos);
	pass(false, 0, false);
	pass(false, 0, false);
}

static void run(unsigned passes, bool fn, int vol)
{
	while (passes--) {
		pass(fn, vol, false);
	}
}

/* A tap: Volume down 75 ms, then up. FUNCTION stays down throughout. */
static void press(int vol)
{
	run(3u, true, vol);
	run(2u, true, 0);
}

static void wait_ms(unsigned ms, bool fn)
{
	run(ms / PASS_MS, fn, 0);
}

/* The two-Volume chord: opens the FX overlay if it is closed, closes it if
 * it is open. */
static void chord(bool fn)
{
	run(2u, fn, VOL_BOTH_DOWN);
	run(3u, fn, 0);
}

/* ---- the gesture ------------------------------------------------------ */

static void test_next_restart_previous(void)
{
	rig_on(5u, 2u);
	press(+1);
	CHECK(R.last == ST_NAV_NEXT && R.pos == 3u && R.n_actions == 1u, "FUNCTION + VOL+ : next (2 -> 3)");
	press(-1);
	CHECK(R.last == ST_NAV_RESTART && R.pos == 3u, "FUNCTION + VOL- : restart, same song");
	press(-1);
	CHECK(R.last == ST_NAV_PREV && R.pos == 2u, "again inside the window: previous (3 -> 2)");
	press(-1);
	press(-1);
	CHECK(R.n_prev == 3u && R.pos == 0u, "each further VOL- goes back one more (-> 0)");
	CHECK(R.n_actions == 5u, "five presses, five actions");
}

static void test_wraps_at_both_ends(void)
{
	rig_on(4u, 3u);
	press(+1);
	CHECK(R.last == ST_NAV_NEXT && R.pos == 0u, "next from the last song wraps to the first");
	press(-1);
	press(-1);
	CHECK(R.last == ST_NAV_PREV && R.pos == 3u, "previous from the first song wraps to the last");
}

static void test_window_is_two_seconds_from_the_accepted_press(void)
{
	static const struct { uint32_t gap_ms; st_nav_action_t want; } T[] = {
		{ 1u, ST_NAV_PREV }, { 1999u, ST_NAV_PREV }, { 2000u, ST_NAV_PREV },
		{ 2001u, ST_NAV_RESTART }, { 60000u, ST_NAV_RESTART },
	};
	unsigned i;

	CHECK(ST_NAV_BACK_WINDOW_MS == 2000u, "the window is the 2000 ms constant");
	/* the rule itself, to the millisecond */
	for (i = 0; i < sizeof(T) / sizeof(T[0]); i++) {
		st_nav_t n;
		uint32_t np;

		st_nav_reset(&n);
		CHECK(st_nav_press(&n, -1, 5000u, 2u, 5u, &np) == ST_NAV_RESTART && np == 2u, "restart");
		CHECK(st_nav_press(&n, -1, 5000u + T[i].gap_ms, 2u, 5u, &np) == T[i].want,
		      "VOL- %u ms after the restart: %s", (unsigned)T[i].gap_ms,
		      T[i].want == ST_NAV_PREV ? "previous" : "restart");
	}
	/* and across a wrap of the 32-bit millisecond clock */
	{
		st_nav_t n;
		uint32_t np;

		st_nav_reset(&n);
		(void)st_nav_press(&n, -1, 0xFFFFFC00u, 2u, 5u, &np);
		CHECK(st_nav_press(&n, -1, 0x00000200u, 2u, 5u, &np) == ST_NAV_PREV && np == 1u,
		      "1.5 s later across the clock wrap: previous");
	}
	/* through the real control pass */
	rig_on(5u, 2u);
	press(-1);
	wait_ms(1500u, true);
	press(-1);
	CHECK(R.last == ST_NAV_PREV && R.pos == 1u, "through the control pass, 1.6 s apart: previous");
	rig_on(5u, 2u);
	press(-1);
	wait_ms(2200u, true);
	press(-1);
	CHECK(R.last == ST_NAV_RESTART && R.pos == 2u, "2.3 s apart: restart");
}

static void test_window_refreshes_on_each_previous(void)
{
	int i;

	rig_on(8u, 7u);
	press(-1);                       /* restart */
	for (i = 0; i < 4; i++) {
		wait_ms(1500u, true);    /* 1.5 s apart: 6 s in all, far past 2 s */
		press(-1);
	}
	CHECK(R.n_restart == 1u && R.n_prev == 4u && R.pos == 3u,
	      "four VOL- presses 1.5 s apart all go back: the window restarts at each");
	wait_ms(2200u, true);
	press(-1);
	CHECK(R.last == ST_NAV_RESTART && R.pos == 3u, "after 2.2 s of nothing the next one restarts");
}

static void test_function_may_be_released_inside_the_window(void)
{
	rig_on(5u, 2u);
	press(-1);
	run(2u, false, 0);               /* FUNCTION up */
	wait_ms(600u, false);
	press(-1);                       /* FUNCTION down again, with VOL- */
	CHECK(R.last == ST_NAV_PREV && R.pos == 1u,
	      "FUNCTION released and pressed again inside the window: still previous");
	rig_on(5u, 2u);
	press(-1);
	run(2u, false, 0);
	wait_ms(2500u, false);
	press(-1);
	CHECK(R.last == ST_NAV_RESTART, "outside it: restart");
}

static void test_next_closes_the_window(void)
{
	rig_on(5u, 2u);
	press(-1);
	press(+1);
	press(-1);
	CHECK(R.last == ST_NAV_RESTART && R.pos == 3u,
	      "restart, next, VOL-: restarts the song just arrived at, does not go back past it");
}

static void test_one_action_per_press(void)
{
	int64_t t0;

	/* st83: VOL+ HELD IS NOT "NEXT SONG" ANY MORE -- it arms the next song
	 * for a stem-by-stem transition, once, ST_MASH_HOLD_MS into the hold,
	 * and its release does nothing. */
	rig_on(5u, 0u);
	t0 = R.now;
	run(400u, true, +1);             /* held for 10 seconds */
	CHECK(R.n_actions == 0u && R.pos == 0u, "VOL+ held 10 s: no song change (%u)", R.n_actions);
	CHECK(R.n_arms == 1u, "it armed a transition, once (%u)", R.n_arms);
	CHECK(R.arm_ms - t0 >= (int64_t)ST_MASH_HOLD_MS &&
	      R.arm_ms - t0 < (int64_t)ST_MASH_HOLD_MS + 2 * PASS_MS,
	      "%d ms into the hold", (int)(R.arm_ms - t0));
	run(4u, true, 0);
	CHECK(R.n_actions == 0u && R.n_arms == 1u, "and the release of a hold is not a tap");
	/* VOL- with nothing armed is exactly what it was: the overlay's fire
	 * edge, 120 ms into a hold, once. */
	t0 = R.now;
	run(400u, true, -1);
	CHECK(R.n_actions == 1u && R.last == ST_NAV_RESTART, "VOL- held 10 s: one restart");
	CHECK(R.last_ms - t0 > 100 && R.last_ms - t0 <= 150,
	      "and it went %d ms into the hold (the 120 ms chord window, then at once)",
	      (int)(R.last_ms - t0));
	run(2u, true, 0);
	run(400u, true, -1);
	CHECK(R.n_actions == 2u, "released and held again: one more, %u in all", R.n_actions);
	CHECK(R.n_cancels == 0u, "and with nothing armed a held VOL- cancels nothing");

	/* a tap acts when it is released */
	rig_on(5u, 0u);
	run(2u, true, +1);               /* 50 ms */
	CHECK(R.n_actions == 0u, "a 50 ms tap has not acted while it is still down");
	run(1u, true, 0);
	CHECK(R.n_actions == 1u && R.last == ST_NAV_NEXT, "it acts on release -- once");
	run(40u, true, 0);
	CHECK(R.n_actions == 1u && R.n_arms == 0u, "and never again");

	/* ...and so does a press of any length short of the hold */
	rig_on(5u, 0u);
	run(ST_MASH_HOLD_MS / PASS_MS - 2u, true, +1);   /* 450 ms */
	CHECK(R.n_actions == 0u && R.n_arms == 0u, "450 ms down: nothing yet");
	run(2u, true, 0);
	CHECK(R.n_actions == 1u && R.last == ST_NAV_NEXT && R.n_arms == 0u,
	      "let go inside the hold: next song, and nothing armed");
}

/* st83: the gestures a transition adds to this pair of buttons. */
static void test_hold_arms_and_hold_cancels(void)
{
	/* one reading out of band in the middle of a hold is not a release */
	rig_on(5u, 2u);
	run(10u, true, +1);              /* 250 ms */
	run(1u, true, 0);                /* the ladder reads wrong for one pass */
	run(20u, true, +1);
	CHECK(R.n_actions == 0u, "a hold with one bad reading in it changed no song (%u)", R.n_actions);
	CHECK(R.n_arms == 1u, "and still armed, once (%u)", R.n_arms);
	run(4u, true, 0);

	/* armed: VOL- held cancels, VOL- tapped is still previous / restart */
	R.mash_armed = true;
	press(-1);
	CHECK(R.n_actions == 1u && R.last == ST_NAV_RESTART && R.n_cancels == 0u,
	      "armed, VOL- tapped: restart, as ever");
	run(40u, true, -1);              /* 1 s */
	CHECK(R.n_cancels == 1u, "armed, VOL- held: cancel, once (%u)", R.n_cancels);
	CHECK(R.n_actions == 1u, "and the hold changed no song");
	run(4u, true, 0);
	CHECK(R.n_actions == 1u && R.n_cancels == 1u, "nor did its release");

	/* a loop or the FX overlay owns the pair: neither gesture exists */
	rig_on(5u, 2u);
	R.mash_armed = true;
	{
		unsigned i;

		for (i = 0u; i < 40u; i++) {
			pass(true, +1, true);    /* a loop is running */
		}
		for (i = 0u; i < 4u; i++) {
			pass(true, 0, true);
		}
		for (i = 0u; i < 40u; i++) {
			pass(true, -1, true);
		}
	}
	CHECK(R.n_arms == 0u && R.n_cancels == 0u && R.n_actions == 0u,
	      "with a loop running FUNCTION + Volume is the loop's: no arm, no cancel, no song change");

	/* FUNCTION let go a moment before VOL+: still a tap */
	rig_on(5u, 2u);
	run(3u, true, +1);
	run(1u, false, +1);
	CHECK(R.n_actions == 1u && R.last == ST_NAV_NEXT,
	      "FUNCTION up just before VOL+: next song all the same (%u)", R.n_actions);
	run(20u, false, 0);
	run(1u, true, +1);
	CHECK(R.n_arms == 0u, "and the next FUNCTION + VOL+ starts from nothing: it does not arm at once");
	run(2u, true, 0);
}

static void test_the_chord_is_not_two_presses(void)
{
	/* Both Volume buttons with FUNCTION is the FX overlay's entry, not a
	 * next and a previous. */
	rig_on(5u, 2u);
	chord(true);
	CHECK(R.n_actions == 0u && R.pos == 2u, "FUNCTION + both Volume buttons: no song change");
	CHECK(R.n_opens == 1u && R.fxo.fx_open, "it opened the FX overlay, as it always has");
	/* arriving 50 ms apart is still the chord */
	rig_on(5u, 2u);
	run(2u, true, -1);
	run(2u, true, VOL_BOTH_DOWN);
	run(3u, true, 0);
	CHECK(R.n_actions == 0u && R.n_opens == 1u, "VOL- then VOL+ 50 ms later: still the chord, no song change");
}

static void test_rapid_navigation_lands_on_the_right_song(void)
{
	int i;

	rig_on(7u, 1u);
	for (i = 0; i < 5; i++) {
		run(1u, true, +1);       /* 25 ms down */
		run(1u, true, 0);        /* 25 ms up   */
	}
	CHECK(R.n_next == 5u && R.pos == 6u, "five taps in 250 ms: five songs on (1 -> 6)");
	for (i = 0; i < 9; i++) {
		run(1u, true, +1);
		run(1u, true, 0);
	}
	CHECK(R.pos == (6u + 9u) % 7u, "nine more: position %u, wrapping twice", (unsigned)R.pos);
	press(-1);
	for (i = 0; i < 3; i++) {
		run(1u, true, -1);
		run(1u, true, 0);
	}
	CHECK(R.n_restart == 1u && R.n_prev == 3u && R.pos == (1u + 7u - 3u) % 7u,
	      "restart then three quick previous: three songs back");
	/* rolling from one button to the other without a gap */
	rig_on(7u, 3u);
	run(8u, true, +1);
	run(8u, true, -1);
	run(2u, true, 0);
	CHECK(R.n_next == 1u && R.n_restart == 1u && R.pos == 4u,
	      "VOL+ held, then straight to VOL-: one next, one restart");
}

static void test_empty_and_single_song(void)
{
	rig_on(0u, 0u);
	press(+1);
	CHECK(R.last == ST_NAV_EMPTY && R.pos == 0u, "empty library, VOL+: EMPTY, nothing selected");
	press(-1);
	press(-1);
	CHECK(R.n_empty == 3u && R.n_restart == 0u && R.n_prev == 0u && !R.nav.window_open,
	      "empty library, VOL- twice: EMPTY both times, no window");

	rig_on(1u, 0u);
	press(+1);
	CHECK(R.last == ST_NAV_NEXT && R.pos == 0u, "one song, next: the same song (from its beginning)");
	press(-1);
	press(-1);
	CHECK(R.n_restart == 1u && R.n_prev == 1u && R.pos == 0u, "one song, restart then previous: still that song");
}

/* ---- ownership -------------------------------------------------------- */

static void test_hierarchy(void)
{
	int i;

	CHECK(st_fnvol_owner(true, false) == ST_FNVOL_LOOP, "a loop owns FUNCTION + Volume");
	CHECK(st_fnvol_owner(true, true) == ST_FNVOL_LOOP, "a loop owns it over an open FX overlay");
	CHECK(st_fnvol_owner(false, true) == ST_FNVOL_FX, "the open overlay owns it when no loop does");
	CHECK(st_fnvol_owner(false, false) == ST_FNVOL_NAV, "navigation is what is left");

	/* 1. a loop */
	rig_on(5u, 2u);
	for (i = 0; i < 3; i++) {
		pass(true, +1, true);
	}
	pass(true, 0, true);
	for (i = 0; i < 8; i++) {
		pass(true, -1, true);
	}
	pass(true, 0, true);
	CHECK(R.n_fires == 2u, "the two presses were real presses (%u fire edges)", R.n_fires);
	CHECK(R.n_actions == 0u && R.pos == 2u, "with a loop active, FUNCTION + VOL never changes song");

	/* 2. the FX overlay, open, no loop: the press is the target walk */
	rig_on(5u, 2u);
	chord(false);
	CHECK(R.fxo.fx_open, "FX overlay open");
	press(+1);
	press(-1);
	CHECK(R.n_actions == 0u && R.pos == 2u, "with the FX overlay open, FUNCTION + VOL never changes song");
	CHECK(R.n_fires == 0u, "the overlay spent both presses itself (its target walk)");

	/* 3. a latched effect with the overlay CLOSED does not take it */
	R.track = ST_FX_BIT(ST_FX_ECHO);     /* FUNCTION + Track tap: latch */
	run(3u, true, 0);
	R.track = 0u;
	run(3u, true, 0);
	run(2u, false, 0);
	chord(false);                        /* close the overlay */
	CHECK(!R.fxo.fx_open && R.fxo.latch_mask == ST_FX_BIT(ST_FX_ECHO),
	      "overlay closed, echo still latched");
	press(+1);
	CHECK(R.n_next == 1u && R.pos == 3u, "FUNCTION + VOL+ with only a latched effect: next song");
	CHECK(R.fxo.latch_mask == ST_FX_BIT(ST_FX_ECHO), "and the latch is untouched by it");
}

static void test_no_function_no_navigation(void)
{
	rig_on(5u, 2u);
	run(40u, false, +1);
	run(4u, false, 0);
	run(2u, false, -1);
	run(4u, false, 0);
	CHECK(R.n_fires == 2u, "two real Volume presses");
	CHECK(R.n_actions == 0u && R.pos == 2u, "Volume without FUNCTION is master volume: no navigation");
	/* FUNCTION arriving on a Volume button that is already down and already
	 * dispatched does not turn that press into a navigation */
	run(8u, false, -1);
	run(20u, true, -1);
	CHECK(R.n_actions == 0u, "FUNCTION joining a Volume button already held: nothing");
	run(2u, true, 0);
	press(-1);
	CHECK(R.n_actions == 1u, "the next press, made under FUNCTION, navigates");
}

static void test_another_mode_cancels_the_pending_previous(void)
{
	rig_on(5u, 2u);
	press(-1);
	CHECK(R.last == ST_NAV_RESTART && R.nav.window_open, "restart: the window is open");
	pass(true, 0, true);             /* a loop starts, one pass */
	CHECK(!R.nav.window_open, "a loop taking the controls closes it");
	press(-1);
	CHECK(R.last == ST_NAV_RESTART && R.n_prev == 0u && R.pos == 2u,
	      "so VOL- 150 ms later is a restart, not a previous");

	rig_on(5u, 2u);
	press(-1);
	run(2u, false, 0);
	chord(false);                    /* the FX overlay opens ... */
	CHECK(R.fxo.fx_open && !R.nav.window_open, "the FX overlay opening closes it too");
	chord(false);                    /* ... and closes again */
	press(-1);
	CHECK(R.last == ST_NAV_RESTART && R.n_prev == 0u, "VOL- after it, inside 2 s: a restart");

	/* a press that began before a loop took over is the loop's, not ours */
	rig_on(5u, 2u);
	pass(true, +1, false);
	pass(true, +1, true);
	pass(true, 0, true);
	CHECK(R.n_actions == 0u, "a tap released under a loop that started mid-press does not change song");
}

/* ---- the escape hatch ------------------------------------------------- */

static void test_power_off_is_never_masked(void)
{
	int64_t t_ref;

	/* baseline: FUNCTION alone */
	rig_on(5u, 2u);
	t_ref = R.now;
	run(260u, true, 0);
	CHECK(R.off && R.off_ms - t_ref == ST_PWR_OFF_MS, "FUNCTION alone: off at %d ms exactly (got %d)",
	      ST_PWR_OFF_MS, (int)(R.off_ms - t_ref));
	CHECK(R.n_actions == 0u, "and a FUNCTION hold on its own never navigates");

	/* from every navigation state, with FUNCTION still held: the hold
	 * clock runs from the moment the Volume button is no longer down, and
	 * reaches 5.000 s whatever navigation was in the middle of. */
	{
		static const char *const NAME[] = {
			"just after a next", "just after a restart (window open)",
			"just after a previous", "on an empty library",
			"with a tap still down", "after a 10 s Volume hold",
		};
		int64_t off_nav[6], off_ctl[6];
		int s, mode;

		for (mode = 0; mode < 2; mode++) {
			for (s = 0; s < 6; s++) {
				rig_on(s == 3 ? 0u : 5u, 2u);
				R.nav_disabled = (mode == 1);
				switch (s) {
				case 0: press(+1); break;
				case 1: press(-1); break;
				case 2: press(-1); press(-1); break;
				case 3: press(+1); break;
				case 4: run(2u, true, -1); break;      /* a tap still down */
				default: run(400u, true, +1); break;
				}
				t_ref = R.now;
				run(400u, true, 0);
				(mode == 0 ? off_nav : off_ctl)[s] = R.off ? R.off_ms - t_ref : -1;
			}
		}
		for (s = 0; s < 6; s++) {
			CHECK(off_nav[s] > 0, "%s: FUNCTION still held powers off", NAME[s]);
			/* st_pwr_hold.c restarts its one clock when the other
			 * control is seen released; where exactly inside these
			 * few passes is its business (and test_power_hold.c's).
			 * What matters here is that it is the ordinary 5 s. */
			CHECK(off_nav[s] >= ST_PWR_OFF_MS - 3 * PASS_MS &&
			      off_nav[s] <= ST_PWR_OFF_MS + 2 * PASS_MS,
			      "%s: %d ms after the Volume button came up -- the ordinary 5 s hold",
			      NAME[s], (int)off_nav[s]);
			CHECK(off_nav[s] == off_ctl[s],
			      "%s: to the millisecond when it would with navigation removed (%d vs %d)",
			      NAME[s], (int)off_nav[s], (int)off_ctl[s]);
		}
	}
}

static void test_navigating_is_not_a_power_off(void)
{
	int i;

	/* thirty seconds of FUNCTION held, a song every three: never off */
	rig_on(6u, 0u);
	for (i = 0; i < 10; i++) {
		wait_ms(2800u, true);
		press(+1);
	}
	CHECK(!R.off, "FUNCTION held 30 s while navigating every 3 s: the device stays on");
	CHECK(R.n_next == 10u, "and every one of the ten presses navigated");
	/* a press at 4.9 s into the hold rescues it and restarts the clock */
	rig_on(6u, 0u);
	wait_ms(4900u, true);
	press(-1);
	wait_ms(4800u, true);
	CHECK(!R.off && R.n_restart == 1u, "a press at 4.9 s is a navigation, and the 5 s starts again");
	wait_ms(400u, true);
	CHECK(R.off, "left alone after it, FUNCTION still powers off");
}

/* ---- the audio thread's half ------------------------------------------ */

static void test_audio_handshake(void)
{
	st_nav_audio_t a = { 0 };

	CHECK(st_nav_audio_step(&a, false, true) == ST_NAV_AUDIO_RUN, "no hold: run");
	CHECK(st_nav_audio_step(&a, true, true) == ST_NAV_AUDIO_FADE, "hold while sounding: one faded block");
	CHECK(st_nav_audio_step(&a, true, true) == ST_NAV_AUDIO_SILENT, "then silence");
	CHECK(st_nav_audio_step(&a, true, false) == ST_NAV_AUDIO_SILENT, "and silence");
	CHECK(st_nav_audio_step(&a, true, true) == ST_NAV_AUDIO_SILENT,
	      "never a second fade inside one hold, even once the new song is selected");
	CHECK(st_nav_audio_step(&a, false, true) == ST_NAV_AUDIO_RUN, "hold released: run");
	CHECK(st_nav_audio_step(&a, true, true) == ST_NAV_AUDIO_FADE, "the next change fades again");
	CHECK(st_nav_audio_step(&a, false, false) == ST_NAV_AUDIO_RUN, "released");
	CHECK(st_nav_audio_step(&a, true, false) == ST_NAV_AUDIO_SILENT,
	      "hold while stopped: straight to silence, nothing to fade");
	CHECK(st_nav_audio_step(&a, true, true) == ST_NAV_AUDIO_SILENT, "and no late fade");
}

static void test_fade_reaches_exactly_zero(void)
{
	int16_t s[512];
	int16_t prev_l;
	unsigned f, rises = 0;
	int32_t max_step = 0;

	for (f = 0; f < 256u; f++) {
		s[2u * f] = 32767;
		s[2u * f + 1u] = -32768;
	}
	st_nav_fade_out(s, 256u);
	CHECK(s[0] == 32767 && s[1] == -32768, "the first frame is untouched (%d, %d)", s[0], s[1]);
	CHECK(s[510] == 0 && s[511] == 0, "the last frame is exactly zero");
	prev_l = s[0];
	for (f = 1; f < 256u; f++) {
		const int32_t d = (int32_t)prev_l - (int32_t)s[2u * f];

		if (d < 0) {
			rises++;
		}
		if (d > max_step) {
			max_step = d;
		}
		prev_l = s[2u * f];
	}
	CHECK(rises == 0u, "full scale ramps down monotonically");
	CHECK(max_step <= 130, "in steps no larger than 1/255 of full scale (%d)", (int)max_step);
	CHECK(s[2u * 128u] > 16000 && s[2u * 128u] < 16500, "half way down at the middle (%d)", s[256]);
	CHECK(s[2u * 128u + 1u] < -16000 && s[2u * 128u + 1u] > -16500, "both channels alike");
}

/* ---- no sound of the last song in the next ----------------------------- */

/*
 * main.c empties the FX rack in the reload fence (st_fx_reset(), which the
 * wiring check pins there). This is what that buys: with an echo latched
 * through a song change, the new song does not open with the old one's
 * tail -- and the rack is not left dead by it either.
 */
static st_fx_t g_fx, g_fx_kept;

static unsigned fx_run(st_fx_t *fx, int32_t level, unsigned blocks)
{
	static const uint8_t macro[ST_FX_COUNT] = {
		[ST_FX_FILTER] = ST_FX_MACRO_DEFAULT_FILTER, [ST_FX_ECHO] = ST_FX_MACRO_DEFAULT_ECHO,
		[ST_FX_DIRT] = ST_FX_MACRO_DEFAULT_DIRT, [ST_FX_STUTTER] = ST_FX_MACRO_DEFAULT_STUTTER,
	};
	static int32_t io[2u * ST_FX_BLOCK_FRAMES];
	unsigned nonzero = 0, b, f;

	for (b = 0; b < blocks; b++) {
		for (f = 0; f < ST_FX_BLOCK_FRAMES; f++) {
			const int32_t v = ((f / 24u) & 1u) ? level : -level;   /* a 1 kHz square */

			io[2u * f] = v;
			io[2u * f + 1u] = v;
		}
		/* 120 BPM at 48 kHz; the echo latched, as the control overlay would
		 * keep publishing it across the change */
		st_fx_prepare(fx, 24000u, ST_FX_RATE_ONE, ST_FX_BIT(ST_FX_ECHO), macro);
		st_fx_process_block(fx, io, ST_FX_BLOCK_FRAMES);
		for (f = 0; f < 2u * ST_FX_BLOCK_FRAMES; f++) {
			nonzero += (io[f] != 0);
		}
	}
	return nonzero;
}

static void test_fx_history_does_not_cross_a_song_change(void)
{
	unsigned tail_kept, tail_reset, alive;

	st_fx_reset(&g_fx);
	(void)fx_run(&g_fx, 2000000, 190u);          /* one second of the old song, loud */
	g_fx_kept = g_fx;

	/* without the reset: silence in, the old song's echo out */
	tail_kept = fx_run(&g_fx_kept, 0, 190u);
	CHECK(tail_kept > 1000u, "the test can hear a tail: %u non-zero samples of echo after the "
	      "input went silent", tail_kept);

	/* the song change */
	st_fx_reset(&g_fx);
	tail_reset = fx_run(&g_fx, 0, 190u);
	CHECK(tail_reset == 0u, "after the reset, a second of silence in is a second of exact "
	      "silence out (%u non-zero samples)", tail_reset);

	/* and the latched echo still works on the new song */
	alive = fx_run(&g_fx, 2000000, 20u);
	(void)fx_run(&g_fx, 2000000, 170u);
	CHECK(alive > 0u && st_fx_running(&g_fx), "the rack is running on the new song's audio");
	CHECK(fx_run(&g_fx, 0, 190u) > 1000u, "and the new song has an echo of its own");
}

int main(void)
{
	RUN(test_next_restart_previous);
	RUN(test_wraps_at_both_ends);
	RUN(test_window_is_two_seconds_from_the_accepted_press);
	RUN(test_window_refreshes_on_each_previous);
	RUN(test_function_may_be_released_inside_the_window);
	RUN(test_next_closes_the_window);
	RUN(test_one_action_per_press);
	RUN(test_hold_arms_and_hold_cancels);
	RUN(test_the_chord_is_not_two_presses);
	RUN(test_rapid_navigation_lands_on_the_right_song);
	RUN(test_empty_and_single_song);
	RUN(test_hierarchy);
	RUN(test_no_function_no_navigation);
	RUN(test_another_mode_cancels_the_pending_previous);
	RUN(test_power_off_is_never_masked);
	RUN(test_navigating_is_not_a_power_off);
	RUN(test_audio_handshake);
	RUN(test_fade_reaches_exactly_zero);
	RUN(test_fx_history_does_not_cross_a_song_change);

	printf("\n%d cases, %d checks, %d failures\n", g_cases, g_checks, g_failures);
	if (g_failures == 0) {
		printf("SONG NAVIGATION: one action per press, and the power hold is untouched\n");
	}
	return g_failures ? 1 : 0;
}
