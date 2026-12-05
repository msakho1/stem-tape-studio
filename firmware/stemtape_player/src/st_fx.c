/*
 * st_fx.c — see st_fx.h.
 *
 * HOW THIS FILE IS SHAPED, AND WHY (st69).
 *
 * Every stage is a LOOP OVER A RUN OF FRAMES with its state in locals, not a
 * function entered once per frame. On this device audio-thread cycles come
 * straight out of the streamer's read throughput, and the st68 rack spent
 * most of what a cheap effect cost on getting in and out of itself: a call
 * through a nine-register prologue, four stage tests and a ramp update, per
 * frame, 48,000 times a second. docs/stem-tape-fx.md has the measurement.
 *
 * All arithmetic is fixed point. A multiply is written so the compiler can
 * use one SMULL/SMLAL; there is no divide in any per-frame path (the two that
 * exist are in st_fx_prepare(), once per block, and only while a parameter or
 * the tempo is moving).
 */

#include "st_fx.h"

#include <string.h>

#define FX_HOT __attribute__((optimize("O2")))
#define FX_INL static inline __attribute__((always_inline))

/* ---------------------------------------------------------------------- *
 * helpers
 * ---------------------------------------------------------------------- */

/* (a * b) >> 32: one SMMUL. */
FX_INL int32_t mul_hi(int32_t a, int32_t b)
{
	return (int32_t)(((int64_t)a * b) >> 32);
}

/*
 * a * c for a Q23 sample (|a| < 2^25, so differences of two samples fit) and
 * a coefficient c in Q26: (a * 64) * c >> 32. One shift and one SMMUL, where
 * the obvious `(int64_t)a * c_q31 >> 31` is a SMULL and a two-instruction
 * 64-bit shift. The result is exact to 1/64 of a Q23 count.
 */
FX_INL int32_t mul_q26(int32_t a, int32_t c_q26)
{
	return mul_hi(a * 64, c_q26);
}

/*
 * Saturation. On the target this is the core's own SSAT instruction; the
 * portable form is what the host gates run and it is the same function --
 * clamp to [-2^(bits-1), 2^(bits-1) - 1].
 */
#if defined(__GNUC__) && defined(__arm__) && defined(__ARM_FEATURE_SAT)
#define FX_SSAT(v, bits) __builtin_arm_ssat((v), (bits))
#else
FX_INL int32_t fx_ssat_c(int32_t v, int bits)
{
	const int32_t hi = (int32_t)((1u << (bits - 1)) - 1u);

	if (v > hi) return hi;
	if (v < -hi - 1) return -hi - 1;
	return v;
}
#define FX_SSAT(v, bits) fx_ssat_c((v), (bits))
#endif

FX_INL int32_t clamp_q23(int32_t v)
{
	return FX_SSAT(v, 24);
}

FX_INL int16_t sat16(int32_t v)
{
	return (int16_t)FX_SSAT(v, 16);
}

/* One frame of an engage ramp: 576 frames end to end, the same 56-per-frame
 * step the rack has always used. */
#define WET_STEP ((int32_t)(ST_FX_WET_UNITY / ST_FX_ENGAGE_FRAMES))   /* 56 */

FX_INL int32_t wet_toward(int32_t w, int32_t target)
{
	if (w < target) {
		w += WET_STEP;
		return (w > target) ? target : w;
	}
	w -= WET_STEP;
	return (w < target) ? target : w;
}

/* Correlated complementary mix: dry = 1 - wet. NOT equal power -- both legs
 * carry the same source (banks.ts:867-871). */
FX_INL int32_t mix_wet(int32_t dry, int32_t wet, int32_t w)
{
	return dry + (int32_t)(((int64_t)(wet - dry) * w) >> ST_FX_WET_SHIFT);
}

/* ---------------------------------------------------------------------- *
 * FILTER — a swept lowpass.
 *
 * A trapezoidal ("TPT") state-variable lowpass:
 *
 *      g  = tan(pi * fc / fs)          k = 1 / Q
 *      a1 = 1 / (1 + g (g + k))        a2 = g a1        a3 = g a2
 *      v3 = x - ic2
 *      v1 = a1 ic1 + a2 v3
 *      v2 = ic2 + a2 ic1 + a3 v3       <- the lowpass output
 *      ic1 = 2 v1 - ic1                ic2 = 2 v2 - ic2
 *
 * WHY NOT st68's BIQUAD. Its coefficients were Q14 constants for one cutoff.
 * A sweep needs the whole range, and at 180 Hz a direct-form biquad's b0 is
 * 0.00014 -- 2.2 in Q14, which rounds to 2: an 11 % gain error before the
 * feedback coefficients add their own. This form has no small differences of
 * large coefficients, stays stable while its coefficients are moving, and
 * costs four multiplies a channel.
 *
 * The integrators run 5 bits above the sample domain (Q28). At the bottom of
 * the sweep a3 is 0.00014, and without that headroom a quiet signal times a3
 * is a handful of counts.
 *
 * Q 1.25: a 2 dB lift at the cutoff. Enough to hear the sweep move, not
 * enough to change the level of what passes.
 * ---------------------------------------------------------------------- */

/* g = tan(pi * fc / 48000) in Q28, fc = 18000 * 100^(-m/20), m = 0..20.
 * GENERATED; tests/test_fx_gate.c recomputes every entry and fails on drift. */
static const int32_t filter_g_q28[ST_FX_MACRO_MAX + 1u] = {
	648060518, 364325336, 246749325, 179906427,
	136021552, 104903583, 81839670, 64287211,
	50711842, 40107154, 31771430, 25193664,
	19990421, 15868144, 12599103, 10005113,
	7945986, 6311041, 5012697, 3981556,
	3162577,
};

/* k = 1/Q = 0.8, Q28. */
#define FILTER_K_Q28 214748365

int32_t st_fx_filter_g_q28(uint8_t macro)
{
	return filter_g_q28[(macro > ST_FX_MACRO_MAX) ? ST_FX_MACRO_MAX : macro];
}

/* Coefficients for a glide position (parameter << 8). One 64-bit divide; it
 * runs once per block, and only while the cutoff is moving. */
static void filter_coefs(int32_t pos, int32_t a[3])
{
	const uint32_t i = (uint32_t)pos >> 8;
	const int32_t fr = pos & 0xFF;
	int32_t g = filter_g_q28[(i > ST_FX_MACRO_MAX) ? ST_FX_MACRO_MAX : i];
	uint32_t d, a1, a2;

	if (i < ST_FX_MACRO_MAX) {
		g += (int32_t)(((int64_t)(filter_g_q28[i + 1u] - g) * fr) >> 8);
	}
	/* D = 1 + g (g + k), Q26. At the top of the sweep g is 2.41 and D 8.8. */
	d = (1u << 26) + (uint32_t)(((uint64_t)(uint32_t)g *
				      ((uint64_t)(uint32_t)g + FILTER_K_Q28)) >> 30);
	a1 = (uint32_t)(((uint64_t)1 << 57) / d);                    /* Q31 */
	a2 = (uint32_t)(((uint64_t)a1 * (uint32_t)g) >> 28);         /* Q31 */
	a[0] = (int32_t)a1;
	a[1] = (int32_t)a2;
	a[2] = (int32_t)(((uint64_t)a2 * (uint32_t)g) >> 28);        /* Q31 */
}

/*
 * The loop, written once and compiled twice. `steady` is a compile-time
 * constant at both call sites: true is the state an engaged filter is in for
 * all but the 12 ms after a press and the tenth of a second after a parameter
 * step -- fully wet, coefficients not moving -- and in that copy the ramp,
 * the glide and the dry mix do not exist, so the compiler is left with eight
 * multiplies and nothing to spill.
 */
FX_INL void filter_run(st_fx_t *fx, int32_t *io, uint32_t n, const bool steady)
{
	const int32_t target = ((fx->active & ST_FX_BIT(ST_FX_FILTER)) != 0u)
			       ? ST_FX_WET_UNITY : 0;
	const int32_t da1 = fx->f_da[0], da2 = fx->f_da[1], da3 = fx->f_da[2];
	int32_t w = fx->wet[ST_FX_FILTER];
	int32_t a1 = fx->f_a[0], a2 = fx->f_a[1], a3 = fx->f_a[2];
	int32_t l1 = fx->f_ic1[0], l2 = fx->f_ic2[0];
	int32_t r1 = fx->f_ic1[1], r2 = fx->f_ic2[1];
	uint32_t glide = fx->glide_left;
	int32_t *const end = io + 2u * n;

	for (; io != end; io += 2) {
		const int32_t xl = io[0], xr = io[1];
		int32_t v1, v2, v3, yl, yr;

		if (!steady && glide != 0u) {
			glide--;
			a1 += da1;
			a2 += da2;
			a3 += da3;
		}

		v3 = xl * 32 - l2;
		v1 = (int32_t)(((int64_t)a1 * l1 + (int64_t)a2 * v3) >> 31);
		v2 = l2 + (int32_t)(((int64_t)a2 * l1 + (int64_t)a3 * v3) >> 31);
		l1 = 2 * v1 - l1;
		l2 = 2 * v2 - l2;
		yl = clamp_q23(v2 >> 5);

		v3 = xr * 32 - r2;
		v1 = (int32_t)(((int64_t)a1 * r1 + (int64_t)a2 * v3) >> 31);
		v2 = r2 + (int32_t)(((int64_t)a2 * r1 + (int64_t)a3 * v3) >> 31);
		r1 = 2 * v1 - r1;
		r2 = 2 * v2 - r2;
		yr = clamp_q23(v2 >> 5);

		if (steady) {
			io[0] = yl;
			io[1] = yr;
		} else {
			if (w != target) {
				w = wet_toward(w, target);
			}
			io[0] = mix_wet(xl, yl, w);
			io[1] = mix_wet(xr, yr, w);
		}
	}

	fx->f_ic1[0] = l1;
	fx->f_ic2[0] = l2;
	fx->f_ic1[1] = r1;
	fx->f_ic2[1] = r2;
	if (!steady) {
		fx->wet[ST_FX_FILTER] = (uint16_t)w;
		fx->f_a[0] = a1;
		fx->f_a[1] = a2;
		fx->f_a[2] = a3;
	}
}

FX_HOT
static void stage_filter(st_fx_t *fx, int32_t *io, uint32_t n)
{
	const bool engaged = (fx->active & ST_FX_BIT(ST_FX_FILTER)) != 0u;

	if (engaged && fx->wet[ST_FX_FILTER] == ST_FX_WET_UNITY && fx->glide_left == 0u) {
		filter_run(fx, io, n, true);
		return;
	}
	filter_run(fx, io, n, false);
	if (!engaged && fx->wet[ST_FX_FILTER] == 0u) {
		/* Fully released: this is the only moment the state is provably
		 * unobservable, so it is the moment to clear it. A recursive
		 * filter re-engaged on history from an unrelated part of the
		 * song starts with a click. */
		memset(fx->f_ic1, 0, sizeof(fx->f_ic1));
		memset(fx->f_ic2, 0, sizeof(fx->f_ic2));
		fx->live &= (uint8_t)~ST_FX_LIVE_FILTER;
	}
}

/* ---------------------------------------------------------------------- *
 * DISTORTION — saturation that sounds like saturation.
 *
 *      y = trim * tanh(drive * x), then two 8 kHz one-poles.
 *
 * WHAT WAS WRONG WITH st68's, measured rather than argued (the gate prints
 * the BEFORE numbers from the frozen st68 rack): it was tanh(15 x) with a
 * fixed 0.84 trim.
 *
 *   - A drive of 15 hard-clips anything above -24 dBFS, so the output sat
 *     near full scale whatever went in: +17 dB on a -18 dBFS sine, +7 dB
 *     on a -6 dBFS one. On one stem that then met the other three at the
 *     mix clamp, so part of what was heard as "distortion" was the mixer
 *     clipping.
 *   - A square edge that hard, with no oversampling, folds its upper
 *     harmonics back as tones that are not harmonics of anything: for a
 *     5 kHz sine at -6 dBFS, 23 dB under the output, below 6 kHz. That is
 *     the part that sounds like static rather than like drive.
 *
 * Now the drive is the parameter, from a gentle x1.5 to a x24 fuzz, and the
 * trim follows it: each position's trim is the gain that returns a nominal
 * signal (noise at -16 dBFS RMS) to the level it arrived at. That is a static
 * gain chosen per position, not a follower -- nothing here measures the
 * signal and nothing pumps. Quieter material is lifted and louder material
 * held down, which is what saturation is; the largest value that can leave
 * this stage is the trim itself, 0.70 at the gentlest setting and 0.18 at the
 * hardest.
 *
 * At the harder settings the curve is evaluated at the sample AND at the
 * midpoint to the previous sample, and the two averaged (dirt_run()). It is
 * not a proper 2x oversampler; what it buys is a null at the sample rate in
 * the fold-down path, which is where the components that would land lowest,
 * and be most audible, come from.
 * ---------------------------------------------------------------------- */

/* tanh(i / 32), Q30, i = 0..128: the curve over drive * x in [0, 4].
 * GENERATED; tests/test_fx_gate.c recomputes every entry and fails on drift. */
#define DIRT_TBL_N 129
static const int32_t dirt_tanh_q30[DIRT_TBL_N] = {
	0, 33543514, 67021619, 100369417,
	133523019, 166420030, 199000008, 231204897,
	262979411, 294271390, 325032097, 355216470,
	384783327, 413695509, 441919982, 469427884,
	496194519, 522199322, 547425766, 571861244,
	595496917, 618327534, 640351229, 661569304,
	681985995, 701608235, 720445410, 738509109,
	755812887, 772372023, 788203292, 803324746,
	817755498, 831515533, 844625518, 857106631,
	868980407, 880268593, 890993016, 901175474,
	910837623, 920000894, 928686409, 936914916,
	944706725, 952081667, 959059047, 965657614,
	971895537, 977790386, 983359117, 988618065,
	993582944, 998268841, 1002690226, 1006860957,
	1010794288, 1014502881, 1017998824, 1021293637,
	1024398298, 1027323250, 1030078428, 1032673268,
	1035116732, 1037417324, 1039583108, 1041621725,
	1043540415, 1045346031, 1047045057, 1048643629,
	1050147544, 1051562285, 1052893030, 1054144667,
	1055321814, 1056428829, 1057469822, 1058448672,
	1059369036, 1060234362, 1061047900, 1061812714,
	1062531689, 1063207545, 1063842843, 1064439994,
	1065001270, 1065528808, 1066024621, 1066490604,
	1066928539, 1067340105, 1067726879, 1068090347,
	1068431906, 1068752870, 1069054476, 1069337886,
	1069604193, 1069854425, 1070089550, 1070310477,
	1070518060, 1070713102, 1070896360, 1071068543,
	1071230320, 1071382317, 1071525125, 1071659298,
	1071785356, 1071903791, 1072015063, 1072119603,
	1072217818, 1072310092, 1072396782, 1072478226,
	1072554741, 1072626625, 1072694159, 1072757605,
	1072817210, 1072873207, 1072925813, 1072975235,
	1073021665,
};

/* drive = 1.5 * 16^(m/20), Q26. */
static const int32_t dirt_drive_q26[ST_FX_MACRO_MAX + 1u] = {
	100663296, 115631763, 132826015, 152577025,
	175264978, 201326592, 231263525, 265652031,
	305154051, 350529956, 402653184, 462527050,
	531304062, 610308102, 701059912, 805306368,
	925054100, 1062608123, 1220616203, 1402119825,
	1610612736,
};

/* trim, Q25: RMS in / RMS out for Gaussian noise at 0.16 RMS through
 * tanh(drive x). GENERATED by the same script as the drive table; the gate
 * checks what it is FOR (level in ~ level out) rather than its digits. */
static const int32_t dirt_trim_q25[ST_FX_MACRO_MAX + 1u] = {
	23573805, 20831683, 18477493, 16461778,
	14740817, 13275853, 12032479, 10980168,
	10091901, 9343864, 8715179, 8187653,
	7745531, 7375252, 7065211, 6805542,
	6587904, 6405288, 6251831, 6122651,
	6013692,
};

int32_t st_fx_dirt_drive_q26(uint8_t macro)
{
	return dirt_drive_q26[(macro > ST_FX_MACRO_MAX) ? ST_FX_MACRO_MAX : macro];
}

int32_t st_fx_dirt_trim_q25(uint8_t macro)
{
	return dirt_trim_q25[(macro > ST_FX_MACRO_MAX) ? ST_FX_MACRO_MAX : macro];
}

/* 1 - exp(-2 pi 8000 / 48000), Q26. */
#define DIRT_TAME_Q26 43559034

/* The curve's last table interval ends at drive * x = 4; past it tanh is
 * within 0.07 % of 1 and the top entry is used. Clamping the argument rather
 * than branching on it keeps this straight-line. */
#define DIRT_MAG_MAX (((uint32_t)(DIRT_TBL_N - 1u) << 20) - 1u)

FX_INL int32_t dirt_shape(int32_t x_q23, int32_t drive_q26, int32_t trim_q25)
{
	/* Everything is done on the magnitude and the sign put back at the
	 * end, so f(-x) == -f(x) EXACTLY: no DC and no even harmonics can
	 * come out of the arithmetic's own rounding. */
	const int32_t sgn = x_q23 >> 31;                /* 0 or -1 */
	const int32_t ax = (x_q23 ^ sgn) - sgn;         /* 0 .. 2^23 */
	/* Q30 * Q26 >> 32 = Q24, doubled to Q25: drive * |x|, up to 24. */
	uint32_t mag = (uint32_t)mul_hi(ax * 128, drive_q26) * 2u;
	uint32_t idx;
	int32_t lo, y;

	if (mag > DIRT_MAG_MAX) {
		mag = DIRT_MAG_MAX;
	}
	idx = mag >> 20;                                /* steps of 1/32 */
	lo = dirt_tanh_q30[idx];
	/* (hi - lo) * frac / 2^20, as one high multiply */
	y = lo + mul_hi((dirt_tanh_q30[idx + 1u] - lo) * 2,
			(int32_t)((mag & 0xFFFFFu) << 11));
	y = mul_hi(y, trim_q25);                        /* Q30 * Q25 >> 32 = Q23 */
	return (y ^ sgn) - sgn;
}

int32_t st_fx_shape_dirt(int32_t x_q23, int32_t drive_q26, int32_t trim_q25)
{
	return dirt_shape(clamp_q23(x_q23), drive_q26, trim_q25);
}

/*
 * Written once, compiled four ways -- see filter_run() for `steady`.
 *
 * `pair` is the midpoint evaluation: the curve at the sample and at the point
 * halfway back to the previous one, averaged. It costs a second curve
 * evaluation per channel, so it is used from ST_FX_DIRT_PAIR_FROM up, where
 * the edge is hard enough to need it. Measured on a -6 dBFS 5 kHz sine, the
 * energy below 6 kHz that is NOT a harmonic of the input:
 *
 *      position   7      9      13     20
 *      single   -52    -42    -28    -19   dB re the output
 *      pair     -69    -60    -47    -30
 *
 * (st68: -23 dB on the same input.) Below the threshold the single
 * evaluation is given the same input weighting the pair has for a small
 * signal, 3/4 of this sample and 1/4 of the last, so crossing the threshold
 * while sweeping the drive does not change the tone.
 */
FX_INL void dirt_run(st_fx_t *fx, int32_t *io, uint32_t n, const bool steady,
		     const bool pair)
{
	const int32_t target = ((fx->active & ST_FX_BIT(ST_FX_DIRT)) != 0u)
			       ? ST_FX_WET_UNITY : 0;
	const int32_t ddrive = fx->d_ddrive, dtrim = fx->d_dtrim;
	int32_t w = fx->wet[ST_FX_DIRT];
	int32_t drive = fx->d_drive, trim = fx->d_trim;
	int32_t pl = fx->d_prev[0], pr = fx->d_prev[1];
	int32_t l1 = fx->d_lp1[0], l2 = fx->d_lp2[0];
	int32_t r1 = fx->d_lp1[1], r2 = fx->d_lp2[1];
	uint32_t glide = fx->glide_left;
	int32_t *const end = io + 2u * n;

	for (; io != end; io += 2) {
		const int32_t xl = io[0], xr = io[1];
		int32_t sl, sr;

		if (!steady && glide != 0u) {
			glide--;
			drive += ddrive;
			trim += dtrim;
		}

		if (pair) {
			sl = (dirt_shape((pl + xl) >> 1, drive, trim) +
			      dirt_shape(xl, drive, trim)) >> 1;
			sr = (dirt_shape((pr + xr) >> 1, drive, trim) +
			      dirt_shape(xr, drive, trim)) >> 1;
		} else {
			sl = dirt_shape((3 * xl + pl) >> 2, drive, trim);
			sr = dirt_shape((3 * xr + pr) >> 2, drive, trim);
		}
		pl = xl;
		pr = xr;

		l1 += mul_q26(sl - l1, DIRT_TAME_Q26);
		l2 += mul_q26(l1 - l2, DIRT_TAME_Q26);
		r1 += mul_q26(sr - r1, DIRT_TAME_Q26);
		r2 += mul_q26(r1 - r2, DIRT_TAME_Q26);

		if (steady) {
			io[0] = l2;
			io[1] = r2;
		} else {
			if (w != target) {
				w = wet_toward(w, target);
			}
			io[0] = mix_wet(xl, l2, w);
			io[1] = mix_wet(xr, r2, w);
		}
	}

	fx->d_prev[0] = pl;
	fx->d_prev[1] = pr;
	fx->d_lp1[0] = l1;
	fx->d_lp2[0] = l2;
	fx->d_lp1[1] = r1;
	fx->d_lp2[1] = r2;
	if (!steady) {
		fx->wet[ST_FX_DIRT] = (uint16_t)w;
		fx->d_drive = drive;
		fx->d_trim = trim;
	}
}

FX_HOT
static void stage_dirt(st_fx_t *fx, int32_t *io, uint32_t n)
{
	const bool engaged = (fx->active & ST_FX_BIT(ST_FX_DIRT)) != 0u;

	const bool pair = fx->macro[ST_FX_DIRT] >= ST_FX_DIRT_PAIR_FROM;

	if (engaged && fx->wet[ST_FX_DIRT] == ST_FX_WET_UNITY && fx->glide_left == 0u) {
		if (pair) {
			dirt_run(fx, io, n, true, true);
		} else {
			dirt_run(fx, io, n, true, false);
		}
		return;
	}
	if (pair) {
		dirt_run(fx, io, n, false, true);
	} else {
		dirt_run(fx, io, n, false, false);
	}
	if (!engaged && fx->wet[ST_FX_DIRT] == 0u) {
		memset(fx->d_prev, 0, sizeof(fx->d_prev));
		memset(fx->d_lp1, 0, sizeof(fx->d_lp1));
		memset(fx->d_lp2, 0, sizeof(fx->d_lp2));
		fx->live &= (uint8_t)~ST_FX_LIVE_DIRT;
	}
}

/* ---------------------------------------------------------------------- *
 * STUTTER — a captured fragment, retriggered.
 *
 * On the press the rack starts recording its own input. For one fragment
 * length the listener hears exactly what they would have heard anyway -- the
 * live signal, untouched, stereo -- while it is captured. From then on the
 * capture is played again and again, from its start, until the button is let
 * go; then the output crossfades back to the live signal over the usual
 * 576-frame ramp.
 *
 * THE SONG NEVER STOPS. The rack is downstream of the transport and is handed
 * the live signal on every frame whether or not it uses it. Nothing is
 * seeked, held or re-read; "returning to the current musical position" is
 * simply no longer replacing the input.
 *
 * THE SPLICE. A fragment's last sample and its first are unrelated, and
 * jumping between them is a step. So the capture runs ST_FX_STUTTER_SPLICE
 * frames past the fragment's end, and each retrigger crossfades from that
 * continuation -- what the audio went on to do -- into the fragment's start.
 * The very first retrigger needs no special case: the continuation it fades
 * from is the live signal, being captured on those same frames.
 *
 * A SHORTER FRAGMENT MID-HOLD. The parameter can ask for a shorter division
 * while the effect is held; from the next retrigger the first part of the
 * same capture is repeated at that length (the roll that speeds up). It can
 * come back up to the captured length but not past it.
 *
 * MONO. The capture is (L + R) / 2 at 16 bits. A stuttered stem or mix is
 * therefore centred while it repeats, and material that is wide and
 * uncorrelated repeats up to 3 dB quieter than it played. That is the cost of
 * 16,384 B instead of 32,768 B; docs/stem-tape-fx.md has the RAM arithmetic.
 * ---------------------------------------------------------------------- */

/* Fragments per beat for each seventh of the parameter range: 1/8, 1/8T,
 * 1/16, 1/16T, 1/32, 1/32T, 1/64 notes. */
static const uint8_t stutter_per_beat[7] = { 2u, 3u, 4u, 6u, 8u, 12u, 16u };

uint32_t st_fx_stutter_frames(uint8_t macro, uint32_t beat_out)
{
	uint32_t zone = (uint32_t)((macro > ST_FX_MACRO_MAX) ? ST_FX_MACRO_MAX : macro) / 3u;
	uint32_t len;

	if (beat_out == 0u) {
		return 0u;
	}
	if (zone > 6u) {
		zone = 6u;
	}
	len = beat_out / stutter_per_beat[zone];
	/* Does not fit the capture: the next division that does. */
	while (len + ST_FX_STUTTER_SPLICE > ST_FX_STUTTER_FRAMES) {
		len >>= 1;
	}
	if (len < ST_FX_STUTTER_MIN) {
		len = ST_FX_STUTTER_MIN;
	}
	return len;
}

/* The splice for a fragment length, as a shift: 128 frames, or 64 for a
 * fragment under 512. Always a power of two, so the fade is a shift. */
FX_INL uint32_t stutter_splice_shift(uint32_t play)
{
	return (play >= 4u * ST_FX_STUTTER_SPLICE) ? 7u : 6u;
}

FX_HOT
static void stage_stutter(st_fx_t *fx, int32_t *io, uint32_t n)
{
	const int32_t target = ((fx->active & ST_FX_BIT(ST_FX_STUTTER)) != 0u)
			       ? ST_FX_WET_UNITY : 0;
	const uint32_t cap = fx->s_len + ST_FX_STUTTER_SPLICE;
	int16_t *const buf = fx->stutter_buf;
	int32_t w = fx->wet[ST_FX_STUTTER];
	uint32_t pos = fx->s_pos, fill = fx->s_fill;
	uint32_t play = fx->s_play, cont = fx->s_cont;
	uint32_t sshift = stutter_splice_shift(play);
	uint32_t state = fx->s_state;
	int32_t *const end = io + 2u * n;

	while (io != end && state != ST_FX_STUT_IDLE) {
		/* THE STEADY MIDDLE OF A REPEAT: held, fully wet, past the
		 * splice, capture complete. Nothing to decide per frame, so
		 * nothing is: a run of the capture goes straight out. */
		if (state == ST_FX_STUT_REPEAT && w == ST_FX_WET_UNITY &&
		    target == ST_FX_WET_UNITY && fill >= cap && pos >= (1u << sshift)) {
			uint32_t run = (uint32_t)(end - io) / 2u;

			if (run > play - pos) {
				run = play - pos;
			}
			for (; run != 0u; run--, pos++, io += 2) {
				const int32_t s = (int32_t)buf[pos] * 256;

				io[0] = s;
				io[1] = s;
			}
		} else {
			const int32_t xl = io[0], xr = io[1];

			if (fill < cap) {
				buf[fill++] = (int16_t)(((xl >> 1) + (xr >> 1)) >> 8);
			}
			if (state == ST_FX_STUT_FIRST) {
				/* Heard live. Let go before one fragment has
				 * played and there was never anything to
				 * undo. */
				if (target == 0) {
					state = ST_FX_STUT_IDLE;
					w = 0;
					break;
				}
				io += 2;
				if (++pos >= play) {
					pos = 0u;
					cont = play;
					state = ST_FX_STUT_REPEAT;
				}
				continue;
			} else {
				int32_t s = (int32_t)buf[pos];

				if (pos < (1u << sshift)) {
					const int32_t c = (int32_t)buf[cont + pos];

					s = c + (((s - c) * (int32_t)pos) >> sshift);
				}
				s *= 256;
				if (w != target) {
					w = wet_toward(w, target);
				}
				io[0] = mix_wet(xl, s, w);
				io[1] = mix_wet(xr, s, w);
				io += 2;
				pos++;
				if (w == 0) {
					state = ST_FX_STUT_IDLE;
					break;
				}
			}
		}

		if (pos >= play) {
			/* RETRIGGER. The splice that follows fades from what
			 * came after the pass that just ended. */
			pos = 0u;
			cont = play;
			play = (fx->s_want != 0u && fx->s_want < fx->s_len) ? fx->s_want
									     : fx->s_len;
			sshift = stutter_splice_shift(play);
			fx->s_repeats++;
		}
	}

	fx->wet[ST_FX_STUTTER] = (uint16_t)w;
	fx->s_state = (uint8_t)state;
	fx->s_pos = pos;
	fx->s_fill = fill;
	fx->s_play = play;
	fx->s_cont = cont;
	if (state == ST_FX_STUT_IDLE) {
		fx->live &= (uint8_t)~ST_FX_LIVE_STUTTER;
	}
}

/* ---------------------------------------------------------------------- *
 * ECHO — repeats of the source, under the source.
 *
 * WHAT WAS WRONG WITH st68's. It followed the reference graph literally, and
 * that graph has no dry path: engaging the echo REPLACED the source with its
 * repeats. So the first 3/8 beat after a press was silence, and from then on
 * the stem (or the whole mix) was heard a dotted sixteenth late with nothing
 * playing on time. On one stem against three others that is a stem out of
 * time; on the mix it is a gap and a lurch. The transport never moved -- but
 * it is the likeliest thing a listener would describe as the playback
 * slowing down.
 *
 * Now the source always passes, and the button is the SEND: while it is held
 * the source feeds the delay line; let go, it stops feeding and what is
 * already in the line rings out through the feedback, audibly, instead of
 * being cut. Out = source + repeats.
 *
 * The first repeat is 4.4 dB under the source and each later one is that
 * times the feedback (0.18 .. 0.68, never above the contract's 0.72). The
 * loop is a lowpass at 6.5 kHz and a low-cut at 150 Hz, so every repeat is a
 * little darker and thinner than the one before and the tail sits behind the
 * source rather than piling up in the bass.
 *
 * The delay is a whole number of frames -- no interpolation, so no
 * interpolation error. When its length has to change (the parameter, or the
 * pitch) the old tap and the new one are crossfaded over 576 frames rather
 * than the read point jumping.
 *
 * The line is mono, Q15: 32,768 B. Repeats are centred.
 * ---------------------------------------------------------------------- */

/* Delay as a fraction of a beat, for each quarter of the parameter range. */
static const uint8_t echo_num[4] = { 3u, 1u, 3u, 1u };
static const uint8_t echo_den[4] = { 4u, 2u, 8u, 4u };

/* feedback = 0.18 + 0.5 * m / 20, Q31. */
static const int32_t echo_fb_q31[ST_FX_MACRO_MAX + 1u] = {
	386547057, 440234148, 493921239, 547608330,
	601295421, 654982513, 708669604, 762356695,
	816043786, 869730877, 923417969, 977105060,
	1030792151, 1084479242, 1138166333, 1191853425,
	1245540516, 1299227607, 1352914698, 1406601789,
	1460288881,
};
_Static_assert(1460288881 <= ST_FX_ECHO_FEEDBACK_MAX_Q31,
		"the echo's highest feedback must stay under the contract ceiling");

/* Repeats until the tail is 60 dB down at that feedback. */
static const uint8_t echo_tail_repeats[ST_FX_MACRO_MAX + 1u] = {
	5, 5, 5, 6, 6, 6, 7, 7, 8, 8, 9, 9, 10, 11, 11, 12, 13, 14, 15, 17, 18,
};

/* 1 - exp(-2 pi f / 48000), Q26: 6.5 kHz damping, 150 Hz low-cut. */
#define ECHO_DAMP_Q26 38449847
#define ECHO_LOWCUT_Q26 1304827
/* ST_FX_ECHO_SEND_Q31 in Q26. */
#define ECHO_SEND_Q26 (ST_FX_ECHO_SEND_Q31 >> 5)

int32_t st_fx_echo_feedback_q31(uint8_t macro)
{
	return echo_fb_q31[(macro > ST_FX_MACRO_MAX) ? ST_FX_MACRO_MAX : macro];
}

uint32_t st_fx_echo_frames(uint8_t macro, uint32_t beat_out)
{
	uint32_t zone = (uint32_t)((macro > ST_FX_MACRO_MAX) ? ST_FX_MACRO_MAX : macro) / 5u;
	uint64_t len;

	if (beat_out == 0u) {
		return 0u;
	}
	if (zone > 3u) {
		zone = 3u;
	}
	len = ((uint64_t)beat_out * echo_num[zone]) / echo_den[zone];
	/* Does not fit the line: the next shorter division that does. */
	while (len > ST_FX_ECHO_MAX_FRAMES - 1u) {
		len >>= 1;
	}
	return (len < 1u) ? 1u : (uint32_t)len;
}

/*
 * Written once, compiled twice -- see filter_run(). `steady` here means: the
 * send is not ramping, the tap is not being moved, and every frame of the run
 * reads a tap that has been written (the caller checked all three). `send`
 * is then a constant: the full send while the button is held, nothing while
 * a released tail rings out.
 */
FX_INL void echo_run(st_fx_t *fx, int32_t *io, uint32_t n, const bool steady)
{
	const bool engaged = (fx->active & ST_FX_BIT(ST_FX_ECHO)) != 0u;
	const int32_t target = engaged ? ST_FX_WET_UNITY : 0;
	const uint32_t len = fx->e_len, len_old = fx->e_len_old;
	const uint32_t written = fx->e_written;
	const int32_t dfb = fx->e_dfb;
	const int32_t send = engaged ? ECHO_SEND_Q26 : 0;
	int32_t fb = fx->e_fb;                           /* Q26 */
	uint32_t glide = fx->glide_left;
	int16_t *const line = fx->echo_line;
	int32_t w = fx->wet[ST_FX_ECHO];
	int32_t lp = fx->e_lp, hp = fx->e_hp;
	uint32_t wi = fx->e_w;
	uint32_t xfade = fx->e_xfade;
	uint32_t k;

	for (k = 0; k < n; k++) {
		const int32_t xl = io[2u * k], xr = io[2u * k + 1u];
		int32_t t, rep, snd;

		if (steady) {
			t = (int32_t)line[(wi - len) & ST_FX_ECHO_MASK] * 256;
			snd = mul_q26((xl >> 1) + (xr >> 1), send);
		} else {
			/* A tap further back than anything written since the
			 * line was last empty is silence, not whatever an
			 * earlier use left there. */
			t = (len <= written + k)
			    ? (int32_t)line[(wi - len) & ST_FX_ECHO_MASK] * 256 : 0;
			if (xfade != 0u) {
				/* the old tap fading out. Its gain is
				 * xfade / 576 exactly (3641 / 64 = 32768 /
				 * 576): it must START at 1, or the first
				 * frame of the fade is itself a step. */
				const int32_t told = (len_old <= written + k)
					? (int32_t)line[(wi - len_old) & ST_FX_ECHO_MASK] * 256
					: 0;
				int32_t g = (int32_t)((xfade * 3641u) >> 6);

				if (g > ST_FX_WET_UNITY) {
					g = ST_FX_WET_UNITY;
				}
				t += (int32_t)(((int64_t)(told - t) * g) >> ST_FX_WET_SHIFT);
				xfade--;
			}
			if (glide != 0u) {
				glide--;
				fb += dfb;
			}
			if (w != target) {
				w = wet_toward(w, target);
			}
			snd = mul_q26((xl >> 1) + (xr >> 1), ECHO_SEND_Q26);
			snd = (int32_t)(((int64_t)snd * w) >> ST_FX_WET_SHIFT);
		}

		lp += mul_q26(t - lp, ECHO_DAMP_Q26);
		hp += mul_q26(lp - hp, ECHO_LOWCUT_Q26);
		rep = lp - hp;

		line[wi] = sat16((snd + mul_q26(rep, fb)) >> 8);
		wi = (wi + 1u) & ST_FX_ECHO_MASK;

		io[2u * k] = clamp_q23(xl + rep);
		io[2u * k + 1u] = clamp_q23(xr + rep);
	}

	fx->e_w = wi;
	fx->e_lp = lp;
	fx->e_hp = hp;
	fx->e_written = (written + n > ST_FX_ECHO_MAX_FRAMES) ? ST_FX_ECHO_MAX_FRAMES
							      : written + n;
	if (!steady) {
		fx->wet[ST_FX_ECHO] = (uint16_t)w;
		fx->e_xfade = xfade;
		fx->e_fb = fb;
	}
}

FX_HOT
static void stage_echo(st_fx_t *fx, int32_t *io, uint32_t n)
{
	const bool engaged = (fx->active & ST_FX_BIT(ST_FX_ECHO)) != 0u;
	const uint16_t settled = engaged ? (uint16_t)ST_FX_WET_UNITY : 0u;

	if (fx->wet[ST_FX_ECHO] == settled && fx->e_xfade == 0u &&
	    fx->e_len <= fx->e_written && (fx->e_dfb == 0 || fx->glide_left == 0u)) {
		echo_run(fx, io, n, true);
	} else {
		echo_run(fx, io, n, false);
	}

	if (!engaged) {
		fx->e_tail = (fx->e_tail > n) ? fx->e_tail - n : 0u;
		if (fx->wet[ST_FX_ECHO] == 0u && fx->e_tail == 0u) {
			/* Rung out. The line is logically empty from here:
			 * e_written is what makes its stale contents
			 * unreadable. */
			fx->e_written = 0u;
			fx->e_lp = 0;
			fx->e_hp = 0;
			fx->e_xfade = 0u;
			fx->live &= (uint8_t)~ST_FX_LIVE_ECHO;
		}
	}
}

/* ---------------------------------------------------------------------- *
 * the rack
 * ---------------------------------------------------------------------- */

void st_fx_reset(st_fx_t *fx)
{
	memset(fx, 0, sizeof(*fx));
}

void st_fx_prepare(st_fx_t *fx, uint32_t frames_per_beat, uint32_t rate_q16,
		    uint8_t active_mask, const uint8_t macro[ST_FX_COUNT])
{
	const uint8_t was = fx->active;
	const bool first = !fx->primed;
	uint8_t m[ST_FX_COUNT];
	uint8_t e;

	for (e = 0; e < ST_FX_COUNT; e++) {
		m[e] = (macro[e] > ST_FX_MACRO_MAX) ? (uint8_t)ST_FX_MACRO_MAX : macro[e];
	}
	if (rate_q16 == 0u) {
		rate_q16 = ST_FX_RATE_ONE;
	}

	/* ---- tempo: OUTPUT frames per beat ----------------------------- */
	if (first || frames_per_beat != fx->frames_per_beat || rate_q16 != fx->rate_q16) {
		fx->frames_per_beat = frames_per_beat;
		fx->rate_q16 = rate_q16;
		if (frames_per_beat == 0u) {
			fx->beat_out = 0u;
		} else if (rate_q16 == ST_FX_RATE_ONE) {
			fx->beat_out = frames_per_beat;
		} else {
			const uint64_t b = ((uint64_t)frames_per_beat << 16) / rate_q16;

			fx->beat_out = (b > 0x00FFFFFFu) ? 0x00FFFFFFu : (uint32_t)b;
		}
	}

	fx->active = active_mask;
	fx->glide_left = 0u;

	/* ---- filter ---------------------------------------------------- */
	{
		const int32_t want = (int32_t)m[ST_FX_FILTER] << 8;
		const bool sounding = (fx->live & ST_FX_LIVE_FILTER) != 0u;

		/* finish last block's glide exactly */
		fx->f_a[0] = fx->f_at[0];
		fx->f_a[1] = fx->f_at[1];
		fx->f_a[2] = fx->f_at[2];
		fx->f_da[0] = fx->f_da[1] = fx->f_da[2] = 0;

		if (first || (!sounding && fx->f_pos != want)) {
			/* Nothing is listening: no glide to hear, so none. */
			fx->f_pos = want;
			filter_coefs(want, fx->f_at);
			fx->f_a[0] = fx->f_at[0];
			fx->f_a[1] = fx->f_at[1];
			fx->f_a[2] = fx->f_at[2];
		} else if (fx->f_pos != want) {
			int32_t d = want - fx->f_pos;

			if (d > ST_FX_FILTER_GLIDE_PER_BLOCK) d = ST_FX_FILTER_GLIDE_PER_BLOCK;
			if (d < -ST_FX_FILTER_GLIDE_PER_BLOCK) d = -ST_FX_FILTER_GLIDE_PER_BLOCK;
			fx->f_pos += d;
			filter_coefs(fx->f_pos, fx->f_at);
			fx->f_da[0] = (fx->f_at[0] - fx->f_a[0]) / (int32_t)ST_FX_BLOCK_FRAMES;
			fx->f_da[1] = (fx->f_at[1] - fx->f_a[1]) / (int32_t)ST_FX_BLOCK_FRAMES;
			fx->f_da[2] = (fx->f_at[2] - fx->f_a[2]) / (int32_t)ST_FX_BLOCK_FRAMES;
			fx->glide_left = (uint16_t)ST_FX_BLOCK_FRAMES;
		}
	}

	/* ---- distortion ------------------------------------------------ */
	{
		const int32_t drive = dirt_drive_q26[m[ST_FX_DIRT]];
		const int32_t trim = dirt_trim_q25[m[ST_FX_DIRT]];
		const bool sounding = (fx->live & ST_FX_LIVE_DIRT) != 0u;

		fx->d_drive = fx->d_drive_t;
		fx->d_trim = fx->d_trim_t;
		fx->d_ddrive = 0;
		fx->d_dtrim = 0;
		if (first || !sounding) {
			fx->d_drive = fx->d_drive_t = drive;
			fx->d_trim = fx->d_trim_t = trim;
		} else if (drive != fx->d_drive_t) {
			/* One parameter step, spread over the block. */
			fx->d_drive_t = drive;
			fx->d_trim_t = trim;
			fx->d_ddrive = (drive - fx->d_drive) / (int32_t)ST_FX_BLOCK_FRAMES;
			fx->d_dtrim = (trim - fx->d_trim) / (int32_t)ST_FX_BLOCK_FRAMES;
			fx->glide_left = (uint16_t)ST_FX_BLOCK_FRAMES;
		}
	}

	/* ---- stutter --------------------------------------------------- */
	fx->s_want = st_fx_stutter_frames(m[ST_FX_STUTTER], fx->beat_out);
	if ((active_mask & ST_FX_BIT(ST_FX_STUTTER)) != 0u &&
	    fx->s_state == ST_FX_STUT_IDLE && fx->s_want != 0u) {
		/* THE PRESS. Nothing audible happens yet: the first pass is the
		 * live signal, so the ramp starts where it will end. */
		fx->s_state = ST_FX_STUT_FIRST;
		fx->s_len = fx->s_want;
		fx->s_play = fx->s_want;
		fx->s_cont = fx->s_want;
		fx->s_pos = 0u;
		fx->s_fill = 0u;
		fx->s_repeats = 0u;
		fx->wet[ST_FX_STUTTER] = (uint16_t)ST_FX_WET_UNITY;
	}

	/* ---- echo ------------------------------------------------------ */
	{
		const uint32_t len = st_fx_echo_frames(m[ST_FX_ECHO], fx->beat_out);
		const bool sounding = (fx->live & ST_FX_LIVE_ECHO) != 0u;
		const bool bit_was = (was & ST_FX_BIT(ST_FX_ECHO)) != 0u;
		const bool bit_now = (active_mask & ST_FX_BIT(ST_FX_ECHO)) != 0u;

		/* The feedback is what scales the repeats, so a step in it
		 * is a step in the line one delay later: it glides over the
		 * block like the other parameters. */
		{
			const int32_t fb = echo_fb_q31[m[ST_FX_ECHO]] >> 5;   /* Q26 */

			fx->e_fb = fx->e_fb_t;
			fx->e_dfb = 0;
			if (first || !sounding) {
				fx->e_fb = fx->e_fb_t = fb;
			} else if (fb != fx->e_fb_t) {
				fx->e_fb_t = fb;
				fx->e_dfb = (fb - fx->e_fb) / (int32_t)ST_FX_BLOCK_FRAMES;
				fx->glide_left = (uint16_t)ST_FX_BLOCK_FRAMES;
			}
		}
		if (len != fx->e_len) {
			if (!sounding || fx->e_len == 0u || len == 0u) {
				fx->e_len = len;
				fx->e_xfade = 0u;
			} else if (fx->e_xfade == 0u) {
				/* Move the tap by crossfade, never by a jump.
				 * One move at a time: a length that changes
				 * again mid-fade is picked up when it ends. */
				fx->e_len_old = fx->e_len;
				fx->e_len = len;
				fx->e_xfade = ST_FX_ENGAGE_FRAMES;
			}
		}
		if (bit_was && !bit_now) {
			/* THE RELEASE: stop sending, keep ringing. */
			fx->e_tail = fx->e_len * echo_tail_repeats[m[ST_FX_ECHO]] +
				     ST_FX_ENGAGE_FRAMES;
		}
	}

	for (e = 0; e < ST_FX_COUNT; e++) {
		fx->macro[e] = m[e];
	}
	fx->primed = true;

	/* ---- the plan: which stages have work this block ---------------- */
	{
		uint8_t live = 0u;

		if (fx->s_state != ST_FX_STUT_IDLE) {
			live |= ST_FX_LIVE_STUTTER;
		}
		if ((active_mask & ST_FX_BIT(ST_FX_FILTER)) != 0u || fx->wet[ST_FX_FILTER] != 0u) {
			live |= ST_FX_LIVE_FILTER;
		}
		if ((active_mask & ST_FX_BIT(ST_FX_DIRT)) != 0u || fx->wet[ST_FX_DIRT] != 0u) {
			live |= ST_FX_LIVE_DIRT;
		}
		if (fx->e_len != 0u &&
		    ((active_mask & ST_FX_BIT(ST_FX_ECHO)) != 0u ||
		     fx->wet[ST_FX_ECHO] != 0u || fx->e_tail != 0u)) {
			live |= ST_FX_LIVE_ECHO;
		}
		fx->live = live;
	}
}

bool st_fx_running(const st_fx_t *fx)
{
	return fx->live != 0u;
}

FX_HOT
void st_fx_process_block(st_fx_t *fx, int32_t *io, uint32_t n)
{
	/* In signal order. A stage that is not live costs this one test, and
	 * a stage clears its own bit when it has finished ringing out. */
	if ((fx->live & ST_FX_LIVE_STUTTER) != 0u) {
		stage_stutter(fx, io, n);
	}
	if ((fx->live & ST_FX_LIVE_FILTER) != 0u) {
		stage_filter(fx, io, n);
	}
	if ((fx->live & ST_FX_LIVE_DIRT) != 0u) {
		stage_dirt(fx, io, n);
	}
	if ((fx->live & ST_FX_LIVE_ECHO) != 0u) {
		stage_echo(fx, io, n);
	}
	if (fx->glide_left != 0u) {
		fx->glide_left = (uint16_t)((fx->glide_left > n) ? fx->glide_left - n : 0u);
	}
}

/* ---- the lights' view of the rack (st70; st_fx.h) ----------------------- */

uint8_t st_fx_vis_level(int32_t x)
{
	uint32_t a = (uint32_t)(x < 0 ? -(int64_t)x : x);
	uint32_t m, l;

	if (a > 0x7FFFFFu) {
		a = 0x7FFFFFu;
	}
	if (a < 0x80u) {
		return 0u;                      /* below -96 dBFS: silence */
	}
	m = 31u - (uint32_t)__builtin_clz(a);            /* 7..22 */
	/* four steps per octave: the two bits below the leading one. A
	 * piecewise-linear log2, within 0.4 dB of the real one. */
	l = 4u * m + ((a >> (m - 2u)) & 3u);              /* 28..91 */
	return (uint8_t)(l - 28u);
}

/*
 * One level's peak hold, slow reference, and where the hold stands in the
 * 24 dB below the reference (0..ST_FX_VIS_REL_MAX). `fall` is the hold's
 * decay in steps this block; `slow` is true on the blocks the reference
 * falls one step.
 */
static uint32_t vis_rel(uint8_t *hold, uint8_t *ref, uint8_t now, uint8_t fall, bool slow)
{
	uint8_t h = (*hold > fall) ? (uint8_t)(*hold - fall) : 0u;
	uint8_t r = *ref;

	if (now > h) {
		h = now;
	}
	if (slow && r != 0u) {
		r--;
	}
	if (h > r) {
		r = h;
	}
	*hold = h;
	*ref = r;
	if (h < ST_FX_VIS_LEVEL_FLOOR) {
		return 0u;
	}
	if (h + ST_FX_VIS_REL_MAX <= r) {
		return 1u;                    /* sounding, at the bottom of the window */
	}
	return (uint32_t)(h + ST_FX_VIS_REL_MAX - r);
}

/*
 * WHERE A PEAK HOLD STANDS AGAINST ITS OWN RUNNING AVERAGE (st73; split out of
 * vis_crest() in st74 so the filter can ask the same question of a hold it
 * already keeps).
 *
 * `avg` moves one step toward the hold on the blocks `slow` is true -- one
 * step every eight blocks, 35 dB/s, either way -- and is never more than half
 * the window from it. A signal holding steady reads at the MIDDLE of the
 * range, an arriving note reads above it for as long as the average takes to
 * catch up (about a third of a second for 12 dB), and a note dying away reads
 * below it. 0..ST_FX_VIS_REL_MAX; the caller decides what silence is.
 */
static uint32_t vis_against_avg(uint8_t h, uint8_t *avg, bool slow)
{
	const uint8_t half_win = (uint8_t)(ST_FX_VIS_REL_MAX / 2u);
	uint8_t a = *avg;

	if (slow) {
		if (a < h) {
			a++;
		} else if (a > h) {
			a--;
		}
	}
	if (h > (uint8_t)(a + half_win)) {
		a = (uint8_t)(h - half_win);
	} else if (a > (uint8_t)(h + half_win)) {
		a = (uint8_t)(h + half_win);
	}
	*avg = a;
	return (uint32_t)half_win + h - a;       /* 0 .. REL_MAX by the clamp above */
}

/*
 * st73: THE DISTORTION'S LEVEL IS RELATIVE TO A RUNNING AVERAGE, not to its
 * recent peak. A driven signal sits within a few dB of its recent peak for as
 * long as anything is playing, so "where the level stands below its recent
 * peak" was the top of the window all the time, and on the device the light
 * was reported as nearly static.
 *
 * st74: AND IT IS THE LEVEL GOING IN, NOT THE LEVEL COMING OUT. st73 took the
 * average of the driven OUTPUT -- and the device still reported the light as
 * not reactive enough. The average was not what suppressed it: the
 * measurement point was. tanh(drive * x) is a compressor by construction, and
 * how hard depends on the level it is fed: measured on this kernel at the
 * default position, a note 11 dB above its bed leaves the stage 9.8 dB above
 * it when the bed is at 0.06 of full scale, 4.4 dB above it at 0.25 -- a
 * stem's ordinary level -- and 0.6 dB above it at the hardest position
 * (tests/test_led_compose_gate.c holds the 0.25 case). The light was drawn
 * from what was left, so it was at its stillest on the loud material a
 * distortion is used on. The accents a player hears it bite on are in what it
 * is FED. d_prev is the last
 * sample the stage was fed in this block -- state the kernel has kept since
 * st69 for its midpoint evaluation -- and the hold below turns one sample a
 * block into an envelope.
 *
 * Still 0..ST_FX_VIS_REL_MAX, still 0 under the absolute floor, still read
 * out of the kernel's own state and nothing else.
 */
static uint32_t vis_crest(uint8_t *hold, uint8_t *avg, uint8_t now, uint8_t fall, bool slow)
{
	uint8_t h = *hold;
	uint32_t rel;

	h = (h > fall) ? (uint8_t)(h - fall) : 0u;      /* the same hold as vis_rel() */
	if (now > h) {
		h = now;
	}
	*hold = h;
	rel = vis_against_avg(h, avg, slow);
	if (h < ST_FX_VIS_LEVEL_FLOOR) {
		return 0u;                      /* silence is dark here too */
	}
	return (rel == 0u) ? 1u : rel;
}

uint32_t st_fx_visual(const st_fx_t *fx, st_fx_vis_t *v)
{
	const uint8_t live = fx->live;
	uint32_t w = 0u, rf, cf;
	uint8_t lf = 0u, le = 0u, ld = 0u;
	bool slow, slow_f, slow_a, half;

	if (live == 0u) {
		memset(v, 0, sizeof(*v));
		return 0u;
	}
	v->tick++;
	slow = (v->tick & 31u) == 0u;
	/* THE FILTER'S REFERENCE FALLS FOUR TIMES SLOWER (about 2 dB/s). A
	 * held Volume button sweeps the cutoff one step every 120 ms -- about
	 * 8 dB/s of level on a bright source -- and a reference that fell as
	 * fast as the sweep would hold the light still through the one
	 * gesture it most needs to show. */
	slow_f = (v->tick & 127u) == 0u;
	slow_a = (v->tick & 7u) == 0u;
	half = (v->tick & 1u) == 0u;

	if ((live & ST_FX_LIVE_FILTER) != 0u) {
		const int32_t l = fx->f_ic2[0] >> 5, r = fx->f_ic2[1] >> 5;
		const int32_t al = l < 0 ? -l : l, ar = r < 0 ? -r : r;

		lf = st_fx_vis_level(al > ar ? al : ar);
		w |= 1u << (21u + ST_FX_FILTER);
	}
	if ((live & ST_FX_LIVE_DIRT) != 0u) {
		/* st74: what the stage was FED (see vis_crest()) */
#ifdef ST_FX_VIS_DIRT_OUTPUT             /* st73's reading; comparison and mutation only */
		const int32_t l = fx->d_lp2[0], r = fx->d_lp2[1];
#else
		const int32_t l = fx->d_prev[0], r = fx->d_prev[1];
#endif
		const int32_t al = l < 0 ? -l : l, ar = r < 0 ? -r : r;

		ld = st_fx_vis_level(al > ar ? al : ar);
		w |= 1u << (21u + ST_FX_DIRT);
	}
	if ((live & ST_FX_LIVE_ECHO) != 0u) {
		const int32_t rep = fx->e_lp - fx->e_hp;
		int32_t peak = rep < 0 ? -rep : rep;

		if (fx->e_len != 0u) {
			uint32_t j;

			/* the taps this block read: e_w - e_len - j, j = 1..256 */
			for (j = 32u; j <= ST_FX_BLOCK_FRAMES; j += 32u) {
				int32_t t = (int32_t)fx->echo_line[(fx->e_w - fx->e_len - j) &
								   ST_FX_ECHO_MASK] * 256;

				if (t < 0) {
					t = -t;
				}
				if (t > peak) {
					peak = t;
				}
			}
		}
		le = st_fx_vis_level(peak);
		w |= 1u << (21u + ST_FX_ECHO);
	}
	if ((live & ST_FX_LIVE_STUTTER) != 0u) {
		uint32_t phase = 0u, sh = 0u;

		if (fx->s_play != 0u) {
			/* retriggers per flash: the fewest that make it visible */
			while (sh < 3u && (fx->s_play << sh) < ST_FX_VIS_FLASH_MIN) {
				sh++;
			}
			phase = ((((fx->s_repeats & ((1u << sh) - 1u)) * fx->s_play) + fx->s_pos)
				 * 16u) / (fx->s_play << sh);
			if (phase > 15u) {
				phase = 15u;
			}
		}
		w |= phase << 15;
		w |= ((uint32_t)fx->s_state & 0x3u) << 19;
		w |= (fx->s_repeats & 0xFu) << 25;
		w |= sh << 29;
		w |= 1u << (21u + ST_FX_STUTTER);
	}

	/* st74: THE FILTER'S LIGHT IS TWO QUESTIONS ASKED OF ONE HOLD, AVERAGED.
	 *
	 *   against its recent PEAK (st71)   where the filtered level stands in
	 *                                    the 24 dB below the loudest it has
	 *                                    lately been: close the filter and
	 *                                    this falls and stays down.
	 *   against its running AVERAGE      whether a note has just arrived or
	 *                                    is dying away.
	 *
	 * On its own the first sat near the top of its window for as long as a
	 * bass line or a pad was sounding under a fixed cutoff -- which is most
	 * of the time, a lowpassed signal being mostly its sustained low end --
	 * and the device reported the light as hardly reacting. A note falling
	 * 6 dB took it from 16 to 12; averaged with the second it goes from 16
	 * to about 8, and after the light's square law that is 100 % to 25 %
	 * instead of 100 % to 56 %. Where the cutoff IS is a third thing, and
	 * the light module draws it from the parameter (st_led_mvp.h). */
	rf = vis_rel(&v->hold[0], &v->ref[0], lf, half ? 1u : 0u, slow_f);
	cf = vis_against_avg(v->hold[0], &v->avg_f, slow_a);
	if (rf != 0u) {
		rf = (rf + cf + 1u) / 2u;
		if (rf == 0u) {
			rf = 1u;
		}
	}
	w |= rf;
	w |= vis_rel(&v->hold[1], &v->ref[1], le, 2u, slow) << 5;
	w |= vis_crest(&v->hold[2], &v->ref[2], ld, half ? 1u : 0u, slow_a) << 10;
	return w;
}
