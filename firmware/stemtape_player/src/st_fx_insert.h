/*
 * st_fx_insert.h — where the one FX rack meets the render loop (st69).
 *
 * PURE: no Zephyr, no allocation. main.c's stem_render_run() and the host
 * wiring gate include this same file, so the gate checks the insertion
 * arithmetic the firmware runs rather than a copy of it.
 *
 * ======================================================================
 * WHY THE RACK IS NOT CALLED INSIDE THE FRAME LOOP ANY MORE
 * ======================================================================
 * st68 called st_fx_process() once per output frame from inside the loop.
 * On this device audio-thread cycles come straight out of the streamer's
 * read throughput, and most of what a cheap effect cost was that call: a
 * nine-register prologue, the stage tests and a ramp update, 48,000 times a
 * second. The rack is now handed a whole run of frames at once, so each
 * stage is one loop with its state in registers.
 *
 * That needs the run's samples in one place, which is what this file is:
 *
 *   in the frame loop    the samples the rack will process are PUT here,
 *                        and the frame's output is held back;
 *   after the loop       the rack runs once over the run, then each frame
 *                        is taken back out (GET) and sent through the same
 *                        master-volume and seam stage it always was.
 *
 * ======================================================================
 * THE TWO SCOPES
 * ======================================================================
 * GLOBAL  The rack processes the finished stem mix. PUT stores the mixer's
 *         int16 pair lifted to Q23; GET brings it back down. The lift and
 *         the return are exact inverses, so a rack that changes nothing
 *         changes nothing.
 *
 * STEM    The rack processes ONE stem before the mix. The loop still runs
 *         the real mixer on the untouched frame -- so the meters and every
 *         other stem see exactly what they always saw -- and PUT stores two
 *         things: the target stem's own samples for the rack, and the mix
 *         with that stem's contribution taken back out. GET adds the
 *         processed stem back in through the mixer's own per-stem
 *         arithmetic and saturates.
 *
 *         THE PROPERTY THIS BUYS: when the rack returns a sample unchanged,
 *         GET returns the mixer's output unchanged, bit for bit, even where
 *         the mix had clipped. The stutter's first pass and every engage
 *         ramp start from that identity.
 *
 * ======================================================================
 * NOTHING HERE KNOWS ABOUT THE TRANSPORT
 * ======================================================================
 * PUT is given samples and GET returns samples. No head, cursor, position
 * or direction is passed in, so the same code serves a stem that is forward,
 * reversed, pitched or looping, and none of it can move one.
 */

#ifndef ST_FX_INSERT_H_
#define ST_FX_INSERT_H_

#include <stdbool.h>
#include <stdint.h>

#include "st_fx.h"
#include "st_stem_mix.h"
#include "st_v11_format.h"

/* The mixer keeps 16-bit samples at 16 bits (its output shift is
 * ST11_PCM_BIT_DEPTH - 16). The STEM-scope arithmetic below subtracts and
 * re-adds one stem's term at the mixer's own scale and relies on that. */
_Static_assert(ST11_PCM_BIT_DEPTH == 16u,
		"st_fx_insert.h re-adds a stem at the mixer's 16-bit scale");

typedef enum {
	ST_FX_INS_OFF = 0,
	ST_FX_INS_STEM,
	ST_FX_INS_GLOBAL,
} st_fx_ins_mode_t;

/*
 * One run's worth of scratch: 4,096 B, static in main.c. `work` is what the
 * rack processes in place, Q23 interleaved L,R. `rest` is STEM scope only:
 * the mix without the target stem, at the mixer's scale (it can exceed int16
 * by one stem's worth, which is why it is not int16).
 */
typedef struct {
	int32_t work[2u * ST_FX_BLOCK_FRAMES];
	int32_t rest[2u * ST_FX_BLOCK_FRAMES];
} st_fx_ins_t;

/* One stem's contribution to the mix: st_stem_mix_frame_prepared_inline()'s
 * own per-stem expression, a divide by the Q8 unity that rounds toward zero.
 * Restated rather than called because the mixer does not expose it; the
 * wiring gate checks the two agree on every sample it renders. */
static inline int32_t st_fx_ins_term(int32_t sample, int32_t gain_q8)
{
	const int32_t p = sample * gain_q8;

	return (p + ((p >> 31) & (ST_STEM_MIX_GAIN_UNITY_Q8 - 1))) >>
	       ST_STEM_MIX_GAIN_UNITY_SHIFT;
}

static inline int16_t st_fx_ins_sat16(int32_t v)
{
	if (v > INT16_MAX) return INT16_MAX;
	if (v < INT16_MIN) return INT16_MIN;
	return (int16_t)v;
}

/* Which insertion this run uses. `n` over a block's worth cannot happen (a
 * run is at most one block); if it ever did, the rack is skipped for that
 * run rather than the scratch overrun. */
static inline st_fx_ins_mode_t st_fx_ins_mode(bool rack_running, bool stem_scope,
					       bool global_scope, uint32_t n)
{
	if (!rack_running || n > ST_FX_BLOCK_FRAMES) {
		return ST_FX_INS_OFF;
	}
	if (stem_scope) {
		return ST_FX_INS_STEM;
	}
	return global_scope ? ST_FX_INS_GLOBAL : ST_FX_INS_OFF;
}

/* ---- PUT: in the frame loop, after the mixer ---------------------------- */

/* STEM scope. `dry_l/r` are the target stem's decoded samples, `gain_q8` its
 * prepared mixer gain, `mix_l/r` what the mixer made of all four stems. */
static inline void st_fx_ins_put_stem(st_fx_ins_t *x, uint32_t k, int32_t dry_l,
				       int32_t dry_r, int32_t gain_q8, int16_t mix_l,
				       int16_t mix_r)
{
	x->work[2u * k]      = dry_l * (1 << ST_FX_STEM_SHIFT);
	x->work[2u * k + 1u] = dry_r * (1 << ST_FX_STEM_SHIFT);
	x->rest[2u * k]      = (int32_t)mix_l - st_fx_ins_term(dry_l, gain_q8);
	x->rest[2u * k + 1u] = (int32_t)mix_r - st_fx_ins_term(dry_r, gain_q8);
}

/* GLOBAL scope. `mix_l/r` are the mixer's output. */
static inline void st_fx_ins_put_global(st_fx_ins_t *x, uint32_t k, int16_t mix_l,
					 int16_t mix_r)
{
	x->work[2u * k]      = (int32_t)mix_l * 256;
	x->work[2u * k + 1u] = (int32_t)mix_r * 256;
}

/* ---- the rack, once per run -------------------------------------------- */
static inline void st_fx_ins_run(st_fx_ins_t *x, st_fx_t *fx, uint32_t n)
{
	st_fx_process_block(fx, x->work, n);
}

/* ---- GET: after the rack, the frame's pre-master stereo pair ------------ */
static inline void st_fx_ins_get_stem(const st_fx_ins_t *x, uint32_t k, int32_t gain_q8,
				       int16_t *out_l, int16_t *out_r)
{
	/* The rack saturates to Q23, so the shift back is inside the stored
	 * sample's own range. */
	const int32_t wet_l = x->work[2u * k] >> ST_FX_STEM_SHIFT;
	const int32_t wet_r = x->work[2u * k + 1u] >> ST_FX_STEM_SHIFT;

	*out_l = st_fx_ins_sat16(x->rest[2u * k] + st_fx_ins_term(wet_l, gain_q8));
	*out_r = st_fx_ins_sat16(x->rest[2u * k + 1u] + st_fx_ins_term(wet_r, gain_q8));
}

static inline void st_fx_ins_get_global(const st_fx_ins_t *x, uint32_t k, int16_t *out_l,
					 int16_t *out_r)
{
	*out_l = st_fx_ins_sat16(x->work[2u * k] >> 8);
	*out_r = st_fx_ins_sat16(x->work[2u * k + 1u] >> 8);
}

#endif /* ST_FX_INSERT_H_ */
