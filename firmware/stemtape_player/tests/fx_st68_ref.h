/*
 * fx_st68_ref.h -- THE st68 FX RACK, FROZEN (commit a4901aa, the
 * hardware-confirmed transport baseline).
 *
 * GENERATED from `git show a4901aa:firmware/stemtape_player/src/st_fx.{h,c}`
 * with comments stripped and every symbol renamed r68_/R68_ so it can be
 * linked beside the current rack. Do not edit by hand, and do not "fix" it:
 * its whole value is that it is what st68 shipped.
 *
 * Used for two things:
 *   - the bit-exact differential that proves a performance-only change left
 *     every output sample alone;
 *   - the BEFORE half of the st69 before/after measurements (level, echo
 *     timing, what "gate" actually did to the audio).
 */
#ifndef FX_ST68_REF_H_
#define FX_ST68_REF_H_

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define R68_FILTER 0u
#define R68_ECHO   1u
#define R68_DIRT   2u
#define R68_GATE   3u
#define R68_COUNT  4u
#define R68_BIT(e) ((uint8_t)(1u << (e)))
static const uint8_t r68_signal_order[R68_COUNT] = { R68_FILTER, R68_DIRT, R68_GATE, R68_ECHO };
#define R68_SHIFT     23
#define R68_FULLSCALE (1 << R68_SHIFT)   
#define R68_ENGAGE_FRAMES 576u
#define R68_WET_SHIFT 15
#define R68_WET_UNITY (1 << R68_WET_SHIFT)   
#define R68_STEM_SHIFT 8
#define R68_ECHO_DIV_NUM 3u
#define R68_ECHO_DIV_DEN 8u
#define R68_ECHO_MIN_BPM 66u
#define R68_ECHO_MAX_FRAMES 16384u
#define R68_ECHO_MASK (R68_ECHO_MAX_FRAMES - 1u)
#define R68_ECHO_FEEDBACK_Q15 14090
#define R68_ECHO_FEEDBACK_MAX_Q15 23593
#define R68_ECHO_TAIL_FRAMES (48000u * 3u)
#define R68_GATE_CYCLES_PER_BEAT 4u
#define R68_GATE_EDGE_FRAMES 32u
typedef struct {
	int32_t x1[2], x2[2], y1[2], y2[2];   
} r68_biquad_t;
typedef struct {
	uint16_t wet[R68_COUNT];       
	uint8_t  active;                 
	r68_biquad_t filter;
	r68_biquad_t dirt_tame;
	int16_t  echo_line[R68_ECHO_MAX_FRAMES];   
	uint32_t gate_prev_rel;
	uint32_t gate_prev_pos;
	uint32_t echo_w;                 
	uint32_t echo_len;               
	int32_t  echo_damp;              
	uint32_t echo_tail;              
	uint32_t gate_cycle;             
	uint32_t frames_per_beat;
	uint32_t downbeat_frame;
} r68_fx_t;

#define R68_FQ 14
#define R68_FILT_B0   200
#define R68_FILT_B1   401
#define R68_FILT_B2   200
#define R68_FILT_A1 (-28205)
#define R68_FILT_A2   12622
__attribute__((unused)) static int32_t r68_biquad(r68_biquad_t *s, int ch, int32_t x,
		       int32_t b0, int32_t b1, int32_t b2, int32_t a1, int32_t a2)
{
	int64_t acc = (int64_t)b0 * x
		    + (int64_t)b1 * s->x1[ch]
		    + (int64_t)b2 * s->x2[ch]
		    - (int64_t)a1 * s->y1[ch]
		    - (int64_t)a2 * s->y2[ch];
	int32_t y = (int32_t)(acc >> R68_FQ);
	s->x2[ch] = s->x1[ch];
	s->x1[ch] = x;
	s->y2[ch] = s->y1[ch];
	s->y1[ch] = y;
	return y;
}
#define R68_DIRT_TBL_N 65
static const uint16_t r68_dirt_tbl[R68_DIRT_TBL_N] = {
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
#define R68_TAME_B0   2540
#define R68_TAME_B1   5081
#define R68_TAME_B2   2540
#define R68_TAME_A1 (-10161)
#define R68_TAME_A2   3939
#define R68_DIRT_TRIM_Q15 27607
__attribute__((unused)) static int32_t r68_shape_dirt(int32_t x_q23)
{
	int32_t sign = 1;
	uint32_t mag, idx, frac;
	int32_t lo, hi, y;
	if (x_q23 < 0) {
		sign = -1;
		x_q23 = -x_q23;
	}
	mag = (uint32_t)x_q23;
	if (mag >= R68_FULLSCALE) {
		mag = R68_FULLSCALE - 1u;
	}
	idx = (mag * 64u) >> R68_SHIFT;
	frac = ((mag * 64u) & (R68_FULLSCALE - 1u));   
	lo = (int32_t)r68_dirt_tbl[idx];
	hi = (int32_t)r68_dirt_tbl[idx + 1u];
	y = lo + (int32_t)(((int64_t)(hi - lo) * (int64_t)frac) >> R68_SHIFT);
	y = (int32_t)(((int64_t)y << R68_SHIFT) >> 15);
	return sign * y;
}
__attribute__((unused)) static int32_t r68_clamp_q23(int32_t v)
{
	if (v > R68_FULLSCALE - 1) return R68_FULLSCALE - 1;
	if (v < -R68_FULLSCALE) return -R68_FULLSCALE;
	return v;
}
__attribute__((unused)) static int32_t r68_mix_wet(int32_t dry, int32_t wet, uint16_t w)
{
	int32_t d;
	if (w == R68_WET_UNITY) {
		return wet;
	}
	if (w == 0u) {
		return dry;
	}
	d = R68_WET_UNITY - (int32_t)w;
	return (int32_t)(((int64_t)dry * d + (int64_t)wet * (int32_t)w)
			  >> R68_WET_SHIFT);
}
__attribute__((unused)) static void r68_reset(r68_fx_t *fx)
{
	memset(fx, 0, sizeof(*fx));
}
__attribute__((unused)) static void r68_prepare(r68_fx_t *fx, uint32_t frames_per_beat,
		    uint32_t downbeat_frame, uint8_t active_mask)
{
	fx->frames_per_beat = frames_per_beat;
	fx->downbeat_frame = downbeat_frame;
	if (frames_per_beat != 0u) {
		uint32_t d = (frames_per_beat * R68_ECHO_DIV_NUM) / R68_ECHO_DIV_DEN;
		if (d < 1u) d = 1u;
		if (d > R68_ECHO_MAX_FRAMES) d = R68_ECHO_MAX_FRAMES;
		fx->echo_len = d;
		fx->gate_cycle = frames_per_beat / R68_GATE_CYCLES_PER_BEAT;
	} else {
		fx->echo_len = 0u;
		fx->gate_cycle = 0u;
	}
	if ((fx->active & R68_BIT(R68_ECHO)) != 0u &&
	    (active_mask & R68_BIT(R68_ECHO)) == 0u) {
		fx->echo_tail = R68_ECHO_TAIL_FRAMES;
	}
	fx->active = active_mask;
}
__attribute__((unused)) static bool r68_running(const r68_fx_t *fx)
{
	uint8_t e;
	if (fx->active != 0u || fx->echo_tail != 0u) {
		return true;
	}
	for (e = 0; e < R68_COUNT; e++) {
		if (fx->wet[e] != 0u) {
			return true;
		}
	}
	return false;
}
__attribute__((unused)) static uint16_t r68_wet_step(r68_fx_t *fx, uint8_t e)
{
	const uint16_t target = ((fx->active & R68_BIT(e)) != 0u)
				? R68_WET_UNITY : 0u;
	const uint16_t step = R68_WET_UNITY / R68_ENGAGE_FRAMES;   
	uint16_t w = fx->wet[e];
	if (w < target) {
		w = (uint16_t)((w + step > target) ? target : w + step);
	} else if (w > target) {
		w = (w < step) ? 0u : (uint16_t)(w - step);
	}
	fx->wet[e] = w;
	return w;
}
__attribute__((unused)) static void r68_process(r68_fx_t *fx, int32_t *l, int32_t *r, uint32_t song_frame)
{
	int32_t dl = *l, dr = *r;
	uint16_t w;
	int i;
	for (i = 0; i < (int)R68_COUNT; i++) {
		const uint8_t e = r68_signal_order[i];
		const bool engaged = (fx->active & R68_BIT(e)) != 0u;
		if (!engaged && fx->wet[e] == 0u &&
		    !(e == R68_ECHO && fx->echo_tail != 0u)) {
			continue;
		}
		w = r68_wet_step(fx, e);
		switch (e) {
		case R68_FILTER: {
			int32_t fl, fr;
			if (w == 0u) {
				memset(&fx->filter, 0, sizeof(fx->filter));
				break;
			}
			fl = r68_biquad(&fx->filter, 0, dl,
				     R68_FILT_B0, R68_FILT_B1, R68_FILT_B2, R68_FILT_A1, R68_FILT_A2);
			fr = r68_biquad(&fx->filter, 1, dr,
				     R68_FILT_B0, R68_FILT_B1, R68_FILT_B2, R68_FILT_A1, R68_FILT_A2);
			dl = r68_mix_wet(dl, r68_clamp_q23(fl), w);
			dr = r68_mix_wet(dr, r68_clamp_q23(fr), w);
			break;
		}
		case R68_DIRT: {
			int32_t sl, sr;
			if (w == 0u) {
				memset(&fx->dirt_tame, 0, sizeof(fx->dirt_tame));
				break;
			}
			sl = r68_shape_dirt(dl);
			sr = r68_shape_dirt(dr);
			sl = r68_biquad(&fx->dirt_tame, 0, sl,
				     R68_TAME_B0, R68_TAME_B1, R68_TAME_B2, R68_TAME_A1, R68_TAME_A2);
			sr = r68_biquad(&fx->dirt_tame, 1, sr,
				     R68_TAME_B0, R68_TAME_B1, R68_TAME_B2, R68_TAME_A1, R68_TAME_A2);
			sl = (int32_t)(((int64_t)sl * R68_DIRT_TRIM_Q15) >> 15);
			sr = (int32_t)(((int64_t)sr * R68_DIRT_TRIM_Q15) >> 15);
			dl = r68_mix_wet(dl, r68_clamp_q23(sl), w);
			dr = r68_mix_wet(dr, r68_clamp_q23(sr), w);
			break;
		}
		case R68_GATE: {
			uint32_t pos, half, g;
			int32_t gl, gr;
			if (w == 0u || fx->gate_cycle == 0u) break;
			if (song_frame < fx->downbeat_frame) break;
			{
				uint32_t rel = song_frame - fx->downbeat_frame;
				if (rel >= fx->gate_prev_rel &&
				    rel - fx->gate_prev_rel < fx->gate_cycle) {
					pos = fx->gate_prev_pos +
					      (rel - fx->gate_prev_rel);
					if (pos >= fx->gate_cycle) {
						pos -= fx->gate_cycle;
					}
				} else {
					pos = rel % fx->gate_cycle;
				}
				fx->gate_prev_rel = rel;
				fx->gate_prev_pos = pos;
			}
			half = fx->gate_cycle / 2u;
			if (pos < half) {
				g = (pos < R68_GATE_EDGE_FRAMES)
				    ? (pos * R68_WET_UNITY) / R68_GATE_EDGE_FRAMES
				    : R68_WET_UNITY;
			} else {
				uint32_t into = pos - half;
				g = (into < R68_GATE_EDGE_FRAMES)
				    ? R68_WET_UNITY -
				      (into * R68_WET_UNITY) / R68_GATE_EDGE_FRAMES
				    : 0u;
			}
			gl = (int32_t)(((int64_t)dl * (int32_t)g) >> R68_WET_SHIFT);
			gr = (int32_t)(((int64_t)dr * (int32_t)g) >> R68_WET_SHIFT);
			dl = r68_mix_wet(dl, gl, w);
			dr = r68_mix_wet(dr, gr, w);
			break;
		}
		case R68_ECHO: {
			int32_t in_mono, rd, fb;
			uint32_t ri;
			if (fx->echo_len == 0u) break;
			if (w == 0u && fx->echo_tail == 0u) break;
			if (w == 0u) fx->echo_tail--;
			ri = (fx->echo_w + R68_ECHO_MAX_FRAMES - fx->echo_len)
			     & R68_ECHO_MASK;
			rd = (int32_t)fx->echo_line[ri] << 8;   
			fx->echo_damp += (int32_t)((((int64_t)(rd - fx->echo_damp)) * 20964) >> 15);
			rd = fx->echo_damp;
			in_mono = (dl >> 1) + (dr >> 1);
			fb = (int32_t)(((int64_t)rd * R68_ECHO_FEEDBACK_Q15) >> 15);
			fx->echo_line[fx->echo_w] =
				(int16_t)(r68_clamp_q23(in_mono + fb) >> 8);
			fx->echo_w = (fx->echo_w + 1u) & R68_ECHO_MASK;
			dl = r68_mix_wet(dl, r68_clamp_q23(rd), w);
			dr = r68_mix_wet(dr, r68_clamp_q23(rd), w);
			break;
		}
		default:
			break;
		}
	}
	*l = r68_clamp_q23(dl);
	*r = r68_clamp_q23(dr);
}

#endif /* FX_ST68_REF_H_ */
