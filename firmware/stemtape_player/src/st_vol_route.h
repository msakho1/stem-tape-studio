/*
 * st_vol_route.h -- WHO A VOLUME-RAIL PRESS BELONGS TO, and the master-volume
 * step it may cause (st68).
 *
 * PRODUCTION CODE. main.c's control pass calls st_vol_route_overlay_in(),
 * st_vol_route_loop_tap() and st_vol_route_master(), in that order; tests/test_vol_route_gate.c links this header together with the real
 * st_fx_ctl.c, st_ctl.c and st_loop.c and drives the chain with ADC sample
 * sequences, so the decision that changes master volume is the same code on
 * the device and in the gate.
 *
 * ---- THE DEFECT (st67 hardware: "volume randomly decreased") ---------------
 *
 * The Volume buttons and the pitch rocker are ONE resistor ladder (AIN1):
 *
 *      idle ~5    rocker-down ~404    Vol- ~737    rocker-up ~1220
 *      Vol+ ~1825    Vol- + Vol+ ~2024
 *
 * A press or release of anything above Vol- in that list sweeps the rail
 * THROUGH the Vol- band. The master-volume path, the loop dispatcher and the
 * pitch rocker each need three agreeing passes (~24 ms) before they believe a
 * reading, so a sweep passes them by. The FX overlay did not: main.c fed it
 * the single-sample decode, and the overlay's chord machine reads one sample
 * of Vol- followed by anything else as "a short tap that was not a chord" --
 * and fires vol_minus_fire, which main.c applies as one master-volume step
 * down (about 3 dB). So:
 *
 *   - raising the pitch (rocker up, ~1220) could lower the volume, on the
 *     press or the release; lowering it (rocker down, ~404) never could, as
 *     reported;
 *   - lengthening a loop (Vol+ under the loop's modifier, ~1825) could lower
 *     the volume the same way.
 *
 * And a REAL Volume press under the loop's modifier did two things. The
 * overlay withholds every Volume press for its 120 ms chord window and claims
 * it meanwhile, so the loop dispatcher saw nothing until the window closed --
 * and the overlay then fired master volume itself, either on the release (a
 * quick tap: master volume changed, the loop did NOT resize) or on the window
 * expiring (a held press: master volume changed, THEN the loop resized). That
 * is the reduction reported while shortening a loop at unity.
 *
 * One root, two symptoms: the master-volume decision accepted a press that
 * the rest of the control surface either never saw or had already given to
 * the loop.
 *
 * ---- THE RULES THIS FILE IMPLEMENTS ---------------------------------------
 *
 *   1. Every consumer of the rail sees the SAME debounced reading: three
 *      agreeing passes, the debounce the master and loop paths already used.
 *      The overlay now gets it too.
 *   2. While the loop owns Volume -- a loop is running and its modifier (PLAY
 *      while momentary, FUNCTION once latched) is held -- a Volume press is
 *      CLAIMED by the loop for as long as it is physically down, and master
 *      volume does not step for it, even if the modifier is let go first (the
 *      old path stepped it by hold-to-repeat the moment the modifier went).
 *   3. The overlay still sees every press, so the FX chord (both Volume
 *      buttons, with or without FUNCTION) works exactly as before, a loop
 *      running or not. What it fires for a press the loop owns is routed to
 *      the loop: a quick tap it withheld becomes the loop resize the tap was
 *      meant to be (st67 turned it into a master-volume step and did not
 *      resize) -- and so is the fire of a press held past the chord window
 *      (st71; st68 dropped that one and waited for the rail, which lost
 *      every press that ended first).
 *   4. Master volume steps only for a press nobody else owns. The pitch
 *      rocker never reaches it.
 *
 * Nothing here scales audio; there is no gain compensation anywhere. A
 * master-volume step is still exactly one g_vol_table[] step.
 */

#ifndef STEMTAPE_PLAYER_VOL_ROUTE_H_
#define STEMTAPE_PLAYER_VOL_ROUTE_H_

#include <stdbool.h>
#include <stdint.h>

#include "st_vol_ladder.h"

/* Agreeing passes before a reading is believed -- the value main.c's own
 * master-volume and pitch debounce and st_ctl.c's ST_CTL_VOL_SETTLE use. */
#define ST_VOL_ROUTE_SETTLE 3

/* Hold-to-repeat timing of master volume, unchanged from main.c. */
#define ST_VOL_ROUTE_REPEAT_DELAY_MS 500
#define ST_VOL_ROUTE_REPEAT_MS       110

typedef struct {
	/* (1) the one debounced reading */
	enum vol_btn deb_cand;
	int          deb_n;
	enum vol_btn deb;
	/* (2) the loop's claim on the press currently down */
	bool         loop_claim;
	/* (3) the master-volume path: commit, repeat, overlay-edge latch */
	enum vol_btn vcommit;
	enum vol_btn vbefore;     /* vcommit as it was before this pass's update */
	enum vol_btn vcand;
	int          vcnt;
	int64_t      vrep_t;
	int64_t      vrep_last;
	bool         vfired;
} st_vol_route_t;

static inline void st_vol_route_reset(st_vol_route_t *r)
{
	r->deb_cand   = VOL_NONE;
	r->deb_n      = 0;
	r->deb        = VOL_NONE;
	r->loop_claim = false;
	r->vcommit    = VOL_NONE;
	r->vbefore    = VOL_NONE;
	r->vcand      = VOL_NONE;
	r->vcnt       = 0;
	r->vrep_t     = -1;
	r->vrep_last  = 0;
	r->vfired     = false;
}

static inline bool st_vol_route_is_volume(enum vol_btn b)
{
	return b == VOL_DOWN || b == VOL_UP || b == VOL_BOTH;
}

/*
 * STEP 1, once per pass, BEFORE the FX overlay. `raw` is the pass's single
 * decode of the rail; `loop_owns` is st_ctl's vol_owned from the previous pass
 * (the loop is running and its modifier is held). Returns the debounced
 * reading the overlay must be fed instead of `raw`.
 */
static inline enum vol_btn st_vol_route_overlay_in(st_vol_route_t *r, enum vol_btn raw,
						    bool loop_owns)
{
	if (raw == r->deb_cand) {
		if (r->deb_n < ST_VOL_ROUTE_SETTLE) {
			r->deb_n++;
		}
	} else {
		r->deb_cand = raw;
		r->deb_n    = 1;
	}
	if (r->deb_n >= ST_VOL_ROUTE_SETTLE) {
		r->deb = r->deb_cand;
	}
	if (r->deb == VOL_NONE) {
		r->loop_claim = false;
	} else if (loop_owns && st_vol_route_is_volume(r->deb)) {
		r->loop_claim = true;
	}
	return r->deb;
}

/* While true, master volume must not step: the loop owns the press. */
static inline bool st_vol_route_loop_claimed(const st_vol_route_t *r)
{
	return r->loop_claim;
}

/*
 * STEP 2, right after the overlay, before the loop dispatcher. Returns the
 * loop-resize direction of the overlay's fire (-1, +1) or 0, and claims the
 * press for the loop.
 *
 * st71: EVERY FIRE WHILE THE LOOP OWNS VOLUME IS THE RESIZE, tap or not.
 *
 * The overlay fires exactly once per press: on release if the press was
 * shorter than its chord window, or when the window expires with the button
 * still down. st68 handed only the first kind on. The second it left for the
 * dispatcher to "take from the rail" -- which needs the rail to hold for
 * ST_CTL_VOL_SETTLE more passes AFTER the window has expired. A press that
 * ended in between was neither: no tap, no settled level, NO RESIZE. With
 * PLAY held (8 ms passes) that swallowed every press of about 130..160 ms;
 * with FUNCTION held (main.c's FUNCTION branch, 25 ms passes) every press of
 * about 130..220 ms -- the length of an ordinary deliberate press. Three of
 * them down and three up could leave the loop anywhere.
 *
 * So the fire is the edge, always, and the rail is not consulted for a press
 * the loop has claimed (st_vol_route_loop_dir(), below): one press, one
 * fire, one resize, whatever its length.
 */
static inline int st_vol_route_loop_tap(st_vol_route_t *r, bool fire_minus, bool fire_plus,
					 bool loop_owns)
{
	if (!loop_owns || (!fire_minus && !fire_plus)) {
		return 0;
	}
	r->loop_claim = true;
	return fire_minus ? -1 : 1;
}

/*
 * The LEVEL the loop dispatcher is shown for this pass: 0 while the loop has
 * claimed the press (its edge arrives through st_vol_route_loop_tap() and
 * must not be counted a second time off the rail), otherwise the plain
 * direction of `vraw`.
 */
static inline int st_vol_route_loop_dir(const st_vol_route_t *r, enum vol_btn vraw)
{
	if (r->loop_claim) {
		return 0;
	}
	return (vraw == VOL_DOWN) ? -1 : (vraw == VOL_UP) ? 1 : 0;
}

/*
 * STEP 3, once per pass, where main.c changes master volume. Returns the step
 * to apply to g_vol_idx: -1, 0 or +1.
 *
 *   vraw          the pass's decode after the overlay's consumption (VOL_NONE
 *                 when the overlay claimed the press) -- the master path's
 *                 own three-pass debounce runs on it, and its committed value
 *                 (r->vcommit) is also what the pitch rocker reads
 *   rail_idle     the rail is physically idle this pass (re-arms vfired)
 *   fire_minus,   the overlay's one-pass "ordinary press, act on it once"
 *   fire_plus
 *   ctl_consumed  st_ctl's vol_consumed: the loop resized on this press
 *   now_ms        k_uptime_get()
 */
static inline int st_vol_route_master(st_vol_route_t *r, enum vol_btn vraw,
				       bool rail_idle, bool fire_minus, bool fire_plus,
				       bool ctl_consumed, int64_t now_ms)
{
	const enum vol_btn vbefore = r->vcommit;
	const bool owned = ctl_consumed || r->loop_claim;
	int vdir;
	int step = 0;

	r->vbefore = vbefore;
	if (vraw == r->vcommit) {
		r->vcnt = 0;
	} else if (vraw == r->vcand) {
		if (++r->vcnt >= ST_VOL_ROUTE_SETTLE) {
			r->vcommit = vraw;
			r->vcnt = 0;
		}
	} else {
		r->vcand = vraw;
		r->vcnt = 1;
	}

	vdir = (r->vcommit == VOL_UP) ? 1 : (r->vcommit == VOL_DOWN) ? -1 : 0;
	if (owned) {
		vdir = 0;
	}

	/* ONE CLICK, ONE STEP: the overlay's own edge, for a tap it withheld
	 * through its chord window. */
	{
		int fdir = 0;

		if (fire_plus) {
			fdir = 1;
		}
		if (fire_minus) {
			fdir = -1;
		}
		if (fdir != 0 && !owned) {
			step = fdir;
			r->vfired = true;
			r->vrep_t = now_ms;
			r->vrep_last = now_ms;
		}
	}

	if (vdir != 0) {
		if (r->vcommit != vbefore) {
			if (!r->vfired) {
				step = vdir;
				r->vrep_t = now_ms;
				r->vrep_last = now_ms;
			}
		} else if (now_ms - r->vrep_t >= ST_VOL_ROUTE_REPEAT_DELAY_MS &&
			   now_ms - r->vrep_last >= ST_VOL_ROUTE_REPEAT_MS) {
			step = vdir;
			r->vrep_last = now_ms;
		}
	} else {
		r->vrep_t = -1;
	}
	if (rail_idle) {
		r->vfired = false;
	}
	return step;
}

#endif /* STEMTAPE_PLAYER_VOL_ROUTE_H_ */
