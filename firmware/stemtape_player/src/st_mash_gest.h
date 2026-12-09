/*
 * st_mash_gest.h -- the performer's side of a stem-based transition (st83):
 * which presses arm it, move it and cancel it, and where it has been moved
 * to. Pure: no transport, no storage, no audio. st_mash.h is the rest.
 *
 * THE GESTURES
 *
 *   FUNCTION + VOL+   tap    next song, as it always was -- now on the release
 *                     hold   ARM the next song for a transition
 *   ROCKER UP         hold   move towards the incoming song  } with a transition
 *   ROCKER DOWN       hold   move back towards the outgoing  } armed; a CLICK is
 *                            song                            } still a pitch click
 *   (rocker released)        stay where it is
 *   FUNCTION + VOL-   hold   CANCEL: walk back to the outgoing song and disarm
 *                     tap    previous / restart, as it always was
 *
 * Two existing gestures share buttons with these, and neither is taken away:
 *
 *   FUNCTION + VOL+ used to fire "next song" 120 ms into a hold. It now fires
 *   on the release of a press shorter than ST_MASH_HOLD_MS, so a tap is as
 *   quick as the finger and a hold means something else.
 *
 *   The bare rocker is the pitch: one click half a semitone, two a whole one,
 *   and holding it did nothing. With a transition armed -- and only then --
 *   holding it moves the transition; a click is untouched.
 *
 * FUNCTION + Volume belongs to navigation only while no loop is running and
 * the FX overlay is closed (st_songnav.h's st_fnvol_owner()). With either,
 * the pair is theirs, exactly as before, and neither ARM nor CANCEL exists.
 */
#ifndef STEMTAPE_PLAYER_ST_MASH_GEST_H_
#define STEMTAPE_PLAYER_ST_MASH_GEST_H_

#include <stdbool.h>
#include <stdint.h>

/* The transition is a position: one unit per stem, in Q8. */
#define ST_MASH_GEST_STEMS 4u
#define ST_MASH_POS_ONE    256u
#define ST_MASH_POS_MAX    (ST_MASH_GEST_STEMS * ST_MASH_POS_ONE)

/* FUNCTION + VOL+ held this long arms the next song; let go sooner and it is
 * the ordinary "next song". FUNCTION + VOL- held this long, with a transition
 * armed, cancels it. */
#define ST_MASH_HOLD_MS 500u
/*
 * WHEN IS A BUTTON UP. The Volume rail is a resistor ladder read once a pass.
 * A press that is still short -- inside ST_MASH_TAP_MS, the old chord window
 * -- is up the first time it reads up, exactly as a tap always was, so quick
 * taps stay quick. A press that has outlasted that is on its way to being a
 * HOLD, and is up only when it has read up ST_MASH_RELEASE_PASSES times in a
 * row: one reading that falls out of its band must not turn "arm the next
 * song" into "load the next song" in the middle of a set.
 */
#define ST_MASH_TAP_MS         120u
#define ST_MASH_RELEASE_PASSES 2u
/* ...and a press that nobody has looked at for this long is not a press any
 * more: FUNCTION was up in between, whatever happened to the button. Without
 * this a VOL+ left "down" by a gesture that was interrupted would arm the
 * instant FUNCTION + VOL+ was next touched. */
#define ST_MASH_FNVOL_STALE_MS 150u
/* The rocker has been let go, as far as a hold is concerned, if nothing has
 * looked at it for this long: another gesture has the rail. */
#define ST_MASH_ROCKER_STALE_MS 80u
/* The bare rocker held this long, with a transition armed, moves it. It is
 * inside the pitch click's own double-click window (st_pitch.h), so the click
 * the press began has not been committed yet and is withdrawn. */
#define ST_MASH_ROCKER_HOLD_MS 300u
/* One stem takes this long to cross with the rocker held. */
#define ST_MASH_STEM_MS 2000u
/* st84: a stem that has been taken at least this far (of ST_MASH_POS_ONE) when
 * the rocker is let go finishes its crossing; one that has only just been
 * started goes back to where it was. 375 ms of travel: long enough that
 * letting go a moment late at the end of one stem does not send the next,
 * short enough that the stem's filter has only begun to move. */
#define ST_MASH_COMMIT 48u

typedef struct {
	uint8_t  plus_down;       /* FUNCTION + VOL+ is being timed */
	uint8_t  plus_fired;      /* ...and has already armed */
	uint8_t  minus_down;
	uint8_t  minus_fired;
	uint8_t  plus_gap;        /* passes in a row the button has read as up */
	uint8_t  minus_gap;
	uint32_t plus_t0;
	uint32_t minus_t0;
	uint32_t fn_seen;         /* when FUNCTION + Volume was last looked at */
	int8_t   rk_dir;          /* the rocker direction being timed */
	uint8_t  rk_moving;       /* ...and it is past the hold: moving */
	uint32_t rk_t0;
	uint32_t rk_last;         /* when the position was last advanced */
	uint32_t rk_seen;         /* when the rocker was last looked at */
	uint32_t pos_q16;         /* the position, with the integrator's fraction */
	uint8_t  cancelling;      /* walking back to zero on its own */
	int8_t   coast_dir;       /* st84: the way the stem in flight is finishing */
	uint8_t  coast_set;       /* ...decided, for this release */
} st_mash_gest_t;

typedef struct {
	int8_t nav_dir;           /* an ordinary song change: +1 next, -1 previous */
	bool   arm;
	bool   cancel;
} st_mash_gest_out_t;

static inline void st_mash_gest_reset(st_mash_gest_t *g)
{
	g->plus_down = g->plus_fired = 0u;
	g->minus_down = g->minus_fired = 0u;
	g->plus_gap = g->minus_gap = 0u;
	g->plus_t0 = g->minus_t0 = 0u;
	g->fn_seen = 0u;
	g->rk_dir = 0;
	g->rk_moving = 0u;
	g->rk_t0 = g->rk_last = g->rk_seen = 0u;
	g->pos_q16 = 0u;
	g->cancelling = 0u;
	g->coast_dir = 0;
	g->coast_set = 0u;
}

/*
 * FUNCTION + VOLUME, while that pair belongs to song navigation
 * (st_fnvol_owner() == ST_FNVOL_NAV; `owner_nav`). Call every control pass
 * with FUNCTION held.
 *
 *   VOL+   let go inside ST_MASH_HOLD_MS    next song, on the release
 *          still down at ST_MASH_HOLD_MS    ARM, once; the release does nothing
 *   VOL-   no transition armed              `minus_fire` passes straight
 *                                           through: exactly what it was
 *          armed, let go inside the hold    previous / restart, on the release
 *          armed, still down at the hold    CANCEL, once
 *
 * If the pair stops belonging to navigation while a button is down, the
 * press is forgotten: it is somebody else's press now.
 */
static inline void st_mash_gest_fnvol(st_mash_gest_t *g, bool owner_nav, bool plus, bool minus,
				       bool minus_fire, bool armed, uint32_t now_ms,
				       st_mash_gest_out_t *out)
{
	out->nav_dir = 0;
	out->arm     = false;
	out->cancel  = false;

	if ((uint32_t)(now_ms - g->fn_seen) > ST_MASH_FNVOL_STALE_MS) {
		g->plus_down = g->plus_fired = 0u;
		g->minus_down = g->minus_fired = 0u;
		g->plus_gap = g->minus_gap = 0u;
	}
	g->fn_seen = now_ms;
	if (!owner_nav) {
		g->plus_down = g->plus_fired = 0u;
		g->minus_down = g->minus_fired = 0u;
		return;
	}
	if (plus) {
		g->plus_gap = 0u;
		if (g->plus_down == 0u) {
			g->plus_down  = 1u;
			g->plus_fired = 0u;
			g->plus_t0    = now_ms;
		} else if (g->plus_fired == 0u &&
			   (uint32_t)(now_ms - g->plus_t0) >= ST_MASH_HOLD_MS) {
			g->plus_fired = 1u;
			out->arm = true;
		}
	} else if (g->plus_down != 0u &&
		   (++g->plus_gap >= ST_MASH_RELEASE_PASSES ||
		    (uint32_t)(now_ms - g->plus_t0) <= ST_MASH_TAP_MS)) {
		if (g->plus_fired == 0u) {
			out->nav_dir = 1;
		}
		g->plus_down = 0u;
	}
	if (!armed) {
		g->minus_down = g->minus_fired = 0u;
		if (minus_fire && out->nav_dir == 0) {
			out->nav_dir = -1;
		}
		return;
	}
	if (minus) {
		g->minus_gap = 0u;
		if (g->minus_down == 0u) {
			g->minus_down  = 1u;
			g->minus_fired = 0u;
			g->minus_t0    = now_ms;
		} else if (g->minus_fired == 0u &&
			   (uint32_t)(now_ms - g->minus_t0) >= ST_MASH_HOLD_MS) {
			g->minus_fired = 1u;
			out->cancel = true;
		}
	} else if (g->minus_down != 0u &&
		   (++g->minus_gap >= ST_MASH_RELEASE_PASSES ||
		    (uint32_t)(now_ms - g->minus_t0) <= ST_MASH_TAP_MS)) {
		if (g->minus_fired == 0u && out->nav_dir == 0) {
			out->nav_dir = -1;
		}
		g->minus_down = 0u;
	}
}

/*
 * FUNCTION WAS LET GO. A VOL+ that was down and had not yet armed was a tap
 * whose FUNCTION came up a moment before its Volume did: it is still "next
 * song", and is returned as one. (VOL- likewise, while a transition is armed;
 * with none armed VOL- never came through here.)
 */
static inline int st_mash_gest_fn_up(st_mash_gest_t *g)
{
	int nav = 0;

	if (g->plus_down != 0u && g->plus_fired == 0u) {
		nav = 1;
	} else if (g->minus_down != 0u && g->minus_fired == 0u) {
		nav = -1;
	}
	g->plus_down = g->plus_fired = 0u;
	g->minus_down = g->minus_fired = 0u;
	g->plus_gap = g->minus_gap = 0u;
	return nav;
}

/*
 * THE BARE ROCKER, with a transition armed. `dir` is +1 up, -1 down, 0 at
 * rest, debounced, FUNCTION not held. Returns true on the pass the press
 * turns into a HOLD -- the caller withdraws the pitch click that press began
 * (it is still pending: ST_MASH_ROCKER_HOLD_MS is inside the click's own
 * window) -- and from then on advances the position while the rocker stays
 * down. A press let go sooner is the pitch click it always was, and this does
 * nothing at all.
 *
 * With no transition armed this is never called; the rocker is the pitch.
 */
static inline bool st_mash_gest_rocker(st_mash_gest_t *g, int dir, uint32_t now_ms)
{
	bool became_hold = false;

	g->rk_seen = now_ms;
	if (dir == 0 || (g->rk_dir != 0 && dir != (int)g->rk_dir)) {
		g->rk_dir    = 0;
		g->rk_moving = 0u;
		if (dir == 0) {
			return false;
		}
	}
	if (g->rk_dir == 0) {
		g->rk_dir = (int8_t)dir;
		g->rk_t0  = now_ms;
		return false;
	}
	if (g->rk_moving == 0u && (uint32_t)(now_ms - g->rk_t0) >= ST_MASH_ROCKER_HOLD_MS) {
		g->rk_moving  = 1u;
		g->rk_last    = now_ms;
		g->cancelling = 0u;     /* the performer has taken it back */
		became_hold   = true;
	}
	return became_hold;
}

/*
 * WHERE THE TRANSITION IS, advanced by the time that has passed: towards the
 * incoming song while the rocker is held up, back while it is held down, and
 * back on its own while a cancel is walking it home. Returns the position in
 * Q8 for the audio thread.
 */
static inline uint32_t st_mash_gest_pos(st_mash_gest_t *g, uint32_t now_ms)
{
	const uint32_t max_q16 = ST_MASH_POS_MAX << 8;
	int dir = 0;
	uint32_t dt, step;

	if (g->rk_dir != 0 && (uint32_t)(now_ms - g->rk_seen) > ST_MASH_ROCKER_STALE_MS) {
		g->rk_dir    = 0;       /* nobody is watching the rocker: it is not held */
		g->rk_moving = 0u;
	}
	if (g->cancelling != 0u) {
		dir = -1;
		g->coast_dir = 0;
	} else if (g->rk_moving != 0u) {
		dir = (int)g->rk_dir;
		g->coast_dir = g->rk_dir;
		g->coast_set = 0u;
	}
	dt = (uint32_t)(now_ms - g->rk_last);
	g->rk_last = now_ms;
	if (dt > 100u) {
		dt = 100u;              /* a stalled pass is not a leap */
	}
	step = (dt * (ST_MASH_POS_ONE << 8)) / ST_MASH_STEM_MS;
	if (dir == 0) {
		/*
		 * st84: THE STEM IN FLIGHT FINISHES. The rocker has been let go
		 * (or something else has the rail) with a stem part way across.
		 * A stem part way across is filtered, or silent: left there, it
		 * stays muffled for as long as the performer waits -- which on
		 * hardware is what "the incoming drums are not clear" was. So
		 * the position carries on, at the pace it was moving and in the
		 * direction it was moving, to the end of THAT stem's crossing,
		 * and stops there -- or, if the stem had barely been started
		 * (ST_MASH_COMMIT), goes back to where it was. Where the
		 * transition rests is always a whole number of stems.
		 */
		const uint32_t one = ST_MASH_POS_ONE << 8;
		const uint32_t part = g->pos_q16 % one;

		if (g->coast_dir == 0 || part == 0u) {
			g->coast_dir = 0;
			return g->pos_q16 >> 8;
		}
		if (g->coast_set == 0u) {
			/* Decided once, as the rocker is let go: how far into
			 * THIS stem's crossing, the way it was going? */
			const uint32_t gone = (g->coast_dir > 0) ? part : (one - part);

			if (gone < (ST_MASH_COMMIT << 8)) {
				g->coast_dir = (int8_t)-g->coast_dir;
			}
			g->coast_set = 1u;
		}
		if (g->coast_dir > 0) {
			g->pos_q16 = (one - part <= step) ? (g->pos_q16 - part + one)
							  : (g->pos_q16 + step);
		} else {
			g->pos_q16 = (part <= step) ? (g->pos_q16 - part) : (g->pos_q16 - step);
		}
		return g->pos_q16 >> 8;
	}
	if (dir > 0) {
		g->pos_q16 = (max_q16 - g->pos_q16 < step) ? max_q16 : (g->pos_q16 + step);
	} else {
		g->pos_q16 = (g->pos_q16 < step) ? 0u : (g->pos_q16 - step);
	}
	return g->pos_q16 >> 8;
}

static inline void st_mash_gest_cancel(st_mash_gest_t *g, uint32_t now_ms)
{
	g->cancelling = 1u;
	g->rk_moving  = 0u;
	g->coast_dir  = 0;
	g->rk_last    = now_ms;
}

#endif /* STEMTAPE_PLAYER_ST_MASH_GEST_H_ */
