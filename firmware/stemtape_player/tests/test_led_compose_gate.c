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
	uint32_t dead_at = 0, last_m = 0;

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
		bool is_peak = B[b].light[T2] >= 24u;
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
	CHECK(peaks >= 1u && peak_lvl[0] == ST_LED_FX_TRACK_MAX,
	      "the first repeat is the full effect brightness (%u) whatever the level -- "
	      "the light is ranged on the repeats themselves", peaks ? peak_lvl[0] : 0u);

	for (k = 0; k < peaks; k++) {
		/* which repeat is this flash? the m-th is read off the line m
		 * delays after the burst */
		const double got = (double)peak_blk[k] * N - (double)burst_at * N;
		const uint32_t m = (uint32_t)(got / FX.e_len + 0.5);
		const double expect = (double)m * FX.e_len;
		uint32_t j;
		double best = 0.0;

		if (m == 0u || m <= last_m || fabs(got - expect) > 3.0 * N) {
			on_time = false;
			printf("     flash %u at +%.0f frames is not on a repeat (nearest: "
			       "repeat %u at +%.0f)\n", (unsigned)k, got, (unsigned)m, expect);
		}
		last_m = m;
		/* dimmer as the feedback decays -- to within the 1.5 dB steps
		 * and eight-samples-a-block the level is taken at */
		if (k > 0u && peak_lvl[k] > peak_lvl[k - 1u] + 14u) {
			decreasing = false;
		}
		/* and the AUDIO has a repeat there: the wet signal peaks within
		 * three blocks of the flash */
		for (j = peak_blk[k] - 3u; j <= peak_blk[k] + 3u; j++) {
			if (B[j].wet_rms > best) {
				best = B[j].wet_rms;
			}
		}
		if (best < 1e-5 || B[peak_blk[k] - 12u].wet_rms > best * 0.5) {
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
	CHECK(peaks >= 4u && peak_lvl[0] >= peak_lvl[peaks - 1u] + 60u,
	      "the first flash (%u) is much brighter than the last (%u)", peak_lvl[0],
	      peaks ? peak_lvl[peaks - 1u] : 0u);
	CHECK(on_time, "every flash is within 3 blocks (16 ms) of a repeat's arrival, burst + "
	      "m x the rack's own delay length, each on a later repeat than the last");
	CHECK(with_audio, "and under every flash the rendered audio has a repeat that was "
	      "not there 64 ms before");
	CHECK(decreasing, "no flash is brighter than the one before it: the feedback decaying");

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
			if (B[b].wet_rms < 1e-6 && B[b].light[T2] > 24u) {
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
		const bool rise = B[b].light[T4] == ST_LED_FX_TRACK_MAX && B[b - 1u].light[T4] == 0u;
		const bool trig = B[b].repeats != B[b - 1u].repeats;

		if (B[b].stut_state == ST_FX_STUT_REPEAT) {
			rep_blocks++;
			if (first_rep == 0u) {
				first_rep = b;
			}
			if (B[b].light[T4] == ST_LED_FX_TRACK_MAX) {
				on_blocks++;
			}
			CHECK(B[b].light[T4] == ST_LED_FX_TRACK_MAX || B[b].light[T4] == 0u,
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
	CHECK(first_rep > engage_at + 4u && B[engage_at + 3u].light[T4] == ST_LED_FX_TRACK_MAX &&
	      B[first_rep - 2u].light[T4] == ST_LED_FX_TRACK_MAX,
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

/* THE SHORTEST FRAGMENT. Its retriggers come faster than a light can be seen
 * to flash, so the flash spans 2, 4 or 8 of them -- but it still starts ON a
 * retrigger, and it is still slower for a longer fragment. */
static void case_stutter_at_its_fastest(void)
{
	const uint8_t T4 = ST_LED_TRACK_FIRST + ST_FX_STUTTER;
	const uint32_t engage_at = 40u, total = 700u;
	int32_t io[2u * N];
	uint32_t b, k, rises = 0, aligned = 0, last_rise = 0, retrig = 0, periods = 0;
	double period_sum = 0.0;
	uint32_t group;

	CASE("STUTTER at its shortest fragment: flashes slow enough to see, each starting "
	     "on a retrigger");
	rack_reset();
	MACRO[ST_FX_STUTTER] = ST_FX_MACRO_MAX;
	for (b = 0; b < total; b++) {
		for (k = 0; k < N; k++) {
			const int32_t x = noise_q23(0.3);

			io[2u * k] = x;
			io[2u * k + 1u] = x;
		}
		block(b, io, (b >= engage_at) ? ST_FX_BIT(ST_FX_STUTTER) : 0u, true);
	}
	group = 1u;
	while (group < 8u && FX.s_play * group < ST_FX_VIS_FLASH_MIN) {
		group *= 2u;
	}
	printf("     fragment %u frames (%.1f ms): one flash per %u retriggers = %.0f ms\n",
	       (unsigned)FX.s_play, FX.s_play / 48.0, (unsigned)group,
	       FX.s_play * group / 48.0);
	CHECK(FX.s_play < ST_FX_VIS_FLASH_MIN, "setup: the fragment (%u frames) is shorter than "
	      "a visible flash", (unsigned)FX.s_play);
	for (b = engage_at + 30u; b < total; b++) {
		const bool rise = B[b].light[T4] == ST_LED_FX_TRACK_MAX && B[b - 1u].light[T4] == 0u;

		if (B[b].repeats != B[b - 1u].repeats) {
			retrig += B[b].repeats - B[b - 1u].repeats;
		}
		if (rise) {
			rises++;
			if (B[b].repeats != B[b - 1u].repeats ||
			    B[b - 1u].repeats != B[b - 2u].repeats) {
				aligned++;
			}
			if (last_rise != 0u) {
				period_sum += (double)(b - last_rise);
				periods++;
			}
			last_rise = b;
		}
	}
	CHECK(rises >= 6u && aligned == rises,
	      "every flash starts within one block of a retrigger (%u of %u)", (unsigned)aligned,
	      (unsigned)rises);
	if (periods != 0u) {
		const double period = period_sum / periods * N;

		CHECK(fabs(period - (double)(FX.s_play * group)) <= 0.03 * FX.s_play * group + 64.0,
		      "the flash period is %u retriggers: %.0f frames against %u", (unsigned)group,
		      period, (unsigned)(FX.s_play * group));
		CHECK(period >= ST_FX_VIS_FLASH_MIN - 256.0,
		      "and no shorter than a flash can be seen: %.0f ms", period / 48.0);
	}
	CHECK(retrig >= rises * group - group && retrig <= rises * group + 2u * group,
	      "%u retriggers under %u flashes", (unsigned)retrig, (unsigned)rises);
}

/* A level-following light, checked the same way for the filter and the
 * distortion: it is ranged on the effect's own output, follows its envelope,
 * does not flicker on a steady signal, and sits at the floor in silence. */
static void level_light_case(uint8_t fx, const char *name)
{
	const uint8_t led = (uint8_t)(ST_LED_TRACK_FIRST + fx);
	static double ls[1400], os[1400];
	int32_t io[2u * N];
	uint32_t b, k;
	double ph = 0.0, r, mean = 0.0, var = 0.0, quiet_mean = 0.0;
	uint8_t lo = 255u, hi = 0u;

	/* 1. a 220 Hz tone under a 2 Hz tremolo, 20 dB deep */
	rack_reset();
	for (b = 0; b < 700u; b++) {
		for (k = 0; k < N; k++) {
			const double t = ((double)b * N + k) / 48000.0;
			const double env = 0.02 + 0.18 * (0.5 + 0.5 * sin(2.0 * M_PI * 2.0 * t));
			int32_t x;

			ph += 2.0 * M_PI * 220.0 / 48000.0;
			x = (int32_t)(sin(ph) * env * Q23_ONE);
			io[2u * k] = x;
			io[2u * k + 1u] = x;
		}
		block(b, io, ST_FX_BIT(fx), true);
		ls[b] = B[b].light[led];
		os[b] = 20.0 * log10(B[b].out_rms + 1e-9);
		if (b >= 200u) {
			if (B[b].light[led] < lo) lo = B[b].light[led];
			if (B[b].light[led] > hi) hi = B[b].light[led];
		}
	}
	r = corr(ls + 200, os + 200, 500);
	printf("     %s, tremolo: light %u..%u, correlation with the rendered level %.2f\n", name,
	       lo, hi, r);
	CHECK(r > 0.8, "%s: light against rendered level in dB over 2.7 s of tremolo: "
	      "correlation %.2f", name, r);
	/* The filter's light is ranged on its recent PEAK, so a swell tops out
	 * at the cap. The distortion's (st73) is ranged on its running AVERAGE
	 * -- a driven signal is flattened and sat at the top of a peak window
	 * -- so a slow swell rides above the middle without reaching the cap,
	 * which is kept for a note arriving (see the accent case below). */
	if (fx == ST_FX_DIRT) {
		CHECK(hi >= 160u && (unsigned)(hi - lo) >= 100u,
		      "%s: the swell lifts the light well above the middle and it moves "
		      "through %u levels (%u..%u)", name, hi - lo, lo, hi);
	} else {
		CHECK(hi == ST_LED_FX_TRACK_MAX && (unsigned)(hi - lo) >= 60u,
		      "%s: the swell reaches the full effect brightness and the light moves "
		      "through %u levels (%u..%u)", name, hi - lo, lo, hi);
	}

	/* 2. THE SAME TREMOLO 26 dB QUIETER: the light moves just as far. This
	 * is what st70's fixed -33..-3 dBFS window could not do. */
	rack_reset();
	lo = 255u;
	hi = 0u;
	ph = 0.0;
	for (b = 0; b < 700u; b++) {
		for (k = 0; k < N; k++) {
			const double t = ((double)b * N + k) / 48000.0;
			const double env = 0.001 + 0.009 * (0.5 + 0.5 * sin(2.0 * M_PI * 2.0 * t));
			int32_t x;

			ph += 2.0 * M_PI * 220.0 / 48000.0;
			x = (int32_t)(sin(ph) * env * Q23_ONE);
			io[2u * k] = x;
			io[2u * k + 1u] = x;
		}
		block(b, io, ST_FX_BIT(fx), true);
		if (b >= 200u) {
			if (B[b].light[led] < lo) lo = B[b].light[led];
			if (B[b].light[led] > hi) hi = B[b].light[led];
		}
	}
	printf("     %s, the same 26 dB quieter: light %u..%u\n", name, lo, hi);
	CHECK((fx == ST_FX_DIRT ? hi >= 160u : hi == ST_LED_FX_TRACK_MAX) &&
	      (unsigned)(hi - lo) >= 60u,
	      "%s: a stem 26 dB quieter still moves the light through %u levels (%u..%u)",
	      name, hi - lo, lo, hi);

	/* 3. a steady tone: a steady light, near the top -- not a flicker */
	rack_reset();
	ph = 0.0;
	for (b = 0; b < 500u; b++) {
		for (k = 0; k < N; k++) {
			int32_t x;

			ph += 2.0 * M_PI * 220.0 / 48000.0;
			x = (int32_t)(sin(ph) * 0.1 * Q23_ONE);
			io[2u * k] = x;
			io[2u * k + 1u] = x;
		}
		block(b, io, ST_FX_BIT(fx), true);
		if (b >= 200u) {
			mean += B[b].light[led];
		}
	}
	mean /= 300.0;
	for (b = 200u; b < 500u; b++) {
		var += (B[b].light[led] - mean) * (B[b].light[led] - mean);
	}
	var = sqrt(var / 300.0);
	printf("     %s, steady tone: light %.0f, deviation %.1f\n", name, mean, var);
	/* The deviation bound is one step of the rack's level at the top of the
	 * squared light map (st73): 255 against 231. */
	if (fx == ST_FX_DIRT) {
		const double mid = ST_LED_FX_FLOOR + (ST_LED_FX_TRACK_MAX - ST_LED_FX_FLOOR) / 4.0;

		CHECK(mean >= mid - 30.0 && mean <= mid + 30.0 && var <= 16.0,
		      "%s: a steady signal is a steady light in the MIDDLE of the range "
		      "(mean %.0f, want about %.0f, deviation %.1f) -- the top is for a note "
		      "arriving", name, mean, mid, var);
	} else {
		CHECK(mean >= ST_LED_FX_TRACK_MAX - 30.0 && var <= 16.0,
		      "%s: a steady signal is a steady light near the top (mean %.0f, "
		      "deviation %.1f) -- no flicker the sound does not have", name, mean,
		      var);
	}

	/* 4. then silence, still engaged: the floor */
	for (b = 500u; b < 800u; b++) {
		memset(io, 0, sizeof(io));
		block(b, io, ST_FX_BIT(fx), true);
		if (b >= 700u) {
			quiet_mean += B[b].light[led];
		}
	}
	CHECK(quiet_mean / 100.0 <= ST_LED_FX_FLOOR + 0.5 &&
	      quiet_mean / 100.0 >= ST_LED_FX_FLOOR - 0.5,
	      "%s: silent but engaged: the floor (%.0f), neither dark nor lit", name,
	      quiet_mean / 100.0);
}

static void case_filter_light_follows_the_filtered_signal(void)
{
	const uint8_t T1 = ST_LED_TRACK_FIRST + ST_FX_FILTER;
	int32_t io[2u * N];
	uint32_t b, k;
	double before = 0.0, just_after = 0.0, later = 0.0;

	CASE("FILTER: the light is the filtered signal -- it follows the envelope at any "
	     "level, and closing the filter is seen at once");
	level_light_case(ST_FX_FILTER, "filter");

	/* THE SWEEP: noise, the filter wide open, then the parameter taken to
	 * the other end. The rack glides it there at the rate a held Volume
	 * button does (one step per 114 ms: 2.3 s end to end). */
	rack_reset();
	MACRO[ST_FX_FILTER] = 0u;
	for (b = 0; b < 2390u; b++) {
		if (b == 400u) {
			MACRO[ST_FX_FILTER] = ST_FX_MACRO_MAX;
		}
		for (k = 0; k < N; k++) {
			const int32_t x = noise_q23(0.25);

			io[2u * k] = x;
			io[2u * k + 1u] = x;
		}
		block(b, io, ST_FX_BIT(ST_FX_FILTER), true);
		if (b >= 300u && b < 400u) before += B[b].light[T1];
		if (b >= 830u && b < 930u) just_after += B[b].light[T1];
		if (b >= 2290u) later += B[b].light[T1];
	}
	before /= 100.0;
	just_after /= 100.0;
	later /= 100.0;
	printf("     filter swept shut over 2.3 s: output %.4f -> %.4f rms; light %.0f before, "
	       "%.0f as the sweep ends, %.0f eight seconds later\n", B[390].out_rms,
	       B[900].out_rms, before, just_after, later);
	CHECK(B[900].out_rms < B[390].out_rms * 0.25, "setup: the sweep is audible");
	CHECK(just_after <= before - 40.0,
	      "the light falls with the sound as the filter closes (%.0f -> %.0f)", before,
	      just_after);
	CHECK(later >= just_after + 30.0,
	      "and finds its range again on the filtered signal (%.0f -> %.0f)", just_after,
	      later);
}

static void case_distortion_light_follows_the_driven_signal(void)
{
	CASE("DISTORTION: the light is the driven signal -- it follows the envelope at any "
	     "level and does not flicker on a steady one");
	level_light_case(ST_FX_DIRT, "distortion");
}

/* st73: THE DISTORTION ANSWERS A NOTE ARRIVING. A steady driven tone with a
 * +10 dB accent every 400 ms -- which is what a played part looks like after
 * distortion has flattened it: the level barely changes, the arrivals are
 * all there is. The light must flash on each accent, to half as much again as it
 * rests at, and come back to the middle between them. st72's peak-relative level sat near the top
 * throughout, and the device reported the light as nearly static. */
static void case_distortion_light_answers_an_arriving_note(void)
{
	const uint8_t T3 = ST_LED_TRACK_FIRST + ST_FX_DIRT;
	int32_t io[2u * N];
	uint32_t b, k, accents = 0u, caught = 0u, lo = 255u, hi = 0u, rest_n = 0u;
	uint32_t acc_max = 0u;
	double ph = 0.0, rest_sum = 0.0;

	CASE("DISTORTION (st73): a steady driven tone reads in the middle and each "
	     "arriving note flashes the light well clear of it");
	rack_reset();
	for (b = 0; b < 1100u; b++) {
		/* 75 blocks = 400 ms; the accent is the first 6 blocks (32 ms) */
		const bool accent = b >= 300u && ((b - 300u) % 75u) < 6u;

		for (k = 0; k < N; k++) {
			int32_t x;

			ph += 2.0 * M_PI * 220.0 / 48000.0;
			x = (int32_t)(sin(ph) * (accent ? 0.19 : 0.06) * Q23_ONE);
			io[2u * k] = x;
			io[2u * k + 1u] = x;
		}
		block(b, io, ST_FX_BIT(ST_FX_DIRT), true);
		if (b < 300u) {
			continue;
		}
		if (B[b].light[T3] < lo) lo = B[b].light[T3];
		if (B[b].light[T3] > hi) hi = B[b].light[T3];
		if ((b - 300u) % 75u == 0u) {
			accents++;
		}
		/* the drive flattens a +10 dB accent to 6 or 7 at its output,
		 * so "the cap" is not the claim: half as bright again as it rests is */
		if ((b - 300u) % 75u < 6u && B[b].light[T3] > acc_max) {
			acc_max = B[b].light[T3];
		}
		if ((b - 300u) % 75u == 5u) {
			if (acc_max >= 165u) {
				caught++;
			}
			acc_max = 0u;
		}
		if ((b - 300u) % 75u >= 60u) {
			rest_sum += B[b].light[T3];
			rest_n++;
		}
	}
	printf("     steady tone with a +10 dB accent every 400 ms: light %u..%u, %.0f between "
	       "accents, %u of %u accents flashed\n", (unsigned)lo, (unsigned)hi,
	       rest_sum / rest_n, (unsigned)caught, (unsigned)accents);
	CHECK(accents >= 10u && caught == accents,
	      "%u of %u accents took the light to 165 or more -- half as bright again as it rests", (unsigned)caught,
	      (unsigned)accents);
	CHECK(rest_sum / rest_n <= 150.0 && rest_sum / rest_n >= ST_LED_FX_FLOOR,
	      "between accents the light is back in the middle (%.0f)", rest_sum / rest_n);
	CHECK(hi - lo >= 110u, "the light moves through %u levels (%u..%u)",
	      (unsigned)(hi - lo), (unsigned)lo, (unsigned)hi);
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
			if (B[b].light[ST_LED_S3] == ST_LED_FX_SIDE_MAX) s3_lit++;
			if (B[b].light[ST_LED_S3] == 0u) s3_dark++;
			for (k = 0; k < ST_LED_TRACK_COUNT; k++) {
				if (B[b].light[k] != 0u) t_row_lit++;
			}
		}
	}
	CHECK(s2 / 250.0 > ST_LED_FX_SIDE_FLOOR + 20.0, "S2 shows the filter's level (mean %.0f)",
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
	case_stutter_at_its_fastest();
	case_filter_light_follows_the_filtered_signal();
	case_distortion_light_follows_the_driven_signal();
	case_distortion_light_answers_an_arriving_note();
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
