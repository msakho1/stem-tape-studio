/*
 * test_led_compose_gate.c -- EACH EFFECT'S LIGHT FOLLOWS WHAT THAT EFFECT IS
 * DOING TO THE SOUND (st70).
 *
 * Until st70 every active effect flashed on one shared 1/16-note clock. That
 * was locked to the song, but it said nothing about the effect: an echo's
 * light did not follow its repeats and went out with the button while the
 * tail was still ringing; a stutter's did not move with its retriggers.
 *
 * WHAT IS REAL AND WHAT IS MODELLED.
 *
 *   REAL PRODUCTION CODE, linked unchanged:
 *     st_fx.c          the rack: the four kernels, and st_fx_visual(), the
 *                      once-a-block read of their state that the audio
 *                      thread publishes
 *     st_led_mvp.c     the LED frame decision
 *     st_beat_phase.c  the beat the reverse notch and the chase come from
 *
 *   TRANSCRIBED from main.c (pinned by the wiring check, K-4): the unpacking
 *   of the published word into st_led_inputs_t.
 *
 *   MODELLED: the audio (synthetic bursts, noise and tones, Q23 stereo, in
 *   256-frame blocks), and the LED thread, which here draws once per audio
 *   block (5.3 ms); the device draws every 8 ms from the latest word.
 *
 *   NOT HERE: brightness as an eye sees it, PWM, or whether a pattern reads
 *   well on the panel. Those are hardware questions. What this establishes is
 *   that each light is a function of the RENDERED AUDIO and the rack's real
 *   timing: every claim below compares the LED series against samples the
 *   rack produced or against the rack's own retrigger counter.
 */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "st_beat_phase.h"
#include "st_fx.h"
#include "st_led_mvp.h"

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

#define N        ST_FX_BLOCK_FRAMES
#define FPB      24000u               /* 120 BPM */
#define Q23_ONE  8388607
#define MAXB     2400                 /* 12.8 s of blocks */

static st_fx_t     FX;
static st_fx_vis_t VIS;
static uint8_t     MACRO[ST_FX_COUNT];
static uint32_t    g_seed;

/* what one block left behind */
typedef struct {
	uint8_t  light[ST_LED_COUNT];
	double   in_rms, out_rms, wet_rms;   /* wet = out - in */
	uint32_t repeats;                    /* the rack's retrigger counter */
	uint8_t  stut_state;
	uint8_t  live;
} blk_t;
static blk_t B[MAXB];

static int32_t noise_q23(double amp)
{
	g_seed = g_seed * 1664525u + 1013904223u;
	return (int32_t)(((double)(int32_t)g_seed / 2147483648.0) * amp * Q23_ONE);
}

static void rack_reset(void)
{
	st_fx_reset(&FX);
	memset(&VIS, 0, sizeof(VIS));
	MACRO[ST_FX_FILTER] = 10u;
	MACRO[ST_FX_ECHO] = 10u;
	MACRO[ST_FX_DIRT] = 7u;
	MACRO[ST_FX_STUTTER] = 7u;
	g_seed = 0xC0FFEEu;
}

/* main.c's led_service(), the FX part: the published word into the inputs. */
static void led_inputs_from_word(st_led_inputs_t *in, uint32_t vis)
{
	in->fx_live          = ST_FX_VIS_LIVE(vis);
	in->fx_level_filter  = ST_FX_VIS_FILTER(vis);
	in->fx_level_echo    = ST_FX_VIS_ECHO(vis);
	in->fx_level_dirt    = ST_FX_VIS_DIRT(vis);
	in->fx_stutter_state = ST_FX_VIS_STUT_STATE(vis);
	in->fx_stutter_phase = ST_FX_VIS_STUT_PHASE(vis);
}

/*
 * One audio block through the rack and one LED frame from what it published.
 * `io` holds the dry input on entry. `active` is the overlay's mask; `open`
 * whether the overlay is open (which row the effects are drawn on).
 */
static void block(uint32_t b, int32_t *io, uint8_t active, bool open)
{
	int32_t dry[2u * N];
	st_led_inputs_t in;
	st_led_frame_t f;
	st_beat_timing_t timing;
	double si = 0.0, so = 0.0, sw = 0.0;
	uint32_t vis, k;

	memcpy(dry, io, sizeof(dry));
	st_fx_prepare(&FX, FPB, ST_FX_RATE_ONE, active, MACRO);
	if (st_fx_running(&FX)) {
		st_fx_process_block(&FX, io, N);
	}
	vis = st_fx_visual(&FX, &VIS);

	for (k = 0; k < 2u * N; k++) {
		const double d = (double)dry[k] / Q23_ONE, o = (double)io[k] / Q23_ONE;

		si += d * d;
		so += o * o;
		sw += (o - d) * (o - d);
	}

	memset(&in, 0, sizeof(in));
	in.song_selected = true;
	in.playing = true;
	(void)st_beat_timing_init(&timing, 120u << 8, 0u, 48000u);
	st_beat_pulse(&timing, b * N, &in.beat);
	in.fx_open = open;
	in.fx_momentary = active;
	led_inputs_from_word(&in, vis);
	st_led_mvp_decide(&in, &f);

	memcpy(B[b].light, f.level, sizeof(f.level));
	B[b].in_rms = sqrt(si / (2.0 * N));
	B[b].out_rms = sqrt(so / (2.0 * N));
	B[b].wet_rms = sqrt(sw / (2.0 * N));
	B[b].repeats = FX.s_repeats;
	B[b].stut_state = FX.s_state;
	B[b].live = ST_FX_VIS_LIVE(vis);
}

static double corr(const double *a, const double *b, int n)
{
	double ma = 0, mb = 0, sab = 0, saa = 0, sbb = 0;
	int i;

	for (i = 0; i < n; i++) {
		ma += a[i];
		mb += b[i];
	}
	ma /= n;
	mb /= n;
	for (i = 0; i < n; i++) {
		sab += (a[i] - ma) * (b[i] - mb);
		saa += (a[i] - ma) * (a[i] - ma);
		sbb += (b[i] - mb) * (b[i] - mb);
	}
	return (saa > 0 && sbb > 0) ? sab / sqrt(saa * sbb) : 0.0;
}

/* ======================================================================== */

static void case_echo_flashes_on_its_repeats(void)
{
	const uint8_t T2 = ST_LED_TRACK_FIRST + ST_FX_ECHO;
	const uint32_t burst_at = 60u, release_at = 150u, total = 1400u;
	int32_t io[2u * N];
	uint32_t b, k, len_blocks, peaks = 0, tail_peaks = 0, last_peak = 0, dark_at = 0;
	uint32_t peak_blk[32];
	uint8_t peak_lvl[32];
	bool decreasing = true, on_time = true, with_audio = true;
	uint32_t dead_at = 0;

	CASE("ECHO: one flash per repeat, at the repeat, each dimmer, through the tail, "
	     "then dark");
	rack_reset();
	MACRO[ST_FX_ECHO] = ST_FX_MACRO_MAX;      /* the most feedback: the most repeats */
	for (b = 0; b < total; b++) {
		for (k = 0; k < N; k++) {
			/* one 11 ms burst of noise, then nothing: every later
			 * sound is a repeat */
			const int32_t s = (b >= burst_at && b < burst_at + 2u) ? noise_q23(0.6)
									       : 0;

			io[2u * k] = s;
			io[2u * k + 1u] = s;
		}
		block(b, io, (b < release_at) ? ST_FX_BIT(ST_FX_ECHO) : 0u, true);
		if (dead_at == 0u && b > release_at && B[b].live == 0u) {
			dead_at = b;
		}
	}
	len_blocks = FX.e_len / N;
	printf("     delay %u frames (%u blocks); released at block %u; rack idle at block %u\n",
	       (unsigned)FX.e_len, (unsigned)len_blocks, (unsigned)release_at, (unsigned)dead_at);
	CHECK(FX.e_len >= 20u * N, "setup: the delay (%u frames) is long enough to tell "
	      "repeats apart", (unsigned)FX.e_len);

	/* before the first repeat: engaged, silent line -> the floor, not dark */
	CHECK(B[burst_at - 5u].light[T2] == ST_LED_FX_FLOOR,
	      "engaged with nothing in the line: the floor (%u)", B[burst_at - 5u].light[T2]);

	/* find the flashes: local maxima well above the floor */
	for (b = burst_at + 4u; b + 6u < total && peaks < 32u; b++) {
		bool is_peak = B[b].light[T2] >= 20u;
		int d;

		for (d = -6; d <= 6 && is_peak; d++) {
			if (d == 0) continue;
			if (B[(int)b + d].light[T2] > B[b].light[T2] ||
			    (d < 0 && B[(int)b + d].light[T2] == B[b].light[T2])) {
				is_peak = false;
			}
		}
		if (is_peak) {
			peak_blk[peaks] = b;
			peak_lvl[peaks] = B[b].light[T2];
			peaks++;
		}
	}
	printf("     flashes at blocks:");
	for (k = 0; k < peaks; k++) {
		printf(" %u(%u)", (unsigned)peak_blk[k], peak_lvl[k]);
	}
	printf("\n");
	CHECK(peaks >= 4u, "at least four distinct flashes from one burst (%u)", (unsigned)peaks);

	for (k = 0; k < peaks; k++) {
		/* the k-th repeat is read off the line k+1 delays after the burst */
		const double expect = (double)burst_at * N + (double)(k + 1u) * FX.e_len;
		const double got = (double)peak_blk[k] * N;
		uint32_t wb = peak_blk[k], j;
		double best = 0.0;

		if (fabs(got - expect) > 3.0 * N) {
			on_time = false;
			printf("     flash %u at frame %.0f, repeat %u is at %.0f\n", (unsigned)k,
			       got, (unsigned)(k + 1u), expect);
		}
		if (k > 0u && peak_lvl[k] >= peak_lvl[k - 1u]) {
			decreasing = false;
		}
		/* and the AUDIO has a repeat there: the wet signal peaks within
		 * three blocks of the flash */
		for (j = peak_blk[k] - 3u; j <= peak_blk[k] + 3u; j++) {
			if (B[j].wet_rms > best) {
				best = B[j].wet_rms;
				wb = j;
			}
		}
		(void)wb;
		if (best < 1e-4 || B[peak_blk[k] - 12u].wet_rms > best * 0.5) {
			with_audio = false;
			printf("     flash %u at block %u has no repeat in the audio under it "
			       "(wet %.5f there, %.5f twelve blocks earlier)\n", (unsigned)k,
			       (unsigned)peak_blk[k], best, B[peak_blk[k] - 12u].wet_rms);
		}
		if (peak_blk[k] > release_at) {
			tail_peaks++;
		}
		last_peak = peak_blk[k];
	}
	CHECK(on_time, "every flash is within 3 blocks (16 ms) of its repeat's arrival, "
	      "burst + k x the rack's own delay length");
	CHECK(with_audio, "and under every flash the rendered audio has a repeat that was "
	      "not there 64 ms before");
	CHECK(decreasing, "each flash is dimmer than the one before: the feedback decaying");

	/* between repeats, while engaged: back to the floor */
	if (peaks >= 2u) {
		CHECK(B[peak_blk[0] + len_blocks / 2u].light[T2] <= ST_LED_FX_FLOOR + 16u,
		      "between the first two repeats the light is back at the floor (%u)",
		      B[peak_blk[0] + len_blocks / 2u].light[T2]);
	}

	/* the tail */
	CHECK(dead_at > release_at + len_blocks,
	      "setup: the rack kept ringing for more than one delay after release (%u blocks)",
	      (unsigned)(dead_at - release_at));
	CHECK(tail_peaks >= 1u || last_peak > release_at - len_blocks,
	      "the flashes continue after the button is released (%u in the tail)",
	      (unsigned)tail_peaks);
	for (b = release_at + 1u; b < total; b++) {
		if (B[b].light[T2] != 0u) {
			dark_at = b + 1u;
		}
	}
	CHECK(dark_at > release_at + 2u && dark_at <= dead_at + 1u,
	      "the light is last lit at block %u: after the release (%u), and not after the "
	      "rack went idle (%u)", (unsigned)dark_at, (unsigned)release_at, (unsigned)dead_at);
	for (b = dead_at; b < total; b++) {
		if (B[b].light[T2] != 0u) {
			break;
		}
	}
	CHECK(b == total, "once the tail has decayed the light stays dark");
	{
		/* with the button up the tail has NO floor: silence in the line
		 * is darkness, not "engaged" */
		uint32_t lit_silent = 0;

		for (b = release_at + 40u; b < dead_at; b++) {
			if (B[b].wet_rms < 1e-5 && B[b].light[T2] > 24u) {
				lit_silent++;
			}
		}
		CHECK(lit_silent <= 8u,
		      "in the tail the light is not held up while the echo is silent (%u "
		      "blocks)", (unsigned)lit_silent);
	}
}

static void case_stutter_flashes_on_its_retriggers(void)
{
	const uint8_t T4 = ST_LED_TRACK_FIRST + ST_FX_STUTTER;
	const uint32_t engage_at = 40u, release_at = 640u, total = 760u;
	int32_t io[2u * N];
	uint32_t b, k, rises = 0, retrig = 0, aligned = 0, first_rep = 0, last_rise = 0;
	uint32_t on_blocks = 0, rep_blocks = 0;
	double period_sum = 0.0;
	uint32_t periods = 0;

	CASE("STUTTER: one flash per retrigger, starting at the retrigger");
	rack_reset();
	MACRO[ST_FX_STUTTER] = 0u;                /* the longest fragment */
	for (b = 0; b < total; b++) {
		for (k = 0; k < N; k++) {
			const int32_t s = noise_q23(0.3);

			io[2u * k] = s;
			io[2u * k + 1u] = s;
		}
		block(b, io, (b >= engage_at && b < release_at) ? ST_FX_BIT(ST_FX_STUTTER) : 0u,
		      true);
	}
	printf("     fragment %u frames (%.1f blocks); %u retriggers counted by the rack\n",
	       (unsigned)FX.s_len, (double)FX.s_len / N, (unsigned)B[total - 1u].repeats);
	CHECK(FX.s_len >= 8u * N, "setup: the fragment (%u frames) is long enough to see "
	      "flashes at the block rate", (unsigned)FX.s_len);

	for (b = engage_at + 1u; b < release_at; b++) {
		const bool rise = B[b].light[T4] == ST_LED_FX_MAX && B[b - 1u].light[T4] == 0u;
		const bool trig = B[b].repeats != B[b - 1u].repeats;

		if (B[b].stut_state == ST_FX_STUT_REPEAT) {
			rep_blocks++;
			if (first_rep == 0u) {
				first_rep = b;
			}
			if (B[b].light[T4] == ST_LED_FX_MAX) {
				on_blocks++;
			}
			CHECK(B[b].light[T4] == ST_LED_FX_MAX || B[b].light[T4] == 0u,
			      "block %u: while repeating the light is full or dark (%u)",
			      (unsigned)b, B[b].light[T4]);
		}
		if (trig) {
			retrig++;
		}
		if (rise) {
			rises++;
			/* a retrigger in this block or the one before */
			if (B[b].repeats != B[b - 1u].repeats ||
			    (b >= 2u && B[b - 1u].repeats != B[b - 2u].repeats) ||
			    b == first_rep) {
				aligned++;
			} else {
				printf("     flash at block %u with no retrigger at it\n",
				       (unsigned)b);
			}
			if (last_rise != 0u) {
				period_sum += (double)(b - last_rise);
				periods++;
			}
			last_rise = b;
		}
	}
	CHECK(retrig >= 8u, "setup: the rack retriggered at least 8 times (%u)", (unsigned)retrig);
	CHECK(rises + 1u >= retrig && rises <= retrig + 1u,
	      "one flash per retrigger: %u flashes for %u retriggers", (unsigned)rises,
	      (unsigned)retrig);
	CHECK(aligned == rises, "every flash starts within one block of a retrigger (%u of %u)",
	      (unsigned)aligned, (unsigned)rises);
	if (periods != 0u) {
		const double period = period_sum / periods * N;

		CHECK(fabs(period - (double)FX.s_play) <= 0.02 * FX.s_play + 8.0,
		      "the flash period is the fragment being repeated: %.0f frames against "
		      "%u", period, (unsigned)FX.s_play);
	}
	CHECK(on_blocks * 10u >= rep_blocks * 4u && on_blocks * 10u <= rep_blocks * 6u,
	      "on for half of each fragment (%u of %u blocks)", (unsigned)on_blocks,
	      (unsigned)rep_blocks);
	/* the first pass is heard live: lit throughout, no flash yet */
	CHECK(first_rep > engage_at + 4u && B[engage_at + 3u].light[T4] == ST_LED_FX_MAX &&
	      B[first_rep - 2u].light[T4] == ST_LED_FX_MAX,
	      "during the first, live pass the light is on throughout");
	/* released: the stutter stops, and so does the light */
	for (b = release_at + 12u; b < total; b++) {
		if (B[b].light[T4] != 0u) {
			break;
		}
	}
	CHECK(b == total && B[total - 1u].repeats == B[release_at + 12u].repeats,
	      "after release there are no more retriggers and no more flashes");
}

static void run_steady(uint8_t fx_bit, double amp, bool tone, uint32_t blocks,
		       double *led_mean, double *out_mean, uint8_t led)
{
	int32_t io[2u * N];
	uint32_t b, k;
	static double ph;
	double sl = 0, so = 0;
	uint32_t n = 0;

	for (b = 0; b < blocks; b++) {
		for (k = 0; k < N; k++) {
			int32_t s;

			if (tone) {
				ph += 2.0 * M_PI * 220.0 / 48000.0;
				s = (int32_t)(sin(ph) * amp * Q23_ONE);
			} else {
				s = noise_q23(amp);
			}
			io[2u * k] = s;
			io[2u * k + 1u] = s;
		}
		block(b, io, fx_bit, true);
		if (b >= blocks / 2u) {
			sl += B[b].light[led];
			so += B[b].out_rms;
			n++;
		}
	}
	*led_mean = sl / n;
	*out_mean = so / n;
}

static void case_filter_light_follows_the_filtered_signal(void)
{
	const uint8_t T1 = ST_LED_TRACK_FIRST + ST_FX_FILTER;
	static const uint8_t pos[] = { 0u, 4u, 8u, 12u, 16u, 20u };
	double led[6], out[6];
	unsigned i, inversions = 0;
	double lo = 1e9, hi = 0;
	int32_t io[2u * N];
	uint32_t b, k;

	CASE("FILTER: the light is the filtered signal -- it moves with the parameter "
	     "exactly as the output level does, and falls to the floor in silence");
	for (i = 0; i < 6u; i++) {
		rack_reset();
		MACRO[ST_FX_FILTER] = pos[i];
		run_steady(ST_FX_BIT(ST_FX_FILTER), 0.25, false, 300u, &led[i], &out[i], T1);
		printf("     parameter %2u: output %.4f rms, light %.1f\n", pos[i], out[i], led[i]);
		if (led[i] < lo) lo = led[i];
		if (led[i] > hi) hi = led[i];
	}
	for (i = 0; i + 1u < 6u; i++) {
		/* wherever the audio got clearly louder or quieter, so did the light */
		if (out[i + 1u] > out[i] * 1.25 && led[i + 1u] <= led[i]) inversions++;
		if (out[i + 1u] < out[i] * 0.80 && led[i + 1u] >= led[i]) inversions++;
	}
	CHECK(inversions == 0u, "across the parameter's range the light never moves against "
	      "the rendered level (%u inversions)", inversions);
	CHECK(hi - lo >= 40.0, "and the sweep is visible: %.0f levels between the dimmest and "
	      "brightest position", hi - lo);

	/* the same position, loud then silent */
	rack_reset();
	for (b = 0; b < 400u; b++) {
		for (k = 0; k < N; k++) {
			const int32_t s = (b < 200u) ? noise_q23(0.25) : 0;

			io[2u * k] = s;
			io[2u * k + 1u] = s;
		}
		block(b, io, ST_FX_BIT(ST_FX_FILTER), true);
	}
	CHECK(B[190].light[T1] > ST_LED_FX_FLOOR + 30u, "sounding: well above the floor (%u)",
	      B[190].light[T1]);
	CHECK(B[260].light[T1] == ST_LED_FX_FLOOR,
	      "320 ms into silence, still engaged: the floor (%u)", B[260].light[T1]);
}

static void case_distortion_light_follows_the_driven_signal(void)
{
	const uint8_t T3 = ST_LED_TRACK_FIRST + ST_FX_DIRT;
	static const uint8_t pos[] = { 0u, 5u, 10u, 15u, 20u };
	double led[5], out[5];
	double lseries[600], oseries[600];
	int32_t io[2u * N];
	unsigned i, inversions = 0;
	uint32_t b, k;
	double ph = 0.0, r;

	CASE("DISTORTION: the light is the driven signal -- it rises with the drive on the "
	     "same input, and tracks the input's own envelope");
	for (i = 0; i < 5u; i++) {
		rack_reset();
		MACRO[ST_FX_DIRT] = pos[i];
		run_steady(ST_FX_BIT(ST_FX_DIRT), 0.03, true, 300u, &led[i], &out[i], T3);
		printf("     parameter %2u: output %.4f rms, light %.1f\n", pos[i], out[i], led[i]);
	}
	for (i = 0; i + 1u < 5u; i++) {
		if (out[i + 1u] > out[i] * 1.25 && led[i + 1u] <= led[i]) inversions++;
		if (out[i + 1u] < out[i] * 0.80 && led[i + 1u] >= led[i]) inversions++;
	}
	CHECK(inversions == 0u, "the light never moves against the rendered level (%u)",
	      inversions);
	CHECK(out[4] > out[0] * 2.0 && led[4] >= led[0] + 30.0,
	      "a quiet input driven hard is louder (x%.1f) and visibly brighter (%.0f -> %.0f)",
	      out[4] / out[0], led[0], led[4]);

	/* a 220 Hz tone under a 2 Hz tremolo: the light is the envelope */
	rack_reset();
	for (b = 0; b < 600u; b++) {
		for (k = 0; k < N; k++) {
			const double t = ((double)b * N + k) / 48000.0;
			const double env = 0.02 + 0.2 * (0.5 + 0.5 * sin(2.0 * M_PI * 2.0 * t));
			int32_t s;

			ph += 2.0 * M_PI * 220.0 / 48000.0;
			s = (int32_t)(sin(ph) * env * Q23_ONE);
			io[2u * k] = s;
			io[2u * k + 1u] = s;
		}
		block(b, io, ST_FX_BIT(ST_FX_DIRT), true);
		lseries[b] = B[b].light[T3];
		oseries[b] = 20.0 * log10(B[b].out_rms + 1e-9);
	}
	r = corr(lseries + 100, oseries + 100, 500);
	CHECK(r > 0.8, "light against rendered level in dB over 2.7 s of tremolo: "
	      "correlation %.2f", r);
}

static void case_latched_effects_with_the_overlay_shut(void)
{
	int32_t io[2u * N];
	uint32_t b, k, s3_lit = 0, s3_dark = 0, t_row_lit = 0;
	double s2 = 0;

	CASE("overlay shut, effects still on: S2 carries the tone effects, S3 the time "
	     "effects, and the Track row is the stems' again");
	rack_reset();
	MACRO[ST_FX_STUTTER] = 0u;
	for (b = 0; b < 500u; b++) {
		for (k = 0; k < N; k++) {
			const int32_t s = noise_q23(0.25);

			io[2u * k] = s;
			io[2u * k + 1u] = s;
		}
		block(b, io, ST_FX_BIT(ST_FX_FILTER) | ST_FX_BIT(ST_FX_STUTTER), false);
		if (b >= 250u) {
			s2 += B[b].light[ST_LED_S2];
			if (B[b].light[ST_LED_S3] == ST_LED_FX_MAX) s3_lit++;
			if (B[b].light[ST_LED_S3] == 0u) s3_dark++;
			for (k = 0; k < ST_LED_TRACK_COUNT; k++) {
				if (B[b].light[k] != 0u) t_row_lit++;
			}
		}
	}
	CHECK(s2 / 250.0 > ST_LED_FX_FLOOR + 20.0, "S2 shows the filter's level (mean %.0f)",
	      s2 / 250.0);
	CHECK(s3_lit > 60u && s3_dark > 60u,
	      "S3 flashes with the stutter (%u blocks on, %u off)", (unsigned)s3_lit,
	      (unsigned)s3_dark);
	CHECK(t_row_lit == 0u, "and nothing of the effects is drawn on the Track row (the "
	      "stems' meters were zero here): %u", (unsigned)t_row_lit);
}

/* The lights are a READ. Asking for them changes no sample and no state. */
static void case_the_lights_do_not_touch_the_audio(void)
{
	static int32_t out_a[400u * 2u * N], out_b[400u * 2u * N];
	static st_fx_t fx_a;
	int32_t io[2u * N];
	uint32_t pass, b, k;

	CASE("asking for the lights changes nothing: every sample and the whole rack state "
	     "are bit-identical with and without st_fx_visual()");
	for (pass = 0; pass < 2u; pass++) {
		int32_t *const out = pass ? out_b : out_a;

		rack_reset();
		for (b = 0; b < 400u; b++) {
			const uint8_t active = (b > 20u && b < 300u) ? 0x0Fu : 0u;

			for (k = 0; k < N; k++) {
				const int32_t s = noise_q23(0.2);

				io[2u * k] = s;
				io[2u * k + 1u] = s;
			}
			st_fx_prepare(&FX, FPB, ST_FX_RATE_ONE, active, MACRO);
			if (st_fx_running(&FX)) {
				st_fx_process_block(&FX, io, N);
			}
			if (pass == 1u) {
				(void)st_fx_visual(&FX, &VIS);
			}
			memcpy(out + (size_t)b * 2u * N, io, sizeof(io));
		}
		if (pass == 0u) {
			fx_a = FX;
		}
	}
	CHECK(memcmp(out_a, out_b, sizeof(out_a)) == 0, "all 204,800 output samples identical");
	CHECK(memcmp(&fx_a, &FX, sizeof(FX)) == 0, "the rack's entire state identical");

	/* and an idle rack publishes nothing */
	rack_reset();
	CHECK(st_fx_visual(&FX, &VIS) == 0u, "an idle rack's word is 0");

	/* the level scale: 1.5 dB steps, monotonic, full scale at the top */
	{
		uint8_t prev = 0;
		bool mono = true;
		int32_t x;

		for (x = 1; x > 0 && x <= Q23_ONE; x += (x >> 4) + 1) {
			const uint8_t l = st_fx_vis_level(x);

			if (l < prev) mono = false;
			prev = l;
		}
		CHECK(mono && st_fx_vis_level(0) == 0u &&
		      st_fx_vis_level(Q23_ONE) == ST_FX_VIS_LEVEL_MAX &&
		      st_fx_vis_level(-Q23_ONE) == ST_FX_VIS_LEVEL_MAX &&
		      st_fx_vis_level(Q23_ONE / 2 + 1) == ST_FX_VIS_LEVEL_MAX - 3u &&
		      st_fx_vis_level(Q23_ONE / 4 + 1) == ST_FX_VIS_LEVEL_MAX - 7u &&
		      st_fx_vis_level(INT32_MIN) == ST_FX_VIS_LEVEL_MAX,
		      "st_fx_vis_level: monotonic, 0 for silence, %u at full scale, four steps "
		      "per 6 dB", ST_FX_VIS_LEVEL_MAX);
	}
	CHECK(ST_LED_STUT_IDLE == ST_FX_STUT_IDLE && ST_LED_STUT_FIRST == ST_FX_STUT_FIRST &&
	      ST_LED_STUT_REPEAT == ST_FX_STUT_REPEAT,
	      "the LED module's stutter states are the rack's");
}

int main(void)
{
	printf("== effect lights against the rendered audio ==\n");
	case_echo_flashes_on_its_repeats();
	case_stutter_flashes_on_its_retriggers();
	case_filter_light_follows_the_filtered_signal();
	case_distortion_light_follows_the_driven_signal();
	case_latched_effects_with_the_overlay_shut();
	case_the_lights_do_not_touch_the_audio();

	printf("\n");
	if (g_failures != 0) {
		printf("LED COMPOSITION GATE FAILED (%d cases, %d checks, %d failures)\n", g_cases,
		       g_checks, g_failures);
		return 1;
	}
	printf("LED COMPOSITION GATE PASSED (%d cases, %d checks, 0 failures)\n", g_cases,
	       g_checks);
	printf("NOTE: the real rack and the real LED decision against SYNTHETIC audio. It "
	       "shows each light\n      is a function of rendered audio and real effect "
	       "timing; how it looks is a hardware question.\n");
	return 0;
}
