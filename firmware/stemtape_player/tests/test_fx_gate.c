/*
 * test_fx_gate.c -- WHAT THE FX RACK DOES TO SAMPLES (st69).
 *
 * WHAT IS REAL AND WHAT IS MODELLED.
 *
 *   REAL PRODUCTION CODE: src/st_fx.c, linked unchanged. Every number checked
 *   here came out of st_fx_prepare() / st_fx_process_block().
 *
 *   THE REFERENCE is never the code under test. Expected values are
 *   recomputed here in double precision from the definitions in st_fx.h
 *   (the cutoff law, tanh, the feedback law, the divisions), or are
 *   properties measured on the output (a level, a spectrum, a discontinuity,
 *   an exact equality with the input that was captured).
 *
 *   THE "BEFORE" is tests/fx_st68_ref.h, the st68 rack frozen from commit
 *   a4901aa. Where st69 fixes something, the same measurement is taken on
 *   st68 and CHECKED to show the defect, so the fix is a measured difference
 *   and not a description.
 *
 *   NOT HERE: main.c. Whether the device calls this rack with the right
 *   samples at the right place is test_fx_wiring_gate.c's and the wiring
 *   check's. And nothing here is heard -- "sounds convincing" is a hardware
 *   judgement this file cannot make and does not claim.
 */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#include "st_fx.h"
#include "fx_st68_ref.h"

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

#define FS      8388608.0
#define SR      48000.0
#define BLK     256u
#define FPB     30735u              /* 93.7 BPM, the reference song */
#define ONE     ST_FX_RATE_ONE

static const uint8_t DEF[ST_FX_COUNT] = {
	[ST_FX_FILTER]  = ST_FX_MACRO_DEFAULT_FILTER,
	[ST_FX_ECHO]    = ST_FX_MACRO_DEFAULT_ECHO,
	[ST_FX_DIRT]    = ST_FX_MACRO_DEFAULT_DIRT,
	[ST_FX_STUTTER] = ST_FX_MACRO_DEFAULT_STUTTER,
};

static uint32_t g_lcg = 0x2468ACE1u;

static int32_t rnd16(void)
{
	g_lcg = g_lcg * 1664525u + 1013904223u;
	return (int32_t)(int16_t)(g_lcg >> 16);
}

/* Gaussian-ish noise, Q23, at `rms` of full scale (sum of 4 uniforms). */
static int32_t noise_q23(double rms)
{
	const double u = (rnd16() + rnd16() + rnd16() + rnd16()) / 32768.0;   /* var 4/3 */
	double v = u * rms / sqrt(4.0 / 3.0);

	if (v > 0.999) v = 0.999;
	if (v < -0.999) v = -0.999;
	return (int32_t)lrint(v * (FS - 1.0));
}

/* Noise with a programme-like spectrum (one pole at 800 Hz), at `rms` of full
 * scale. White noise is the wrong yardstick for a level check on a stage that
 * ends in a lowpass: most of what it would "lose" is above 8 kHz. */
static double g_pink_state;

static int32_t prog_q23(double rms)
{
	const double a = 1.0 - exp(-2.0 * M_PI * 800.0 / SR);
	/* a one-pole on white noise of variance s2 has variance s2 * a / (2 - a) */
	const double u = (rnd16() + rnd16() + rnd16() + rnd16()) / 32768.0 / sqrt(4.0 / 3.0);
	double v;

	g_pink_state += a * (u - g_pink_state);
	v = g_pink_state * rms / sqrt(a / (2.0 - a));
	if (v > 0.999) v = 0.999;
	if (v < -0.999) v = -0.999;
	return (int32_t)lrint(v * (FS - 1.0));
}

static int32_t sine_q23(double amp, double hz, long n)
{
	return (int32_t)lrint(amp * sin(2.0 * M_PI * hz * (double)n / SR) * (FS - 1.0));
}

/* ---- a rack driven the way main.c drives it: prepare per 256, then a run -- */
typedef struct {
	st_fx_t  fx;
	uint32_t fpb, rate;
	uint8_t  mask;
	uint8_t  macro[ST_FX_COUNT];
	uint32_t in_block;            /* frames since the last prepare */
} rack_t;

static rack_t *rack_new(void)
{
	rack_t *r = calloc(1, sizeof(*r));

	if (r == NULL) {
		printf("FATAL: out of memory\n");
		exit(2);
	}
	st_fx_reset(&r->fx);
	r->fpb = FPB;
	r->rate = ONE;
	memcpy(r->macro, DEF, sizeof(DEF));
	return r;
}

/* One stereo frame in, one out, with prepare on every block boundary. */
static void frame(rack_t *r, int32_t *l, int32_t *rr)
{
	if (r->in_block == 0u) {
		st_fx_prepare(&r->fx, r->fpb, r->rate, r->mask, r->macro);
	}
	if (st_fx_running(&r->fx)) {
		int32_t io[2] = { *l, *rr };

		st_fx_process_block(&r->fx, io, 1u);
		*l = io[0];
		*rr = io[1];
	}
	r->in_block = (r->in_block + 1u) % BLK;
}

static int32_t mono(rack_t *r, int32_t x)
{
	int32_t l = x, rr = x;

	frame(r, &l, &rr);
	return l;
}

static double dB(double ratio)
{
	return 20.0 * log10(ratio > 1e-30 ? ratio : 1e-30);
}

/* Power in the 10 Hz bins [lo, hi] of x[0..4799] that are / are not multiples
 * of `fbin`. */
static double band_power(const double *x, int lo, int hi, int fbin, bool harmonic)
{
	const int n = 4800;
	double p = 0.0;
	int b, i;

	for (b = lo; b <= hi; b++) {
		double re = 0.0, im = 0.0;

		if (((b % fbin) == 0) != harmonic) {
			continue;
		}
		for (i = 0; i < n; i++) {
			const double a = 2.0 * M_PI * (double)b * (double)i / (double)n;

			re += x[i] * cos(a);
			im -= x[i] * sin(a);
		}
		p += 2.0 * (re * re + im * im) / ((double)n * (double)n);
	}
	return p;
}

/* ======================================================================== */

static void case_tables_and_memory(void)
{
	unsigned m;
	int bad_g = 0, bad_fb = 0, bad_drive = 0;
	long bad_curve = 0;
	double worst_curve = 0.0;

	CASE("the tables are what st_fx.h says they are, and the rack is the size "
	     "it says it is");
	for (m = 0; m <= ST_FX_MACRO_MAX; m++) {
		const double fc = 18000.0 * pow(100.0, -(double)m / 20.0);
		const double g = tan(M_PI * fc / SR) * 268435456.0;
		const double fb = (0.18 + 0.5 * (double)m / 20.0) * 2147483648.0;
		const double dr = 1.5 * pow(16.0, (double)m / 20.0) * 67108864.0;

		if (fabs((double)st_fx_filter_g_q28((uint8_t)m) - g) > 1.0) bad_g++;
		if (fabs((double)st_fx_echo_feedback_q31((uint8_t)m) - fb) > 1.0) bad_fb++;
		if (fabs((double)st_fx_dirt_drive_q26((uint8_t)m) - dr) > 1.0) bad_drive++;
	}
	CHECK(bad_g == 0, "filter g = tan(pi fc / fs), fc = 18000 * 100^(-m/20): %d off", bad_g);
	CHECK(bad_fb == 0, "echo feedback = 0.18 + 0.5 m/20: %d off", bad_fb);
	CHECK(bad_drive == 0, "distortion drive = 1.5 * 16^(m/20): %d off", bad_drive);
	CHECK(st_fx_echo_feedback_q31(ST_FX_MACRO_MAX) <= ST_FX_ECHO_FEEDBACK_MAX_Q31,
	      "the echo's top feedback is under the contract's 0.72");

	/* the curve itself, through the production evaluation, against tanh */
	for (m = 0; m <= ST_FX_MACRO_MAX; m++) {
		const int32_t drive = st_fx_dirt_drive_q26((uint8_t)m);
		const int32_t trim = st_fx_dirt_trim_q25((uint8_t)m);
		const double d = (double)drive / 67108864.0, t = (double)trim / 33554432.0;
		int32_t x;

		for (x = -8388608; x <= 8388607; x += 4099) {
			const double want = t * tanh(d * (double)x / FS);
			const double got = (double)st_fx_shape_dirt(x, drive, trim) / FS;
			const double e = fabs(got - want);

			if (e > worst_curve) worst_curve = e;
			if (e > 3.0e-4) bad_curve++;
		}
	}
	printf("      curve vs trim * tanh(drive x): worst error %.2e of full scale\n",
	       worst_curve);
	CHECK(bad_curve == 0,
	      "the curve is trim * tanh(drive x) to 3e-4 at every position (%ld points off)",
	      bad_curve);

	printf("      sizeof(st_fx_t) = %zu B (echo line %zu, stutter capture %zu)\n",
	       sizeof(st_fx_t), sizeof(((st_fx_t *)0)->echo_line),
	       sizeof(((st_fx_t *)0)->stutter_buf));
	CHECK(sizeof(((st_fx_t *)0)->echo_line) == 32768u &&
	      sizeof(((st_fx_t *)0)->stutter_buf) == 16384u,
	      "the two audio buffers are 32,768 B and 16,384 B");
	CHECK(sizeof(st_fx_t) <= 49664u,
	      "the whole rack is at most 49,664 B (%zu)", sizeof(st_fx_t));
}

static void case_bypass(void)
{
	rack_t *r = rack_new();
	long changed = 0;
	int i;

	CASE("nothing engaged: the rack is not running, and is exact if called anyway");
	st_fx_prepare(&r->fx, FPB, ONE, 0u, DEF);
	CHECK(!st_fx_running(&r->fx), "st_fx_running() is false");
	for (i = 0; i < 2000; i++) {
		int32_t io[2] = { noise_q23(0.3), noise_q23(0.3) };
		const int32_t a = io[0], b = io[1];

		st_fx_process_block(&r->fx, io, 1u);
		if (io[0] != a || io[1] != b) changed++;
	}
	CHECK(changed == 0, "every sample returned unchanged (%ld altered)", changed);
	free(r);
}

/* ---- FILTER ------------------------------------------------------------ */

static double filter_gain_at(unsigned m, double hz)
{
	rack_t *r = rack_new();
	double acc_i = 0.0, acc_q = 0.0;
	long n;
	const long settle = 48000, meas = 48000;

	r->mask = ST_FX_BIT(ST_FX_FILTER);
	r->macro[ST_FX_FILTER] = (uint8_t)m;
	for (n = 0; n < settle + meas; n++) {
		const double y = (double)mono(r, sine_q23(0.25, hz, n)) / FS;

		if (n >= settle) {
			acc_i += y * sin(2.0 * M_PI * hz * (double)n / SR);
			acc_q += y * cos(2.0 * M_PI * hz * (double)n / SR);
		}
	}
	free(r);
	return 2.0 * sqrt(acc_i * acc_i + acc_q * acc_q) / (double)meas / 0.25;
}

static void case_filter_response(void)
{
	static const double probes[] = { 50.0, 200.0, 1000.0, 4000.0, 12000.0 };
	unsigned m, p;
	double worst = 0.0;
	int bad = 0;

	CASE("filter: at every parameter position the response is the 12 dB/oct "
	     "lowpass at 18000 * 100^(-m/20) Hz, Q 1.25");
	for (m = 0; m <= ST_FX_MACRO_MAX; m++) {
		const double fc = 18000.0 * pow(100.0, -(double)m / 20.0);

		for (p = 0; p < sizeof(probes) / sizeof(probes[0]); p++) {
			/* the bilinear lowpass, exactly: W = tan(pi f/fs)/tan(pi fc/fs) */
			const double W = tan(M_PI * probes[p] / SR) / tan(M_PI * fc / SR);
			const double want = 1.0 / sqrt((1.0 - W * W) * (1.0 - W * W) +
						       (W * 0.8) * (W * 0.8));
			const double got = filter_gain_at(m, probes[p]);
			const double e = fabs(dB(got / want));

			if (want < 0.003) {
				continue;     /* more than 50 dB down: not measured */
			}
			if (e > worst) worst = e;
			if (e > 0.25) {
				bad++;
				printf("      m=%u f=%.0f: got %+.2f dB, want %+.2f dB\n", m,
				       probes[p], dB(got), dB(want));
			}
		}
	}
	printf("      worst deviation from the ideal response: %.3f dB\n", worst);
	CHECK(bad == 0, "within 0.25 dB at 5 probe frequencies x 21 positions (%d off)", bad);
	CHECK(fabs(dB(filter_gain_at(10, 1800.0)) - dB(1.25)) < 0.2,
	      "the default position peaks +1.9 dB at 1.8 kHz (%.2f dB)",
	      dB(filter_gain_at(10, 1800.0)));
	CHECK(fabs(dB(filter_gain_at(0, 1000.0))) < 0.05,
	      "position 0 is open: 1 kHz passes within 0.05 dB (%.3f dB)",
	      dB(filter_gain_at(0, 1000.0)));
}

/* A swept filter on a low sine: the output must stay smooth. Returns the
 * largest second difference, as a multiple of the input's own. */
static double filter_sweep_roughness(int hold_blocks_per_step, long *frames_out)
{
	rack_t *r = rack_new();
	const double hz = 110.0, amp = 0.5;
	const double natural = amp * pow(2.0 * M_PI * hz / SR, 2.0);
	double y1 = 0.0, y2 = 0.0, worst = 0.0;
	long n = 0;
	int step, blk;

	r->mask = ST_FX_BIT(ST_FX_FILTER);
	r->macro[ST_FX_FILTER] = 0u;
	for (step = 0; step <= 44; step++) {
		/* 0 -> 20 -> 0, one position per hold */
		r->macro[ST_FX_FILTER] = (uint8_t)((step <= 20) ? step : ((step <= 40) ? 40 - step : 0));
		for (blk = 0; blk < hold_blocks_per_step; blk++) {
			unsigned k;

			for (k = 0; k < BLK; k++, n++) {
				const double y = (double)mono(r, sine_q23(amp, hz, n)) / FS;

				if (n > 2000) {
					const double d2 = fabs(y - 2.0 * y1 + y2);

					if (d2 > worst) worst = d2;
				}
				y2 = y1;
				y1 = y;
			}
		}
	}
	if (frames_out != NULL) *frames_out = n;
	free(r);
	return worst / natural;
}

static void case_filter_sweep_and_stability(void)
{
	rack_t *r;
	long n, frames = 0;
	double rough;
	int32_t peak = 0, tail_peak = 0;
	unsigned m;
	int k;
	double worst_bb = -99.0;

	CASE("filter: the full sweep is smooth, bounded and returns to silence");
	/* the gesture's own rate: a position every 120 ms = 22.5 blocks */
	rough = filter_sweep_roughness(23, &frames);
	printf("      sweep 0..20..0 at the hold-repeat rate over %ld frames: roughness "
	       "%.2f x the input's own\n", frames, rough);
	CHECK(rough < 2.0,
	      "no zipper: the output's second difference never exceeds 2x a clean "
	      "sine's (%.2f)", rough);

	/* HOW the cutoff moves, which a smooth low tone cannot show: held at
	 * the gesture's repeat rate the position must be moving on nearly
	 * every block (a sweep, not a staircase with a step every 120 ms), no
	 * block may cross more than a small part of a position, and inside a
	 * block the coefficients must move on every frame rather than once at
	 * its edge. */
	{
		rack_t *q = rack_new();
		long blocks = 0, moving = 0, frames_moved = 0, frames_in_moving = 0;
		int32_t worst_jump = 0;
		double worst_frame_share = 0.0;
		int step, blk;

		q->mask = ST_FX_BIT(ST_FX_FILTER);
		q->macro[ST_FX_FILTER] = 0u;
		for (blk = 0; blk < 8; blk++) {
			unsigned k;

			for (k = 0; k < BLK; k++) (void)mono(q, noise_q23(0.1));
		}
		for (step = 1; step <= 20; step++) {
			q->macro[ST_FX_FILTER] = (uint8_t)step;
			for (blk = 0; blk < 23; blk++) {
				const int32_t pos0 = q->fx.f_pos;
				int32_t a_prev, a_start;
				unsigned k;
				long moved = 0;

				(void)mono(q, noise_q23(0.1));      /* prepare runs here */
				a_start = a_prev = q->fx.f_a[1];
				for (k = 1; k < BLK; k++) {
					(void)mono(q, noise_q23(0.1));
					if (q->fx.f_a[1] != a_prev) moved++;
					a_prev = q->fx.f_a[1];
				}
				blocks++;
				if (q->fx.f_pos != pos0) {
					const int32_t jump = abs(q->fx.f_pos - pos0);
					const double total = fabs((double)q->fx.f_at[1] - (double)a_start);

					moving++;
					frames_in_moving += (long)BLK - 1;
					frames_moved += moved;
					if (jump > worst_jump) worst_jump = jump;
					if (total > 0.0) {
						const double share = fabs((double)q->fx.f_da[1]) / total;

						if (share > worst_frame_share) worst_frame_share = share;
					}
				}
			}
		}
		printf("      held sweep: the cutoff moved on %ld of %ld blocks, at most %d/256 "
		       "of a position per block; coefficients moved on %ld of %ld frames\n",
		       moving, blocks, worst_jump, frames_moved, frames_in_moving);
		CHECK(moving * 10 >= blocks * 8,
		      "a held sweep keeps the cutoff moving: %ld of %ld blocks", moving, blocks);
		CHECK(worst_jump <= 16,
		      "no block crosses more than 1/16 of a position (%d/256)", worst_jump);
		CHECK(frames_moved * 10 >= frames_in_moving * 9 && worst_frame_share < 0.02,
		      "inside a moving block the coefficients move every frame, each by "
		      "under 2%% of the block's change (%ld of %ld frames; largest share %.4f)",
		      frames_moved, frames_in_moving, worst_frame_share);
		free(q);
	}

	/* worst-case input at every position, and while moving */
	r = rack_new();
	r->mask = ST_FX_BIT(ST_FX_FILTER);
	for (n = 0; n < 48000L * 20L; n++) {
		const int32_t x = ((n / 37) & 1) ? 8388607 : -8388608;   /* 648 Hz square */
		int32_t l = x, rr = (n & 1) ? x : -x;                    /* and Nyquist */

		if ((n % 12000) == 0) {
			r->macro[ST_FX_FILTER] = (uint8_t)(rnd16() & 0x7fff) % 21u;
		}
		frame(r, &l, &rr);
		if (abs(l) > peak) peak = abs(l);
		if (abs(rr) > peak) peak = abs(rr);
		for (k = 0; k < 2; k++) {
			if (llabs((long long)r->fx.f_ic1[k]) > (1LL << 30) ||
			    llabs((long long)r->fx.f_ic2[k]) > (1LL << 30)) {
				peak = INT32_MAX;
			}
		}
	}
	CHECK(peak <= 8388608,
	      "20 s of full-scale square and Nyquist at random positions: output "
	      "inside full scale and the integrators inside 2^30 (peak %d)", peak);
	/* silence in: it must come to rest, exactly */
	for (n = 0; n < 48000L * 3L; n++) {
		const int32_t y = mono(r, 0);

		if (n >= 48000L * 2L && abs(y) > tail_peak) tail_peak = abs(y);
	}
	CHECK(tail_peak <= 2,
	      "2 s after the input stops the output has come to rest within 2 counts "
	      "of Q23, -132 dBFS: zero at the stored 16-bit width (%d)", tail_peak);
	free(r);

	/* broadband level: a lowpass may only remove, apart from its 2 dB peak */
	for (m = 0; m <= ST_FX_MACRO_MAX; m++) {
		double pin = 0.0, pout = 0.0;

		r = rack_new();
		r->mask = ST_FX_BIT(ST_FX_FILTER);
		r->macro[ST_FX_FILTER] = (uint8_t)m;
		for (n = 0; n < 48000; n++) {
			const int32_t x = noise_q23(0.16);
			const int32_t y = mono(r, x);

			if (n >= 4800) {
				pin += (double)x * x;
				pout += (double)y * y;
			}
		}
		if (dB(sqrt(pout / pin)) > worst_bb) worst_bb = dB(sqrt(pout / pin));
		free(r);
	}
	printf("      noise level out/in, loudest position: %+.2f dB\n", worst_bb);
	CHECK(worst_bb < 0.5, "no position makes broadband noise louder (%+.2f dB)", worst_bb);
}

/* ---- DISTORTION -------------------------------------------------------- */

static double dirt_level_db(unsigned m, double in_rms, bool noise, bool st68)
{
	rack_t *r = rack_new();
	static r68_fx_t ref;
	double pin = 0.0, pout = 0.0;
	long n;

	r68_reset(&ref);
	r->mask = ST_FX_BIT(ST_FX_DIRT);
	r->macro[ST_FX_DIRT] = (uint8_t)m;
	for (n = 0; n < 48000; n++) {
		const int32_t x = noise ? prog_q23(in_rms) : sine_q23(in_rms * sqrt(2.0), 440.0, n);
		int32_t y;

		if (st68) {
			int32_t l = x, rr = x;

			if ((n % BLK) == 0) r68_prepare(&ref, FPB, 0u, R68_BIT(R68_DIRT));
			r68_process(&ref, &l, &rr, 0u);
			y = l;
		} else {
			y = mono(r, x);
		}
		if (n >= 4800) {
			pin += (double)x * x;
			pout += (double)y * y;
		}
	}
	free(r);
	return dB(sqrt(pout / pin));
}

/* Inharmonic power below 6 kHz, dB re the output, for a sine at fbin*10 Hz. */
static double dirt_inharmonic_db(unsigned m, int fbin, double amp, bool st68, double *h3_db,
				 double *h2_db)
{
	static double out[4800];
	rack_t *r = rack_new();
	static r68_fx_t ref;
	double tot = 0.0, inh;
	long n;

	r68_reset(&ref);
	r->mask = ST_FX_BIT(ST_FX_DIRT);
	r->macro[ST_FX_DIRT] = (uint8_t)m;
	for (n = -9600; n < 4800; n++) {
		const int32_t x = sine_q23(amp, (double)fbin * 10.0, n + 9600);
		int32_t y;

		if (st68) {
			int32_t l = x, rr = x;

			if (((n + 9600) % (long)BLK) == 0) r68_prepare(&ref, FPB, 0u, R68_BIT(R68_DIRT));
			r68_process(&ref, &l, &rr, 0u);
			y = l;
		} else {
			y = mono(r, x);
		}
		if (n >= 0) {
			out[n] = (double)y / FS;
			tot += out[n] * out[n];
		}
	}
	tot /= 4800.0;
	inh = band_power(out, 2, 600, fbin, false);
	if (h3_db != NULL) {
		*h3_db = 10.0 * log10(band_power(out, 3 * fbin, 3 * fbin, fbin, true) / tot + 1e-30);
	}
	if (h2_db != NULL) {
		*h2_db = 10.0 * log10(band_power(out, 2 * fbin, 2 * fbin, fbin, true) / tot + 1e-30);
	}
	free(r);
	return 10.0 * log10(inh / tot + 1e-30);
}

static void case_dirt_level(void)
{
	unsigned m;
	double worst_nominal = 0.0, lo = 99.0, hi = -99.0;
	double b18, b6;

	CASE("distortion: it changes the tone, not the level");
	for (m = 0; m <= ST_FX_MACRO_MAX; m++) {
		const double nom = dirt_level_db(m, 0.16, true, false);
		const double quiet = dirt_level_db(m, 0.04, true, false);
		const double loud = dirt_level_db(m, 0.35, true, false);

		if (fabs(nom) > worst_nominal) worst_nominal = fabs(nom);
		if (quiet > hi) hi = quiet;
		if (loud < lo) lo = loud;
	}
	printf("      programme noise at -16 dBFS: out/in within %.2f dB at all 21 positions\n",
	       worst_nominal);
	printf("      at -28 dBFS: at most %+.1f dB;  at -9 dBFS: at least %+.1f dB\n",
	       hi, lo);
	CHECK(worst_nominal < 1.0,
	      "a nominal signal leaves as loud as it arrived, at every position "
	      "(worst %.2f dB)", worst_nominal);
	CHECK(hi < 12.0 && lo > -9.0,
	      "12 dB quieter is lifted at most 12 dB and 7 dB louder held at most "
	      "9 dB: saturation, not a level jump (%+.1f / %+.1f)", hi, lo);

	/* THE BEFORE: st68 on the same kind of input */
	b18 = dirt_level_db(0, 0.089, false, true);     /* sine at -18 dBFS peak */
	b6 = dirt_level_db(0, 0.354, false, true);      /* sine at -6 dBFS peak */
	printf("      st68 on a sine: %+.1f dB at -18 dBFS, %+.1f dB at -6 dBFS\n", b18, b6);
	CHECK(b18 > 12.0 && b6 > 5.0,
	      "BEFORE: st68's distortion was a large level jump (%+.1f / %+.1f dB)", b18, b6);
	printf("      st69, default position, the same two sines: %+.1f dB and %+.1f dB\n",
	       dirt_level_db(ST_FX_MACRO_DEFAULT_DIRT, 0.089, false, false),
	       dirt_level_db(ST_FX_MACRO_DEFAULT_DIRT, 0.354, false, false));
	CHECK(fabs(dirt_level_db(ST_FX_MACRO_DEFAULT_DIRT, 0.089, false, false)) < 3.0 &&
	      fabs(dirt_level_db(ST_FX_MACRO_DEFAULT_DIRT, 0.354, false, false)) < 4.5,
	      "AFTER: the same two sines at the default position move %+.1f / %+.1f dB",
	      dirt_level_db(ST_FX_MACRO_DEFAULT_DIRT, 0.089, false, false),
	      dirt_level_db(ST_FX_MACRO_DEFAULT_DIRT, 0.354, false, false));
}

static void case_dirt_is_harmonic(void)
{
	double h3, h2, a, b, c, before;
	int32_t x, prev = -8388608;
	long nonmono = 0, asym = 0, over = 0;
	unsigned m;

	CASE("distortion: what it adds are harmonics of the input, not noise");
	/* transfer function, sample by sample, at every position */
	for (m = 0; m <= ST_FX_MACRO_MAX; m++) {
		const int32_t drive = st_fx_dirt_drive_q26((uint8_t)m);
		const int32_t trim = st_fx_dirt_trim_q25((uint8_t)m);
		const int32_t ceil_q23 = (trim >> 2) + 2;     /* Q25 -> Q23, + rounding */

		prev = st_fx_shape_dirt(-8388608, drive, trim);
		for (x = -8388608 + 257; x <= 8388607; x += 257) {
			const int32_t y = st_fx_shape_dirt(x, drive, trim);

			if (y < prev) nonmono++;
			if (st_fx_shape_dirt(-x, drive, trim) != -y) asym++;
			if (abs(y) > ceil_q23) over++;
			prev = y;
		}
	}
	CHECK(nonmono == 0, "the transfer curve never goes backwards (%ld)", nonmono);
	CHECK(asym == 0, "f(-x) == -f(x) exactly: no DC and no even harmonics (%ld)", asym);
	CHECK(over == 0, "no output exceeds that position's trim (%ld)", over);

	a = dirt_inharmonic_db(ST_FX_MACRO_DEFAULT_DIRT, 99, 0.5, false, &h3, &h2);
	printf("      default position, 990 Hz at -6 dBFS: 3rd harmonic %.1f dB, 2nd %.1f dB, "
	       "inharmonic below 6 kHz %.1f dB\n", h3, h2, a);
	CHECK(h3 > -30.0, "the 3rd harmonic is there (%.1f dB re the output)", h3);
	CHECK(h2 < -70.0, "the 2nd is not (%.1f dB)", h2);
	CHECK(a < -80.0, "and nothing that is not a harmonic (%.1f dB)", a);

	b = dirt_inharmonic_db(ST_FX_MACRO_DEFAULT_DIRT, 499, 0.5, false, NULL, NULL);
	c = dirt_inharmonic_db(ST_FX_MACRO_MAX, 499, 0.5, false, NULL, NULL);
	before = dirt_inharmonic_db(0, 499, 0.5, true, NULL, NULL);
	printf("      4990 Hz at -6 dBFS, inharmonic below 6 kHz: default %.1f dB, hardest "
	       "%.1f dB;  st68 %.1f dB\n", b, c, before);
	CHECK(before > -30.0,
	      "BEFORE: st68 folded a 5 kHz tone's harmonics back at %.1f dB", before);
	CHECK(b < -45.0, "AFTER, default position: %.1f dB", b);
	CHECK(c < before - 5.0 && c < -27.0,
	      "AFTER, hardest position: %.1f dB, still under st68's fixed setting", c);
	/* the threshold where the pair evaluation starts must not be a cliff */
	CHECK(dirt_inharmonic_db(ST_FX_DIRT_PAIR_FROM - 1u, 499, 0.5, false, NULL, NULL) < -40.0 &&
	      dirt_inharmonic_db(ST_FX_DIRT_PAIR_FROM, 499, 0.5, false, NULL, NULL) < -40.0,
	      "either side of the pair threshold stays under -40 dB");
	CHECK(fabs(dirt_level_db(ST_FX_DIRT_PAIR_FROM - 1u, 0.16, true, false) -
		   dirt_level_db(ST_FX_DIRT_PAIR_FROM, 0.16, true, false)) < 0.6,
	      "and the level does not step across it");
}

static void case_dirt_sweep_and_release(void)
{
	rack_t *r = rack_new();
	const double hz = 110.0, amp = 0.25;
	double y1 = 0.0, y2 = 0.0, worst = 0.0, natural;
	long n = 0, differ = 0;
	int step, blk;

	CASE("distortion: the parameter sweeps without a click, and release is exact");
	r->mask = ST_FX_BIT(ST_FX_DIRT);
	natural = 0.0;
	for (step = 0; step <= 44; step++) {
		r->macro[ST_FX_DIRT] = (uint8_t)((step <= 20) ? step : ((step <= 40) ? 40 - step : 0));
		for (blk = 0; blk < 23; blk++) {
			unsigned k;

			for (k = 0; k < BLK; k++, n++) {
				const double y = (double)mono(r, sine_q23(amp, hz, n)) / FS;

				if (n > 2000) {
					const double d2 = fabs(y - 2.0 * y1 + y2);

					if (d2 > worst) worst = d2;
				}
				y2 = y1;
				y1 = y;
			}
		}
	}
	/* The curve itself bends a sine, so the yardstick is the same sweep
	 * with each position HELD (no step inside the measurement). */
	{
		unsigned m;

		for (m = 0; m <= ST_FX_MACRO_MAX; m++) {
			rack_t *q = rack_new();
			double a1 = 0.0, a2 = 0.0;
			long i;

			q->mask = ST_FX_BIT(ST_FX_DIRT);
			q->macro[ST_FX_DIRT] = (uint8_t)m;
			for (i = 0; i < 9600; i++) {
				const double y = (double)mono(q, sine_q23(amp, hz, i)) / FS;

				if (i > 2000 && fabs(y - 2.0 * a1 + a2) > natural) {
					natural = fabs(y - 2.0 * a1 + a2);
				}
				a2 = a1;
				a1 = y;
			}
			free(q);
		}
	}
	printf("      sweep roughness %.2e vs %.2e for the positions held still\n", worst,
	       natural);
	CHECK(worst < natural * 1.5,
	      "stepping the drive adds no discontinuity beyond the curve's own "
	      "(%.2fx)", worst / natural);

	/* release: after the ramp the stage is out of the path entirely */
	r->mask = 0u;
	for (n = 0; n < 4096; n++) {
		const int32_t x = noise_q23(0.2);
		const int32_t y = mono(r, x);

		if (n >= 1024 && y != x) differ++;
	}
	CHECK(differ == 0 && !st_fx_running(&r->fx),
	      "two blocks after release every sample is the input and the rack is "
	      "idle (%ld differ)", differ);
	free(r);
}

/* ---- ECHO -------------------------------------------------------------- */

static void case_echo_timing(void)
{
	static const struct { uint8_t m; uint32_t num, den; } zone[] = {
		{ 0, 3, 4 }, { 4, 3, 4 }, { 5, 1, 2 }, { 9, 1, 2 },
		{ 10, 3, 8 }, { 14, 3, 8 }, { 15, 1, 4 }, { 20, 1, 4 },
	};
	static const uint32_t bpm_q[] = { 60, 66, 88, 94, 120, 132, 174, 200 };
	static const int semis[] = { -12, -7, -2, 0, 2, 7, 12 };
	unsigned z, b, s;
	int bad = 0, unfit = 0;

	CASE("echo: the delay is the division of the beat that is HEARD, and always "
	     "fits the line");
	for (z = 0; z < sizeof(zone) / sizeof(zone[0]); z++) {
		for (b = 0; b < sizeof(bpm_q) / sizeof(bpm_q[0]); b++) {
			for (s = 0; s < sizeof(semis) / sizeof(semis[0]); s++) {
				const uint32_t fpb = 48000u * 60u / bpm_q[b];
				const uint32_t rate = (uint32_t)lrint(65536.0 * pow(2.0, semis[s] / 12.0));
				rack_t *r = rack_new();
				double want;
				uint32_t got;

				r->fpb = fpb;
				r->rate = rate;
				r->mask = ST_FX_BIT(ST_FX_ECHO);
				r->macro[ST_FX_ECHO] = zone[z].m;
				st_fx_prepare(&r->fx, fpb, rate, r->mask, r->macro);
				got = r->fx.e_len;
				/* heard beat = song beat / rate */
				want = (double)fpb * 65536.0 / (double)rate *
				       (double)zone[z].num / (double)zone[z].den;
				while (want > (double)(ST_FX_ECHO_MAX_FRAMES - 1u)) want /= 2.0;
				if (fabs((double)got - want) > 2.0) {
					bad++;
				}
				if (got == 0u || got >= ST_FX_ECHO_MAX_FRAMES) unfit++;
				free(r);
			}
		}
	}
	CHECK(bad == 0, "8 positions x 8 tempos x 7 pitches: every delay within 2 frames "
	      "of division * heard beat, halved until it fits (%d off)", bad);
	CHECK(unfit == 0, "none is zero or reaches the line length (%d)", unfit);
	CHECK(st_fx_echo_frames(10, FPB) == 11525u,
	      "reference song, default position: 3/8 beat = 11525 frames (%u)",
	      st_fx_echo_frames(10, FPB));
	CHECK(st_fx_echo_frames(10, 0u) == 0u, "no tempo: no delay length, the stage stays out");
}

static void case_echo_repeats_the_source(void)
{
	rack_t *r = rack_new();
	static r68_fx_t ref;
	const uint32_t len = st_fx_echo_frames(10, FPB);
	const double fb = 0.18 + 0.5 * 10.0 / 20.0;
	static double e[6];
	long n, dry_differ = 0, ref_dry_energy = 0, in_energy = 0;
	uint32_t pk_at[5] = { 0 };
	int32_t pk[5] = { 0 };
	int k;

	CASE("echo: the source passes untouched and its repeats follow underneath");
	/* (a) the source is never delayed or removed: before any repeat can
	 * arrive, the output IS the input, frame for frame */
	r->mask = ST_FX_BIT(ST_FX_ECHO);
	r68_reset(&ref);
	for (n = 0; n < (long)len; n++) {
		const int32_t x = noise_q23(0.16);
		int32_t l = x, rr = x;

		if ((n % (long)BLK) == 0) r68_prepare(&ref, FPB, 0u, R68_BIT(R68_ECHO));
		r68_process(&ref, &l, &rr, 0u);
		if (n >= 600) {
			ref_dry_energy += (l >> 12) * (long)(l >> 12);
			in_energy += (x >> 12) * (long)(x >> 12);
		}
		if (mono(r, x) != x) dry_differ++;
	}
	CHECK(dry_differ == 0,
	      "for the first %u frames (one delay) the output equals the input exactly "
	      "(%ld differ)", len, dry_differ);
	printf("      st68 over the same frames: output energy %.4f of the input's\n",
	       (double)ref_dry_energy / (double)in_energy);
	CHECK(ref_dry_energy * 1000 < in_energy,
	      "BEFORE: st68 replaced the source with silence for that first delay");
	free(r);

	/* (b) one click in: repeats at exact multiples of the delay, each the
	 * feedback times the one before */
	r = rack_new();
	r->mask = ST_FX_BIT(ST_FX_ECHO);
	memset(e, 0, sizeof(e));
	for (n = 0; n < (long)len * 5 + 3000; n++) {
		/* a 0.8 ms click, after the 576-frame send ramp has opened */
		const int32_t x = (n >= 1000 && n < 1040) ? 6000000 : 0;
		const int32_t y = mono(r, x) - x;                        /* the repeats */
		const long rel = n - 1000;

		for (k = 1; k <= 4; k++) {
			if (rel >= (long)len * k - 20 && rel < (long)len * k + 600) {
				e[k] += (double)y * y;
				if (abs(y) > pk[k]) {
					pk[k] = abs(y);
					pk_at[k] = (uint32_t)(rel - (long)len * k);
				}
			}
		}
	}
	printf("      click at 0: repeat 1 peaks %.3f of the click, %u frames after one delay\n",
	       (double)pk[1] / 6000000.0, pk_at[1]);
	CHECK(pk[1] > 6000000 / 4 && pk_at[1] < 60u,
	      "the first repeat arrives one delay later and is clearly there "
	      "(%.2f of the click)", (double)pk[1] / 6000000.0);
	for (k = 1; k <= 3; k++) {
		const double ratio = sqrt(e[k + 1] / e[k]);

		printf("      repeat %d / repeat %d = %.3f (feedback %.2f)\n", k + 1, k, ratio, fb);
		CHECK(ratio < fb * 1.02 && ratio > fb * 0.80,
		      "each repeat is the feedback times the last, less what the loop's "
		      "filters take (%.3f)", ratio);
	}
	free(r);
}

static void case_echo_bounded_and_rings_out(void)
{
	rack_t *r = rack_new();
	long n, clipped = 0, ghosts = 0;
	double pin = 0.0, pout = 0.0, late = 0.0, early = 0.0;
	int32_t peak_line = 0;
	unsigned i;
	bool idle_at_end, tail_heard;

	CASE("echo: feedback is bounded, release rings out to exact silence, and "
	     "nothing is left behind");
	r->mask = ST_FX_BIT(ST_FX_ECHO);
	r->macro[ST_FX_ECHO] = ST_FX_MACRO_MAX;          /* highest feedback */
	/* 30 s of full-scale noise at the highest feedback */
	for (n = 0; n < 48000L * 30L; n++) {
		const int32_t x = noise_q23(0.5);
		const int32_t y = mono(r, x);

		if (y > 8388607 || y < -8388608) clipped++;
	}
	for (i = 0; i < ST_FX_ECHO_MAX_FRAMES; i++) {
		if (abs(r->fx.echo_line[i]) > peak_line) peak_line = abs(r->fx.echo_line[i]);
	}
	CHECK(clipped == 0, "30 s of -6 dBFS noise at feedback 0.68: output never leaves Q23");
	printf("      delay line peak after that: %d of 32767\n", peak_line);
	free(r);

	/* level with a nominal signal */
	r = rack_new();
	r->mask = ST_FX_BIT(ST_FX_ECHO);
	for (n = 0; n < 48000L * 6L; n++) {
		const int32_t x = noise_q23(0.16);
		const int32_t y = mono(r, x);

		if (n >= 48000L * 2L) {
			pin += (double)x * x;
			pout += (double)y * y;
		}
	}
	printf("      source + repeats vs source, default position: %+.2f dB\n",
	       dB(sqrt(pout / pin)));
	CHECK(dB(sqrt(pout / pin)) > 0.3 && dB(sqrt(pout / pin)) < 2.5,
	      "the repeats add 0.3..2.5 dB to steady noise (%+.2f)", dB(sqrt(pout / pin)));

	/* release: the send closes, the tail is HEARD, then it ends exactly */
	r->mask = 0u;
	for (n = 0; n < 48000L * 8L; n++) {
		const int32_t y = mono(r, 0);

		if (n >= 2000 && n < 2000 + 11525) early += (double)y * y;
		if (n >= 48000L * 7L) late += (double)y * y;
	}
	tail_heard = early > 1e9;
	idle_at_end = !st_fx_running(&r->fx);
	CHECK(tail_heard, "after release the repeats keep sounding (they are not cut)");
	CHECK(late == 0.0 && idle_at_end,
	      "and 7 s later the output is exactly zero and the rack is idle");

	/* nothing sent after release comes back */
	free(r);
	r = rack_new();
	r->mask = ST_FX_BIT(ST_FX_ECHO);
	for (n = 0; n < 4096; n++) (void)mono(r, 0);
	r->mask = 0u;
	for (n = 0; n < 48000L * 2L; n++) {
		const int32_t x = (n >= 2000 && n < 2040) ? 6000000 : 0;

		if (mono(r, x) != x) ghosts++;
	}
	CHECK(ghosts == 0, "a click played AFTER release is not echoed (%ld frames differ)",
	      ghosts);

	/* stale line: ring out, then re-engage on silence */
	r->mask = ST_FX_BIT(ST_FX_ECHO);
	for (n = 0; n < 48000L * 2L; n++) (void)mono(r, noise_q23(0.3));
	r->mask = 0u;
	for (n = 0; n < 48000L * 9L; n++) (void)mono(r, 0);
	CHECK(!st_fx_running(&r->fx), "rung out and idle again");
	r->mask = ST_FX_BIT(ST_FX_ECHO);
	ghosts = 0;
	for (n = 0; n < 48000L; n++) {
		if (mono(r, 0) != 0) ghosts++;
	}
	CHECK(ghosts == 0,
	      "re-engaged on silence: silence -- nothing from the earlier use is in the "
	      "line (%ld)", ghosts);
	free(r);
}

/* Largest sample-to-sample step after a retime, as a multiple of the largest
 * step the same tone makes with the echo left alone. */
static double echo_retime_step(int what)
{
	rack_t *r = rack_new();
	double y1 = 0.0, worst = 0.0;
	long n;

	r->mask = ST_FX_BIT(ST_FX_ECHO);
	for (n = 0; n < 48000L * 3L; n++) {
		double y;

		if (what == 1 && n == 48000L * 2L) r->macro[ST_FX_ECHO] = 15u;   /* 3/8 -> 1/4 */
		if (what == 2 && n == 48000L * 2L) r->rate = (uint32_t)(65536.0 * 1.26);
		y = (double)mono(r, sine_q23(0.4, 110.0, n)) / FS;
		if (n > 48000L + 24000L && fabs(y - y1) > worst) {
			worst = fabs(y - y1);
		}
		y1 = y;
	}
	free(r);
	return worst;
}

static void case_echo_retime(void)
{
	const double still = echo_retime_step(0);
	const double a = echo_retime_step(1) / still, b = echo_retime_step(2) / still;

	CASE("echo: changing the delay (the parameter, or the pitch) does not jump "
	     "the read point");
	printf("      largest step after a retime: parameter %.2fx, pitch %.2fx the "
	       "undisturbed tone's (%.4f)\n", a, b, still);
	CHECK(a < 1.5 && b < 1.5,
	      "a 110 Hz tone in the line stays continuous across both (%.2f, %.2f)", a, b);
}

/* ---- STUTTER ----------------------------------------------------------- */

static int16_t cap16(int32_t l, int32_t r)
{
	return (int16_t)(((l >> 1) + (r >> 1)) >> 8);
}

static void case_stutter_lengths(void)
{
	static const struct { uint8_t m; uint32_t per_beat; } zone[] = {
		{ 0, 2 }, { 2, 2 }, { 3, 3 }, { 6, 4 }, { 8, 4 }, { 9, 6 },
		{ 12, 8 }, { 15, 12 }, { 18, 16 }, { 20, 16 },
	};
	static const uint32_t bpm_q[] = { 60, 88, 94, 120, 140, 174 };
	static const int semis[] = { -12, -5, 0, 5, 12 };
	unsigned z, b, s;
	int bad = 0, unfit = 0;

	CASE("stutter: the fragment is the note division that is HEARD, and always "
	     "fits the capture");
	for (z = 0; z < sizeof(zone) / sizeof(zone[0]); z++) {
		for (b = 0; b < sizeof(bpm_q) / sizeof(bpm_q[0]); b++) {
			for (s = 0; s < sizeof(semis) / sizeof(semis[0]); s++) {
				const uint32_t fpb = 48000u * 60u / bpm_q[b];
				const uint32_t rate = (uint32_t)lrint(65536.0 * pow(2.0, semis[s] / 12.0));
				rack_t *r = rack_new();
				double want;

				r->macro[ST_FX_STUTTER] = zone[z].m;
				st_fx_prepare(&r->fx, fpb, rate, 0u, r->macro);
				want = (double)fpb * 65536.0 / (double)rate / (double)zone[z].per_beat;
				while (want + (double)ST_FX_STUTTER_SPLICE > (double)ST_FX_STUTTER_FRAMES) {
					want /= 2.0;
				}
				if (want < (double)ST_FX_STUTTER_MIN) want = (double)ST_FX_STUTTER_MIN;
				if (fabs((double)r->fx.s_want - want) > 2.0) bad++;
				if (r->fx.s_want + ST_FX_STUTTER_SPLICE > ST_FX_STUTTER_FRAMES ||
				    r->fx.s_want < ST_FX_STUTTER_MIN) {
					unfit++;
				}
				free(r);
			}
		}
	}
	CHECK(bad == 0, "10 positions x 6 tempos x 5 pitches: every fragment within 2 "
	      "frames of its division, halved until it fits (%d off)", bad);
	CHECK(unfit == 0, "all inside the capture and at least %u frames (%d)",
	      ST_FX_STUTTER_MIN, unfit);
	CHECK(st_fx_stutter_frames(ST_FX_MACRO_DEFAULT_STUTTER, FPB) == FPB / 4u,
	      "reference song, default position: a 1/16 note = %u frames", FPB / 4u);
	CHECK(st_fx_stutter_frames(7, 0u) == 0u, "no tempo: no fragment, the stage stays out");
}

static void case_stutter_is_a_retrigger(void)
{
	rack_t *r = rack_new();
	static r68_fx_t ref;
	const uint32_t L = FPB / 4u;                   /* 7683 */
	const uint32_t total = L * 6u;
	int32_t *inl = malloc(sizeof(int32_t) * total), *inr = malloc(sizeof(int32_t) * total);
	long first_differ = 0, rep_wrong = 0, rep_checked = 0, equals_live = 0, lr_differ = 0;
	long silent_run = 0, worst_silent = 0, period_wrong = 0;
	int32_t *out = malloc(sizeof(int32_t) * total);
	long gate_silent = 0;
	uint32_t n;

	CASE("stutter: the first fragment is heard as played, then THAT fragment -- "
	     "its actual samples -- is repeated");
	if (inl == NULL || inr == NULL || out == NULL) {
		printf("FATAL: out of memory\n");
		exit(2);
	}
	r->mask = ST_FX_BIT(ST_FX_STUTTER);
	r68_reset(&ref);
	for (n = 0; n < total; n++) {
		int32_t l, rr, gl, gr;

		/* a source that never repeats itself: every frame is distinct */
		inl[n] = noise_q23(0.2);
		inr[n] = noise_q23(0.2);
		l = inl[n];
		rr = inr[n];
		frame(r, &l, &rr);
		out[n] = l;
		if (l != rr && n >= L) lr_differ++;

		if (n < L) {
			if (l != inl[n] || rr != inr[n]) first_differ++;
		} else {
			const uint32_t i = (n - L) % L;

			if (i >= ST_FX_STUTTER_SPLICE) {
				rep_checked++;
				if (l != (int32_t)cap16(inl[i], inr[i]) * 256) rep_wrong++;
				if (l == inl[n]) equals_live++;
			}
			if (l == 0) {
				silent_run++;
				if (silent_run > worst_silent) worst_silent = silent_run;
			} else {
				silent_run = 0;
			}
			if (n >= 3u * L && out[n] != out[n - L]) period_wrong++;
		}

		/* BEFORE: what st68's "gate" did with the same source */
		gl = inl[n];
		gr = inr[n];
		if ((n % BLK) == 0u) r68_prepare(&ref, FPB, 0u, R68_BIT(R68_GATE));
		r68_process(&ref, &gl, &gr, n);
		if (n >= 2000u && gl == 0 && inl[n] != 0) gate_silent++;
	}
	CHECK(first_differ == 0,
	      "the first %u frames are the live input, bit for bit, in stereo "
	      "(%ld differ)", L, first_differ);
	CHECK(rep_wrong == 0 && rep_checked > 4L * (long)(L - ST_FX_STUTTER_SPLICE) - 8,
	      "every frame of 5 repeats is the captured sample at that position "
	      "(%ld of %ld wrong)", rep_wrong, rep_checked);
	CHECK(equals_live < rep_checked / 100,
	      "and it is NOT the live input, which has moved on (%ld coincidences)",
	      equals_live);
	CHECK(lr_differ == 0, "repeats are the mono capture on both channels");
	CHECK(period_wrong == 0,
	      "the output repeats with a period of exactly one fragment (%ld frames off)",
	      period_wrong);
	CHECK(worst_silent < 8,
	      "it never goes silent: longest run of zero output %ld frames", worst_silent);
	printf("      st68 'gate' on the same source: %ld of %u frames silenced\n",
	       gate_silent, total - 2000u);
	CHECK(gate_silent > (long)(total - 2000u) * 4 / 10,
	      "BEFORE: st68 muted the live signal for about half of every cycle and "
	      "repeated nothing");
	CHECK(r->fx.s_repeats == 4u || r->fx.s_repeats == 5u,
	      "retrigger count after 6 fragment lengths: %u", r->fx.s_repeats);
	free(inl);
	free(inr);
	free(out);
	free(r);
}

static void case_stutter_splice_and_release(void)
{
	rack_t *r = rack_new();
	const uint32_t L = FPB / 4u;
	const double hz = 100.0, amp = 0.5;
	const double natural = amp * 2.0 * M_PI * hz / SR;
	double y1 = 0.0, worst = 0.0;
	long n, after_differ = 0, tap_differ = 0;
	uint32_t i;

	CASE("stutter: retriggers are spliced, release crossfades back to the live "
	     "signal, and a tap shorter than a fragment changes nothing");
	r->mask = ST_FX_BIT(ST_FX_STUTTER);
	for (n = 0; n < (long)L * 5; n++) {
		const double y = (double)mono(r, sine_q23(amp, hz, n)) / FS;

		if (n > 10 && fabs(y - y1) > worst) worst = fabs(y - y1);
		y1 = y;
	}
	printf("      100 Hz tone, 4 retriggers: largest step %.4f (the tone's own %.4f, "
	       "a bare jump up to %.2f)\n", worst, natural, 2.0 * amp);
	CHECK(worst < natural + 2.0 * amp / (double)ST_FX_STUTTER_SPLICE + 0.002,
	      "no retrigger steps more than the splice allows (%.4f)", worst);

	/* release: back to the live signal over the ramp, then exactly live */
	r->mask = 0u;
	worst = 0.0;
	for (i = 0; i < 4096u; i++, n++) {
		const int32_t x = sine_q23(amp, hz, n);
		const int32_t y = mono(r, x);
		const double yd = (double)y / FS;

		if (fabs(yd - y1) > worst) worst = fabs(yd - y1);
		y1 = yd;
		if (i >= ST_FX_ENGAGE_FRAMES + BLK && y != x) after_differ++;
	}
	CHECK(worst < natural + 2.0 * amp / (double)ST_FX_ENGAGE_FRAMES * 1.2 + 0.002,
	      "the release is a crossfade, not a cut (largest step %.4f)", worst);
	CHECK(after_differ == 0 && !st_fx_running(&r->fx),
	      "after it, every sample is the live input and the rack is idle "
	      "(%ld differ)", after_differ);
	free(r);

	/* a tap shorter than one fragment */
	r = rack_new();
	for (n = 0; n < 48000; n++) {
		const int32_t xl = noise_q23(0.2), xr = noise_q23(0.2);
		int32_t l = xl, rr = xr;

		r->mask = (n >= 5000 && n < 5000 + (long)L / 2) ? ST_FX_BIT(ST_FX_STUTTER) : 0u;
		frame(r, &l, &rr);
		if (l != xl || rr != xr) tap_differ++;
	}
	CHECK(tap_differ == 0,
	      "a press released inside the first fragment never altered a sample "
	      "(%ld)", tap_differ);
	free(r);
}

static void case_stutter_roll_and_no_tempo(void)
{
	rack_t *r = rack_new();
	const uint32_t L = FPB / 4u;
	int32_t *src = malloc(sizeof(int32_t) * L * 2u);
	long n, wrong = 0, checked = 0, differ = 0;
	uint32_t pos = 0u, play = L, shorter;

	CASE("stutter: a shorter division mid-hold repeats the start of the same "
	     "capture; with no tempo the stage passes the input");
	if (src == NULL) {
		exit(2);
	}
	r->mask = ST_FX_BIT(ST_FX_STUTTER);
	for (n = 0; n < (long)L * 2; n++) {
		src[n] = noise_q23(0.2);
		(void)mono(r, src[n]);
	}
	/* now ask for 1/32: takes effect at the next retrigger */
	r->macro[ST_FX_STUTTER] = 12u;
	shorter = st_fx_stutter_frames(12u, FPB);
	CHECK(shorter == FPB / 8u, "position 12 is a 1/32 note: %u frames", shorter);
	pos = 0u;
	for (n = 0; n < (long)L * 3; n++) {
		const int32_t y = mono(r, noise_q23(0.2));

		if (pos >= ST_FX_STUTTER_SPLICE) {
			checked++;
			if (y != (int32_t)cap16(src[pos], src[pos]) * 256) wrong++;
		}
		if (++pos >= play) {
			pos = 0u;
			play = shorter;
		}
	}
	CHECK(wrong == 0 && checked > 0,
	      "after the change every repeat is the first %u frames of the original "
	      "capture (%ld of %ld wrong)", shorter, wrong, checked);
	CHECK(r->fx.s_play == shorter && r->fx.s_len == L,
	      "retriggering at %u, capture still %u", r->fx.s_play, r->fx.s_len);
	free(r);
	free(src);

	r = rack_new();
	r->fpb = 0u;
	r->mask = ST_FX_BIT(ST_FX_STUTTER) | ST_FX_BIT(ST_FX_ECHO);
	for (n = 0; n < 20000; n++) {
		const int32_t x = noise_q23(0.2);

		if (mono(r, x) != x) differ++;
	}
	CHECK(differ == 0,
	      "no tempo: stutter and echo both leave the input alone rather than "
	      "invent a grid (%ld differ)", differ);
	free(r);
}

/* ---- the rack as a whole ------------------------------------------------ */

static void case_runs_of_any_length_agree(void)
{
	static int32_t src[2 * BLK], a[2 * BLK], b[2 * BLK];
	static st_fx_t fa, fb;
	long differ = 0, blocks = 0;
	uint8_t mask = 0u, macro[ST_FX_COUNT];
	uint32_t fpb = FPB, rate = ONE, blk;

	CASE("a block split into runs of any lengths, or frame by frame, gives the "
	     "same samples as one call");
	st_fx_reset(&fa);
	st_fx_reset(&fb);
	memcpy(macro, DEF, sizeof(DEF));
	for (blk = 0; blk < 6000u; blk++) {
		uint32_t k, done = 0u;

		if ((rnd16() & 7) == 0) mask = (uint8_t)(rnd16() & 0xF);
		if ((rnd16() & 15) == 0) macro[rnd16() & 3] = (uint8_t)((rnd16() & 0x7fff) % 21);
		if ((rnd16() & 255) == 0) rate = (uint32_t)(32768 + ((rnd16() & 0x7fff) * 3));
		if (blk == 3000u) fpb = 20000u;
		for (k = 0; k < 2u * BLK; k++) {
			src[k] = ((blk & 32u) ? noise_q23(0.02) : noise_q23(0.4));
		}
		memcpy(a, src, sizeof(src));
		memcpy(b, src, sizeof(src));
		st_fx_prepare(&fa, fpb, rate, mask, macro);
		st_fx_prepare(&fb, fpb, rate, mask, macro);
		if (st_fx_running(&fa)) {
			st_fx_process_block(&fa, a, BLK);
		}
		while (done < BLK) {
			uint32_t run = 1u + (uint32_t)(rnd16() & 0x7fff) % 97u;

			if ((blk & 7u) == 0u) run = 1u;        /* frame by frame */
			if (run > BLK - done) run = BLK - done;
			if (st_fx_running(&fb)) {
				st_fx_process_block(&fb, b + 2u * done, run);
			}
			done += run;
		}
		if (memcmp(a, b, sizeof(a)) != 0) differ++;
		blocks++;
	}
	CHECK(differ == 0, "%ld blocks of random buttons, parameters, tempo and pitch: "
	      "%ld differ", blocks, differ);
	CHECK(memcmp(&fa, &fb, sizeof(fa)) == 0, "and the two racks end in the same state");
}

static void case_engage_and_release_are_ramps(void)
{
	static const uint8_t fx[] = { ST_FX_FILTER, ST_FX_DIRT, ST_FX_ECHO, ST_FX_STUTTER };
	const double hz = 100.0, amp = 0.5;
	const double natural = amp * 2.0 * M_PI * hz / SR;
	unsigned e;

	CASE("every effect engages and releases without a step");
	for (e = 0; e < 4u; e++) {
		rack_t *r = rack_new();
		double y1 = 0.0, worst = 0.0;
		long n;

		for (n = 0; n < 48000L * 2L; n++) {
			double y;

			/* on at 0.25 s, off at 1.0 s, on again 6 ms later (mid
			 * ramp), off at 1.5 s */
			r->mask = ((n >= 12000 && n < 48000) || (n >= 48288 && n < 72000))
				  ? ST_FX_BIT(fx[e]) : 0u;
			y = (double)mono(r, sine_q23(amp, hz, n)) / FS;
			if (n > 10 && fabs(y - y1) > worst) worst = fabs(y - y1);
			y1 = y;
		}
		printf("      effect %u: largest step %.4f (the tone's own %.4f)\n", fx[e], worst,
		       natural);
		CHECK(worst < natural * 2.2 + 0.004,
		      "effect %u never steps more than 2.2x the tone's own slope (%.4f)",
		      fx[e], worst);
		free(r);
	}
}

static void case_stutter_feeds_the_others(void)
{
	rack_t *a = rack_new(), *b = rack_new();
	const uint32_t L = FPB / 4u;
	long n, same = 0, total = 0;
	double pa = 0.0, pb = 0.0;

	CASE("signal order: a filter moved while the stutter is held is heard on "
	     "the repeats");
	a->mask = b->mask = ST_FX_BIT(ST_FX_STUTTER) | ST_FX_BIT(ST_FX_FILTER);
	a->macro[ST_FX_FILTER] = b->macro[ST_FX_FILTER] = 0u;
	for (n = 0; n < (long)L * 24; n++) {
		const int32_t x = noise_q23(0.2);
		int32_t ya, yb;

		if (n == (long)L * 2) b->macro[ST_FX_FILTER] = 18u;   /* close b's filter */
		ya = mono(a, x);
		yb = mono(b, x);
		/* 18 positions glide in 18 * 21.3 blocks = 12.8 fragments */
		if (n >= (long)L * 20) {
			total++;
			if (ya == yb) same++;
			pa += (double)ya * ya;
			pb += (double)yb * yb;
		}
	}
	printf("      same capture, filter open vs closed: %+.1f dB\n", dB(sqrt(pb / pa)));
	CHECK(same < total / 50 && dB(sqrt(pb / pa)) < -10.0,
	      "closing the filter during the hold darkens the repeats (%+.1f dB)",
	      dB(sqrt(pb / pa)));
	free(a);
	free(b);
}

static void case_soak(void)
{
	rack_t *r = rack_new();
	long n, bad = 0, differ = 0;
	const long frames = 48000L * 60L * 20L;        /* 20 minutes */

	CASE("20 minutes of random playing: bounded throughout, exact again "
	     "afterwards");
	for (n = 0; n < frames; n++) {
		int32_t l = noise_q23(0.3), rr = noise_q23(0.3);

		if ((n % 4096) == 0) {
			if ((rnd16() & 3) == 0) r->mask = (uint8_t)(rnd16() & 0xF);
			if ((rnd16() & 3) == 0) r->macro[rnd16() & 3] = (uint8_t)((rnd16() & 0x7fff) % 21);
			if ((rnd16() & 63) == 0) {
				r->rate = (uint32_t)lrint(65536.0 * pow(2.0, ((rnd16() & 0x7fff) % 25 - 12) / 12.0));
			}
		}
		frame(r, &l, &rr);
		if (l > 8388607 || l < -8388608 || rr > 8388607 || rr < -8388608) bad++;
	}
	CHECK(bad == 0, "%ld frames: no sample outside Q23 (%ld)", frames, bad);
	CHECK(r->fx.s_fill <= ST_FX_STUTTER_FRAMES && r->fx.e_w < ST_FX_ECHO_MAX_FRAMES &&
	      r->fx.s_pos <= ST_FX_STUTTER_FRAMES && r->fx.e_len < ST_FX_ECHO_MAX_FRAMES,
	      "every buffer index is inside its buffer");
	r->mask = 0u;
	for (n = 0; n < 48000L * 10L; n++) {
		const int32_t x = noise_q23(0.3);

		if (n >= 48000L * 9L && mono(r, x) != x) differ++;
		else if (n < 48000L * 9L) (void)mono(r, x);
	}
	CHECK(differ == 0 && !st_fx_running(&r->fx),
	      "everything released: 9 s later the rack is idle and exact (%ld differ)",
	      differ);
	free(r);
}

static void case_reengage_starts_clean(void)
{
	static const uint8_t fx[] = { ST_FX_FILTER, ST_FX_DIRT };
	unsigned e;

	CASE("a recursive stage released and pressed again starts from nothing, "
	     "not from the last thing it heard");
	for (e = 0; e < 2u; e++) {
		rack_t *used = rack_new(), *fresh = rack_new();
		long n, differ = 0;

		/* a loud low tone, held, then released until the rack is idle */
		used->mask = ST_FX_BIT(fx[e]);
		for (n = 0; n < 94L * BLK; n++) (void)mono(used, sine_q23(0.8, 70.0, n));
		used->mask = 0u;
		for (n = 0; n < 8L * BLK; n++) (void)mono(used, sine_q23(0.8, 70.0, n));
		CHECK(!st_fx_running(&used->fx), "effect %u: idle after release", fx[e]);
		/* both racks are at a block boundary; press both on the same input */
		used->mask = fresh->mask = ST_FX_BIT(fx[e]);
		for (n = 0; n < 4096; n++) {
			const int32_t x = noise_q23(0.05);

			if (mono(used, x) != mono(fresh, x)) differ++;
		}
		CHECK(differ == 0,
		      "effect %u: the re-pressed rack matches one that was never used "
		      "(%ld of 4096 frames differ)", fx[e], differ);
		free(used);
		free(fresh);
	}
}

int main(void)
{
	printf("== FX rack: rendered samples ==\n");
	case_tables_and_memory();
	case_bypass();
	case_filter_response();
	case_filter_sweep_and_stability();
	case_dirt_level();
	case_dirt_is_harmonic();
	case_dirt_sweep_and_release();
	case_echo_timing();
	case_echo_repeats_the_source();
	case_echo_bounded_and_rings_out();
	case_echo_retime();
	case_stutter_lengths();
	case_stutter_is_a_retrigger();
	case_stutter_splice_and_release();
	case_stutter_roll_and_no_tempo();
	case_runs_of_any_length_agree();
	case_engage_and_release_are_ramps();
	case_reengage_starts_clean();
	case_stutter_feeds_the_others();
	case_soak();

	printf("\n");
	if (g_failures != 0) {
		printf("FX GATE FAILED (%d cases, %d checks, %d failures)\n", g_cases, g_checks,
		       g_failures);
		return 1;
	}
	printf("FX GATE PASSED (%d cases, %d checks, 0 failures)\n", g_cases, g_checks);
	printf("NOTE: real st_fx.c, host arithmetic. Levels, spectra and sample equality are\n"
	       "measured; whether it SOUNDS convincing, and what it costs the audio thread on\n"
	       "the device, are not established here.\n");
	return 0;
}
