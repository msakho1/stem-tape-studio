/*
 * st_fx.c — see st_fx.h.
 */

#include "st_fx.h"

#include <string.h>

/* ---------------------------------------------------------------------- *
 * FILTER — lowpass 1800 Hz, Q 0.9, at the committed default macro 0.50.
 *
 * RBJ lowpass, normalised by a0, in Q14. The accumulator is int64 because
 * a1 * y reaches ~9.2e11 in Q23 * Q14, which int32 cannot hold; on Cortex-M4
 * that is a single SMLAL per term, so the width costs nothing.
 *
 *   w0    = 2*pi*1800/48000 = 0.235619
 *   alpha = sin(w0)/(2*0.9)  = 0.129694
 *   b0=b2 = 0.012229  b1 = 0.024458  a1 = -1.721500  a2 = 0.770396
 * ---------------------------------------------------------------------- */
#define FQ 14
#define FILT_B0   200
#define FILT_B1   401
#define FILT_B2   200
#define FILT_A1 (-28205)
#define FILT_A2   12622

/*
 * -O2 FOR THE WHOLE PER-SAMPLE RACK.
 *
 * st_fx_process() and the four helpers below run ONCE PER OUTPUT FRAME at
 * 48 kHz whenever any effect is engaged -- a biquad per channel, the delay
 * line read/write, the distortion table lookup and the gate envelope -- on
 * the thread with a hard 5.333 ms deadline. This file carried no
 * optimization attribute at all, so every one of them was built for size,
 * exactly as st_planar.c was before st45 and stem_audio_block() was before
 * st46.
 *
 * On this device audio-thread CPU is not spare capacity: it comes straight
 * out of the streamer's read throughput. Hardware reported it unambiguously
 * -- with normal playback finally clean, engaging ANY effect brought back
 * the crackle AND made the song slow down, which is the starvation
 * signature (st_stream_advance_frames() freezes the playhead rather than
 * skipping frames, so a large deficit drags the transport).
 *
 * Pure fixed-point computation with no timing or aliasing dependency: -O2
 * can only change how fast it runs, not what it produces. The FX DSP
 * reference gate compares this path's output against the committed
 * reference and is the proof.
 */
__attribute__((optimize("O2")))
static int32_t biquad(st_fx_biquad_t *s, int ch, int32_t x,
		       int32_t b0, int32_t b1, int32_t b2, int32_t a1, int32_t a2)
{
	int64_t acc = (int64_t)b0 * x
		    + (int64_t)b1 * s->x1[ch]
		    + (int64_t)b2 * s->x2[ch]
		    - (int64_t)a1 * s->y1[ch]
		    - (int64_t)a2 * s->y2[ch];
	int32_t y = (int32_t)(acc >> FQ);

	s->x2[ch] = s->x1[ch];
	s->x1[ch] = x;
	s->y2[ch] = s->y1[ch];
	s->y1[ch] = y;
	return y;
}

/* ---------------------------------------------------------------------- *
 * DISTORTION — tanh(15x)/tanh(15) at the committed default macro 0.35,
 * then a taming lowpass at 8 kHz and a 0.8425 trim.
 *
 * The reference builds a 1024-point WaveShaper curve and lets the browser
 * interpolate. Here the curve is a 65-entry quarter table over x in [0,1]
 * with linear interpolation, exploiting tanh's oddness for the negative half.
 * It lives in FLASH, not RAM: the RAM budget counts no table.
 *
 * tanh(15) = 0.99999999999981, so the /tanh(15) normalisation is unity to
 * well beyond int32 precision and is folded away.
 * ---------------------------------------------------------------------- */
#define DIRT_TBL_N 65
/* tanh(15 * i/64) / tanh(15), Q15, i = 0..64. GENERATED, not hand-written:
 * see tests/test_fx_dsp.c, which regenerates it from the same expression and
 * fails if a single entry drifts. */
static const uint16_t dirt_tbl[DIRT_TBL_N] = {
	    0,  7542, 14325, 19868, 24053, 27029, 29054, 30393,
	31261, 31817, 32169, 32391, 32531, 32619, 32675, 32709,
	32731, 32744, 32753, 32758, 32761, 32764, 32765, 32766,
	32766, 32766, 32767, 32767, 32767, 32767, 32767, 32767,
	32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767,
	32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767,
	32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767,
	32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767,
	32767,
};

/* 8 kHz lowpass, Q 0.707, Q14 — the "tame" stage after the shaper. */
#define TAME_B0   2540
#define TAME_B1   5081
#define TAME_B2   2540
#define TAME_A1 (-10161)
#define TAME_A2   3939

/* 0.8425 in Q15. */
#define DIRT_TRIM_Q15 27607

/*
 * st69: the SAME curve in 32-bit arithmetic. Every step below is an identity
 * of the st68 expression it replaces, not an approximation:
 *
 *   idx  = (mag * 64) >> 23            ==  mag >> 17
 *   frac = (mag * 64) & (2^23 - 1)     ==  (mag & 0x1FFFF) << 6
 *   ((hi - lo) * frac) >> 23           ==  ((hi - lo) * (mag & 0x1FFFF)) >> 17
 *   (y << 23) >> 15                    ==  y << 8
 *
 * (hi - lo) is at most 7542 and the masked magnitude is 17 bits, so the
 * product fits 30 bits. What that removes from the 48 kHz path is two 64-bit
 * multiplies and two 64-bit shifts per channel. tests/test_fx_dsp.c compares
 * this against the st68 expression over the whole input range.
 */
__attribute__((optimize("O2")))
int32_t st_fx_shape_dirt(int32_t x_q23)
{
	const bool neg = x_q23 < 0;
	uint32_t mag = (uint32_t)(neg ? -x_q23 : x_q23);
	uint32_t idx;
	int32_t lo, y;

	if (mag >= ST_FX_FULLSCALE) {
		mag = ST_FX_FULLSCALE - 1u;
	}
	idx = mag >> 17;
	lo = (int32_t)dirt_tbl[idx];
	y = lo + (((int32_t)dirt_tbl[idx + 1u] - lo) * (int32_t)(mag & 0x1FFFFu) >> 17);
	y <<= 8;
	return neg ? -y : y;
}

/* ---------------------------------------------------------------------- *
 * helpers
 * ---------------------------------------------------------------------- */
__attribute__((optimize("O2")))
static int32_t clamp_q23(int32_t v)
{
	if (v > ST_FX_FULLSCALE - 1) return ST_FX_FULLSCALE - 1;
	if (v < -ST_FX_FULLSCALE) return -ST_FX_FULLSCALE;
	return v;
}

/* Correlated complementary mix: dry = 1 - wet. NOT equal power -- both legs
 * carry the same source, which is exactly the case where equal-power is
 * wrong (banks.ts:867-871). */
__attribute__((optimize("O2")))
static int32_t mix_wet(int32_t dry, int32_t wet, uint16_t w)
{
	int32_t d;

	/* THE ENDPOINTS ARE EXACT, so take them without the arithmetic.
	 *
	 * At w == ST_FX_WET_UNITY the dry coefficient is 0 and the expression
	 * below reduces to (wet << 15) >> 15 == wet; at w == 0 it reduces to
	 * dry. These are identities, not approximations -- the shortcut cannot
	 * change a single output sample.
	 *
	 * It is worth taking because full wet is the STEADY STATE, not a
	 * corner: ST_FX_ENGAGE_FRAMES is 576 frames, so an effect reaches
	 * w == UNITY 12 ms after it is pressed and stays there for as long as
	 * it is held. Every frame after those 12 ms was paying two 64-bit
	 * multiplies, a 64-bit add and a 64-bit shift, per channel, per
	 * engaged effect, to compute a value it already had. At 48 kHz with
	 * one effect held that is 192,000 multiplies a second spent on an
	 * identity -- and on this device audio-thread cycles come straight out
	 * of the streamer's read throughput, which is the margin that decides
	 * whether the transport crackles. */
	if (w == ST_FX_WET_UNITY) {
		return wet;
	}
	if (w == 0u) {
		return dry;
	}
	d = ST_FX_WET_UNITY - (int32_t)w;

	return (int32_t)(((int64_t)dry * d + (int64_t)wet * (int32_t)w)
			  >> ST_FX_WET_SHIFT);
}

void st_fx_reset(st_fx_t *fx)
{
	memset(fx, 0, sizeof(*fx));
}

void st_fx_prepare(st_fx_t *fx, uint32_t frames_per_beat,
		    uint32_t downbeat_frame, uint8_t active_mask)
{
	fx->frames_per_beat = frames_per_beat;
	fx->downbeat_frame = downbeat_frame;

	if (frames_per_beat != 0u) {
		uint32_t d = (frames_per_beat * ST_FX_ECHO_DIV_NUM) / ST_FX_ECHO_DIV_DEN;

		if (d < 1u) d = 1u;
		if (d > ST_FX_ECHO_MAX_FRAMES) d = ST_FX_ECHO_MAX_FRAMES;
		fx->echo_len = d;
		fx->gate_cycle = frames_per_beat / ST_FX_GATE_CYCLES_PER_BEAT;
	} else {
		/* No trustworthy tempo: the two tempo-locked effects fail
		 * closed rather than inventing a grid. */
		fx->echo_len = 0u;
		fx->gate_cycle = 0u;
	}

	/* A newly released echo keeps circulating for a bounded tail. */
	if ((fx->active & ST_FX_BIT(ST_FX_ECHO)) != 0u &&
	    (active_mask & ST_FX_BIT(ST_FX_ECHO)) == 0u) {
		fx->echo_tail = ST_FX_ECHO_TAIL_FRAMES;
	}
	fx->active = active_mask;
}

bool st_fx_running(const st_fx_t *fx)
{
	uint8_t e;

	if (fx->active != 0u || fx->echo_tail != 0u) {
		return true;
	}
	for (e = 0; e < ST_FX_COUNT; e++) {
		if (fx->wet[e] != 0u) {
			return true;
		}
	}
	return false;
}

/*
 * ONE EFFECT'S ENGAGE RAMP, one frame. Identical arithmetic to st68; what
 * changed is that the steady state no longer pays for it. An effect sits at
 * its target for all but the 12 ms after a press or a release, so the common
 * case is one compare.
 */
#define WET_STEP ((uint16_t)(ST_FX_WET_UNITY / ST_FX_ENGAGE_FRAMES))   /* 56 */

__attribute__((optimize("O2"), always_inline))
static inline uint16_t wet_step(st_fx_t *fx, uint8_t e, bool engaged)
{
	const uint16_t target = engaged ? ST_FX_WET_UNITY : 0u;
	uint16_t w = fx->wet[e];

	if (w == target) {
		return w;
	}
	if (w < target) {
		w = (uint16_t)((w + WET_STEP > target) ? target : w + WET_STEP);
	} else {
		w = (w < WET_STEP) ? 0u : (uint16_t)(w - WET_STEP);
	}
	fx->wet[e] = w;
	return w;
}

/* The four stages, each inlined into st_fx_process() below. They are written
 * as separate functions so each reads as one effect; `always_inline` is what
 * keeps that from costing a call per stage per frame. */

__attribute__((optimize("O2"), always_inline))
static inline void stage_filter(st_fx_t *fx, bool engaged, int32_t *dl, int32_t *dr)
{
	const uint16_t w = wet_step(fx, ST_FX_FILTER, engaged);
	int32_t fl, fr;

	/* STATE MUST NOT SURVIVE A DISENGAGE.
	 *
	 * The biquad only ran while wet, so its x1/x2/y1/y2 were frozen at
	 * whatever passed through the last time the filter was held -- an
	 * arbitrary earlier moment in an unrelated part of the song.
	 * Re-engaging restarted a RECURSIVE filter from that stale history,
	 * which is a click on every press. Cleared at full disengage, the only
	 * moment the state is provably unobservable. */
	if (w == 0u) {
		memset(&fx->filter, 0, sizeof(fx->filter));
		return;
	}
	fl = biquad(&fx->filter, 0, *dl, FILT_B0, FILT_B1, FILT_B2, FILT_A1, FILT_A2);
	fr = biquad(&fx->filter, 1, *dr, FILT_B0, FILT_B1, FILT_B2, FILT_A1, FILT_A2);
	*dl = mix_wet(*dl, clamp_q23(fl), w);
	*dr = mix_wet(*dr, clamp_q23(fr), w);
}

__attribute__((optimize("O2"), always_inline))
static inline void stage_dirt(st_fx_t *fx, bool engaged, int32_t *dl, int32_t *dr)
{
	const uint16_t w = wet_step(fx, ST_FX_DIRT, engaged);
	int32_t sl, sr;

	/* Same stale-state reset as the filter: the taming lowpass is a
	 * biquad with the same problem. */
	if (w == 0u) {
		memset(&fx->dirt_tame, 0, sizeof(fx->dirt_tame));
		return;
	}
	sl = st_fx_shape_dirt(*dl);
	sr = st_fx_shape_dirt(*dr);
	sl = biquad(&fx->dirt_tame, 0, sl, TAME_B0, TAME_B1, TAME_B2, TAME_A1, TAME_A2);
	sr = biquad(&fx->dirt_tame, 1, sr, TAME_B0, TAME_B1, TAME_B2, TAME_A1, TAME_A2);
	/* Loudness compensation: hard drive must not simply be louder
	 * (banks.ts:228). */
	sl = (int32_t)(((int64_t)sl * DIRT_TRIM_Q15) >> 15);
	sr = (int32_t)(((int64_t)sr * DIRT_TRIM_Q15) >> 15);
	*dl = mix_wet(*dl, clamp_q23(sl), w);
	*dr = mix_wet(*dr, clamp_q23(sr), w);
}

__attribute__((optimize("O2"), always_inline))
static inline void stage_gate(st_fx_t *fx, bool engaged, uint32_t song_frame,
			       int32_t *dl, int32_t *dr)
{
	const uint16_t w = wet_step(fx, ST_FX_GATE, engaged);
	uint32_t pos, half, g, rel;
	int32_t gl, gr;

	if (w == 0u || fx->gate_cycle == 0u) {
		return;
	}
	/* PHASE FROM THE PLAYBACK FRAME, never a free-running counter: a loop
	 * wrap moves song_frame and the gate follows it exactly, with nothing
	 * to resync. */
	if (song_frame < fx->downbeat_frame) {
		return;
	}
	/* The modulo is a hardware DIVIDE. gate_cycle does not change inside
	 * a block and song_frame almost always advances by one, so the phase
	 * is carried and the divide is the fallback for a seek, a loop wrap
	 * or a varispeed step. */
	rel = song_frame - fx->downbeat_frame;
	if (rel >= fx->gate_prev_rel && rel - fx->gate_prev_rel < fx->gate_cycle) {
		pos = fx->gate_prev_pos + (rel - fx->gate_prev_rel);
		if (pos >= fx->gate_cycle) {
			pos -= fx->gate_cycle;
		}
	} else {
		pos = rel % fx->gate_cycle;
	}
	fx->gate_prev_rel = rel;
	fx->gate_prev_pos = pos;
	half = fx->gate_cycle / 2u;

	if (pos < half) {
		/* open, with a short ramp in */
		g = (pos < ST_FX_GATE_EDGE_FRAMES)
		    ? (pos * ST_FX_WET_UNITY) / ST_FX_GATE_EDGE_FRAMES
		    : ST_FX_WET_UNITY;
	} else {
		const uint32_t into = pos - half;

		g = (into < ST_FX_GATE_EDGE_FRAMES)
		    ? ST_FX_WET_UNITY - (into * ST_FX_WET_UNITY) / ST_FX_GATE_EDGE_FRAMES
		    : 0u;
	}
	gl = (int32_t)(((int64_t)*dl * (int32_t)g) >> ST_FX_WET_SHIFT);
	gr = (int32_t)(((int64_t)*dr * (int32_t)g) >> ST_FX_WET_SHIFT);
	*dl = mix_wet(*dl, gl, w);
	*dr = mix_wet(*dr, gr, w);
}

__attribute__((optimize("O2"), always_inline))
static inline void stage_echo(st_fx_t *fx, bool engaged, int32_t *dl, int32_t *dr)
{
	const uint16_t w = wet_step(fx, ST_FX_ECHO, engaged);
	int32_t in_mono, rd, fb;
	uint32_t ri;

	if (fx->echo_len == 0u) {
		return;
	}
	if (w == 0u) {
		if (fx->echo_tail == 0u) {
			return;
		}
		fx->echo_tail--;
	}

	/* read the tap */
	ri = (fx->echo_w + ST_FX_ECHO_MAX_FRAMES - fx->echo_len) & ST_FX_ECHO_MASK;
	rd = (int32_t)fx->echo_line[ri] << 8;   /* Q15 -> Q23 */

	/* one-pole damping lowpass at 7.8 kHz (banks.ts:435, pitched=false).
	 * alpha = 1 - exp(-2*pi*7800/48000) = 0.63977 -> 20964 in Q15. */
	fx->echo_damp += (int32_t)((((int64_t)(rd - fx->echo_damp)) * 20964) >> 15);
	rd = fx->echo_damp;

	/* write input + damped feedback */
	in_mono = (*dl >> 1) + (*dr >> 1);
	fb = (int32_t)(((int64_t)rd * ST_FX_ECHO_FEEDBACK_Q15) >> 15);
	fx->echo_line[fx->echo_w] = (int16_t)(clamp_q23(in_mono + fb) >> 8);
	fx->echo_w = (fx->echo_w + 1u) & ST_FX_ECHO_MASK;

	/* THE WET LEG IS THE REPEATS ONLY (banks.ts:436-440): engaging the
	 * echo replaces the source with its repeats. */
	*dl = mix_wet(*dl, clamp_q23(rd), w);
	*dr = mix_wet(*dr, clamp_q23(rd), w);
}

/*
 * ONE FRAME. st69: straight-line, in signal order, no dispatch.
 *
 * WHAT st68 DID PER FRAME, and why it was the wrong shape for 48 kHz. It
 * looped over the four effects through st_fx_signal_order[], and for each one
 * re-derived whether it was idle, called wet_step(), and entered a switch --
 * so one held effect paid four effects' worth of loop, table load, branch and
 * dispatch, 48,000 times a second, on the thread whose cycles come straight
 * out of the streamer's read throughput.
 *
 * Now each stage is one test of two bytes the struct already holds, in the
 * order the signal flows: Filter -> Distortion -> Gate -> Echo. A stage that
 * is neither engaged nor still ramping costs that one test and nothing else.
 *
 * THE OUTPUT IS UNCHANGED, sample for sample -- same stage order, same
 * arithmetic, same ramps, same state resets. tests/test_fx_dsp.c holds a
 * frozen copy of the st68 function and compares the two over engage, hold,
 * release and re-engage of every combination of effects.
 */
__attribute__((optimize("O2")))
void st_fx_process(st_fx_t *fx, int32_t *l, int32_t *r, uint32_t song_frame)
{
	const uint8_t active = fx->active;
	int32_t dl = *l, dr = *r;

	if ((active & ST_FX_BIT(ST_FX_FILTER)) != 0u || fx->wet[ST_FX_FILTER] != 0u) {
		stage_filter(fx, (active & ST_FX_BIT(ST_FX_FILTER)) != 0u, &dl, &dr);
	}
	if ((active & ST_FX_BIT(ST_FX_DIRT)) != 0u || fx->wet[ST_FX_DIRT] != 0u) {
		stage_dirt(fx, (active & ST_FX_BIT(ST_FX_DIRT)) != 0u, &dl, &dr);
	}
	if ((active & ST_FX_BIT(ST_FX_GATE)) != 0u || fx->wet[ST_FX_GATE] != 0u) {
		stage_gate(fx, (active & ST_FX_BIT(ST_FX_GATE)) != 0u, song_frame, &dl, &dr);
	}
	if ((active & ST_FX_BIT(ST_FX_ECHO)) != 0u || fx->wet[ST_FX_ECHO] != 0u ||
	    fx->echo_tail != 0u) {
		stage_echo(fx, (active & ST_FX_BIT(ST_FX_ECHO)) != 0u, &dl, &dr);
	}

	*l = clamp_q23(dl);
	*r = clamp_q23(dr);
}
