/*
 * st_pitch.c -- see st_pitch.h for what was reused from the Tape Looper, what
 * was deliberately changed, and why the upward range is bounded by the eMMC
 * rather than by the pitch maths.
 */

#include "st_pitch.h"

#include <stddef.h>

/*
 * THE EQUAL-TEMPERED GRID, round(65536 * 2^(k/24)) for k = ST_PITCH_MIN_HALF
 * .. ST_PITCH_MAX_HALF -- half semitones, so index (k - MIN) is the rate for
 * k half-steps.
 *
 * SAME FORMULA AS THE LOOPER'S k_semi_q16, at half the step. Every whole
 * semitone here is therefore bit-identical to the Looper's entry for that
 * semitone: 0 -> 65536 (1.0x), -24 -> 32768 (0.5x), +2 -> 69433, and so on.
 * tests/test_pitch.c re-derives the Looper's whole table out of this one and
 * compares it entry by entry, so the two cannot drift.
 *
 * Generated and checked for monotonicity rather than hand-typed; a table like
 * this is exactly where a transposed digit hides.
 */
static const uint32_t k_pitch_q16[ST_PITCH_MAX_HALF - ST_PITCH_MIN_HALF + 1] = {
	  32768u,   33728u,   34716u,   35734u,   36781u,   37859u,
	  38968u,   40110u,   41285u,   42495u,   43740u,   45022u,
	  46341u,   47699u,   49097u,   50535u,   52016u,   53540u,
	  55109u,   56724u,   58386u,   60097u,   61858u,   63670u,
	  65536u,   67456u,   69433u,   71468u,   73562u,   75717u,
};

void st_pitch_reset(st_pitch_t *p)
{
	p->half     = 0;
	p->pend_dir = 0;
	p->pend_ms  = 0u;
	/* st84: no rate stated outright. The fold count is kept: it is a count
	 * of events the audio thread has already seen, not part of the pitch. */
	p->ovr     &= ~ST_PITCH_OVR_RATE_MASK;
}

/* Apply a step, clamped to the range. Returns true if the value moved. */
static bool step_by(st_pitch_t *p, int halves)
{
	int v = (int)p->half + halves;

	if (v < ST_PITCH_MIN_HALF) {
		v = ST_PITCH_MIN_HALF;
	} else if (v > ST_PITCH_MAX_HALF) {
		v = ST_PITCH_MAX_HALF;
	}
	if (v == (int)p->half) {
		return false;
	}
	p->half = (int16_t)v;
	return true;
}

/* The grid point at or below a rate, as a half-semitone index; MIN - 1 if the
 * rate is below the whole table. `*on` if the rate IS that grid point. */
static int grid_at_or_below(uint32_t rate_q16, bool *on)
{
	int j;

	for (j = ST_PITCH_MAX_HALF; j >= ST_PITCH_MIN_HALF; j--) {
		const uint32_t t = k_pitch_q16[j - ST_PITCH_MIN_HALF];

		if (t <= rate_q16 + ST_PITCH_GRID_TOL) {
			*on = (rate_q16 <= t + ST_PITCH_GRID_TOL);
			return j;
		}
	}
	*on = false;
	return ST_PITCH_MIN_HALF - 1;
}

uint32_t st_pitch_song_q16(const st_pitch_t *p, uint32_t mul_q16)
{
	return (uint32_t)(((uint64_t)st_pitch_ratio_q16(p) * mul_q16) >> 16);
}

/*
 * st84: A STEP, ON THE SONG'S EFFECTIVE RATE. See st_pitch.h, "A SONG ALREADY
 * OFF ITS OWN TEMPO". With no context, or every multiplier at one and no
 * rate stated outright, this is step_by() and nothing else.
 */
static bool step_by_x(st_pitch_t *p, int halves, const st_pitch_ctx_t *cx)
{
	const uint32_t ovr_rate = p->ovr & ST_PITCH_OVR_RATE_MASK;
	const uint32_t seq = p->ovr >> ST_PITCH_OVR_FOLD_SHIFT;
	const uint32_t mul = (cx != NULL && cx->mul_q16 != 0u) ? cx->mul_q16 : ST_PITCH_ONE;
	const uint32_t mul_max = (cx != NULL && cx->mul_max_q16 > mul) ? cx->mul_max_q16 : mul;
	const uint32_t ceil = k_pitch_q16[ST_PITCH_MAX_HALF - ST_PITCH_MIN_HALF];
	uint32_t e, target, rate;
	bool on = false;
	int lo, j;

	if (mul == ST_PITCH_ONE && mul_max == ST_PITCH_ONE && ovr_rate == 0u) {
		return step_by(p, halves);      /* st82, exactly */
	}
	e = st_pitch_song_q16(p, mul);
	lo = grid_at_or_below(e, &on);
	/* Up: the grid points above. Down: the one it is standing on does not
	 * count, the one below an off-grid rate does. */
	j = (halves > 0 || on) ? (lo + halves) : (lo + halves + 1);
	if (j < ST_PITCH_MIN_HALF) {
		j = ST_PITCH_MIN_HALF;
	} else if (j > ST_PITCH_MAX_HALF) {
		j = ST_PITCH_MAX_HALF;
	}
	if (halves > 0) {
		/* THE CEILING IS ON WHAT THE TAPE IS READ AT: this song's rate,
		 * and the faster song's if there are two. */
		while (j > ST_PITCH_MIN_HALF &&
		       (uint64_t)k_pitch_q16[j - ST_PITCH_MIN_HALF] * mul_max >
		       (uint64_t)(ceil + ST_PITCH_GRID_TOL) * mul) {
			j--;
		}
	}
	target = k_pitch_q16[j - ST_PITCH_MIN_HALF];
	if ((halves > 0) ? (target <= e + ST_PITCH_GRID_TOL)
			 : (target + ST_PITCH_GRID_TOL >= e)) {
		return false;                   /* nothing that way to step to */
	}
	if (mul == ST_PITCH_ONE) {
		/* Nothing to divide by: the index is the state again. The
		 * index first, then the override away -- the audio thread
		 * outranks this one, so it sees the old rate or the new one. */
		p->half = (int16_t)j;
		p->ovr  = seq << ST_PITCH_OVR_FOLD_SHIFT;
		return true;
	}
	if (cx != NULL && cx->fold) {
		/* The rate outright, and the fold counted, in one word. */
		p->ovr = (((seq + 1u) & 0xFFu) << ST_PITCH_OVR_FOLD_SHIFT) | target;
		p->half = (int16_t)j;
		return true;
	}
	rate = (uint32_t)((((uint64_t)target << 16) + mul / 2u) / mul);
	if (rate > ST_PITCH_OVR_RATE_MASK) {
		rate = ST_PITCH_OVR_RATE_MASK;
	}
	p->ovr  = (seq << ST_PITCH_OVR_FOLD_SHIFT) | rate;
	p->half = (int16_t)j;
	return true;
}

st_pitch_action_t st_pitch_click(st_pitch_t *p, int dir, uint32_t now_ms)
{
	return st_pitch_click_x(p, dir, now_ms, NULL);
}

st_pitch_action_t st_pitch_tick(st_pitch_t *p, uint32_t now_ms)
{
	return st_pitch_tick_x(p, now_ms, NULL);
}

st_pitch_action_t st_pitch_click_x(st_pitch_t *p, int dir, uint32_t now_ms,
				   const st_pitch_ctx_t *ctx)
{
	if (dir == 0) {
		return ST_PITCH_ACT_NONE;
	}
	dir = (dir > 0) ? 1 : -1;

	/*
	 * A SECOND CLICK THE SAME WAY, INSIDE THE WINDOW, IS ONE GESTURE.
	 *
	 * The pending single is dropped here WITHOUT EVER HAVING BEEN APPLIED
	 * -- that is the whole point of holding it. The step taken is the
	 * DOUBLE's full amount, not an increment on top of a single, so a
	 * double from 0.0 lands on +/-1.0 and never passes through +/-0.5.
	 */
	if (p->pend_dir == dir &&
	    (uint32_t)(now_ms - p->pend_ms) <= ST_PITCH_DOUBLE_MS) {
		p->pend_dir = 0;
		(void)step_by_x(p, dir * ST_PITCH_DOUBLE_HALF, ctx);
		return (dir > 0) ? ST_PITCH_ACT_DOUBLE_UP
				 : ST_PITCH_ACT_DOUBLE_DOWN;
	}

	/*
	 * A click in the OTHER direction cannot be half of a double, so the one
	 * already waiting is settled now rather than being left to expire on
	 * its own. Committing it immediately is what makes up-then-down behave
	 * as two separate single clicks instead of silently losing the first.
	 */
	if (p->pend_dir != 0) {
		const int8_t old = p->pend_dir;

		p->pend_dir = dir;
		p->pend_ms  = now_ms;
		(void)step_by_x(p, (int)old * ST_PITCH_SINGLE_HALF, ctx);
		return (old > 0) ? ST_PITCH_ACT_SINGLE_UP
				 : ST_PITCH_ACT_SINGLE_DOWN;
	}

	/* First click: hold it and see whether a second arrives. */
	p->pend_dir = (int8_t)dir;
	p->pend_ms  = now_ms;
	return ST_PITCH_ACT_NONE;
}

st_pitch_action_t st_pitch_tick_x(st_pitch_t *p, uint32_t now_ms, const st_pitch_ctx_t *ctx)
{
	int dir;

	if (p->pend_dir == 0 ||
	    (uint32_t)(now_ms - p->pend_ms) <= ST_PITCH_DOUBLE_MS) {
		return ST_PITCH_ACT_NONE;
	}

	/* The window closed with no second click: it was a single after all.
	 * THE ONLY PLACE a single is ever applied. */
	dir = p->pend_dir;
	p->pend_dir = 0;
	(void)step_by_x(p, dir * ST_PITCH_SINGLE_HALF, ctx);
	return (dir > 0) ? ST_PITCH_ACT_SINGLE_UP : ST_PITCH_ACT_SINGLE_DOWN;
}

uint32_t st_pitch_ratio_q16(const st_pitch_t *p)
{
	const uint32_t ovr_rate = p->ovr & ST_PITCH_OVR_RATE_MASK;
	int idx = (int)p->half - ST_PITCH_MIN_HALF;

	if (ovr_rate != 0u) {
		return ovr_rate;        /* st84: stated outright */
	}

	/* Defensive: the state is clamped everywhere it is written, but this
	 * indexes a table from a value the caller owns, in firmware with no
	 * MMU. Costs two compares on a once-per-block path. */
	if (idx < 0) {
		idx = 0;
	} else if (idx > ST_PITCH_MAX_HALF - ST_PITCH_MIN_HALF) {
		idx = ST_PITCH_MAX_HALF - ST_PITCH_MIN_HALF;
	}
	return k_pitch_q16[idx];
}

uint32_t st_pitch_ceiling_q16(void)
{
	return k_pitch_q16[ST_PITCH_MAX_HALF - ST_PITCH_MIN_HALF];
}

uint32_t st_pitch_slow_glide(uint32_t cur_q16, bool want_slow, uint32_t frames,
			      uint32_t sample_rate)
{
	const uint32_t target = want_slow ? ST_PITCH_SLOW_Q16 : ST_PITCH_ONE;
	const uint32_t span   = ST_PITCH_ONE - ST_PITCH_SLOW_Q16;
	uint32_t total, step;

	if (cur_q16 == target) {
		return target;
	}

	/* Frames the whole glide takes. Guarded against a degenerate sample
	 * rate or a zero glide time, either of which should mean "arrive now"
	 * rather than divide by nothing. */
	total = (uint32_t)(((uint64_t)ST_PITCH_SLOW_GLIDE_MS * sample_rate) /
			    1000u);
	if (total == 0u) {
		return target;
	}

	step = (uint32_t)(((uint64_t)span * frames) / total);
	if (step == 0u) {
		/* A step shorter than one Q16 count would stall the glide
		 * forever; move by the smallest amount that still makes
		 * progress. */
		step = 1u;
	}

	if (target > cur_q16) {
		cur_q16 += step;
		return (cur_q16 > target) ? target : cur_q16;
	}
	return ((cur_q16 - target) <= step) ? target : (cur_q16 - step);
}
