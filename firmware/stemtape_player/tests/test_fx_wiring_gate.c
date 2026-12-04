/*
 * test_fx_wiring_gate.c -- does the FX rack actually reach the audio?
 *
 * WHY THIS FILE EXISTS. tests/test_fx_gate.c proves the rack's arithmetic and
 * says so in its own last lines; tests/test_fx_ctl.c proves the button
 * grammar, equally standalone. Neither touches the render path. So the rack
 * could have been correct maths sitting in a function nothing called, and
 * both would still have been green.
 *
 * That gap is what this closes. It renders REAL decoded four-stem audio from
 * the frozen fixture through the firmware's own insertion, at both of its
 * scopes, and asserts the rack changes the samples -- and, just as
 * importantly, that it changes NOTHING when no effect is held.
 *
 * WHAT MAKES IT A WIRING GATE RATHER THAN A SECOND DSP TEST. It never asserts
 * a sample value produced by the rack. Every expectation is a property this
 * file measures for itself out of the rendered buffers -- energy above a
 * frequency, exact periodicity, signal persisting after the input stops, or
 * exact equality with the render that had no rack in it.
 *
 * THE INSERTION IS THE FIRMWARE'S OWN since st69: src/st_fx_insert.h is
 * included here and by main.c. What this file still transcribes is the ORDER
 * main.c calls it in (see render()), and the CI step that runs this greps
 * main.c to prove those call sites still exist. A host file cannot call
 * main.c's static render function.
 *
 * Build (from the repo root, which is where the fixture path resolves):
 *   cc -std=c11 -Wall -Wextra -Werror -Ifirmware/stemtape_player/src \
 *      firmware/stemtape_player/src/st_fx.c \
 *      firmware/stemtape_player/src/st_sector_v11.c \
 *      firmware/stemtape_player/src/st_stem_mix.c \
 *      firmware/stemtape_player/tests/test_fx_wiring_gate.c -lm \
 *      -o test_fx_wiring_gate && ./test_fx_wiring_gate
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <math.h>

#include "st_sector_v11.h"
#include "st_stem_mix.h"
#include "st_fx.h"
#include "st_fx_ctl.h"
#include "st_fx_insert.h"

static int g_checks, g_failures;

#define CHECK(cond, fmt, ...)                                                  \
	do {                                                                   \
		g_checks++;                                                    \
		if (!(cond)) {                                                 \
			g_failures++;                                          \
			printf("  FAIL %s:%d: " fmt "\n", __FILE__, __LINE__,  \
			       ##__VA_ARGS__);                                 \
		}                                                              \
	} while (0)

/* ---------------------------------------------------------------------- *
 * The frozen fixture. Same file and same loader the loop-seam gate uses.
 * ---------------------------------------------------------------------- */
static uint8_t *g_fix;
static uint32_t g_fix_sectors, g_fix_frames;

static void load_fixture(void)
{
	const char *path = "handoff/v1.3/binaries/song-sectors-four-stem.bin";
	FILE *f = fopen(path, "rb");
	long sz;

	if (!f) {
		fprintf(stderr, "FATAL: could not open %s (run from the repo root)\n",
			path);
		exit(2);
	}
	fseek(f, 0, SEEK_END);
	sz = ftell(f);
	rewind(f);
	g_fix = malloc((size_t)sz);
	if (!g_fix || fread(g_fix, 1, (size_t)sz, f) != (size_t)sz) {
		fprintf(stderr, "FATAL: short read on %s\n", path);
		exit(2);
	}
	fclose(f);
	g_fix_sectors = (uint32_t)((size_t)sz / ST11_SECTOR_BYTES);
	g_fix_frames = g_fix_sectors * ST11_FRAMES_PER_SECTOR;
	if (g_fix_sectors < 4u) {
		fprintf(stderr, "FATAL: fixture has only %u sectors\n", g_fix_sectors);
		exit(2);
	}
}

/* ---------------------------------------------------------------------- *
 * THE RENDER.
 *
 * WHAT IS REAL: the decode (st_sector_v11.c), the prepared mixer
 * (st_stem_mix.c), the rack (st_fx.c), and -- since st69 -- the insertion
 * itself: st_fx_insert.h is the file main.c's stem_render_run() includes, so
 * what goes into the rack and how it comes back out is the firmware's own
 * arithmetic here, not a copy of it.
 *
 * WHAT IS TRANSCRIBED from stem_render_run() and stem_audio_block(), and
 * pinned against main.c by the workflow's text checks: the ORDER -- prepare
 * once per 256-frame block; per frame decode, mix, PUT; after the run, the
 * rack once, then GET per frame.
 *
 * Master volume and the loop seam are left at unity so nothing but the rack
 * can move a sample. A block is split into runs the way the transport splits
 * it (a sector boundary, a loop wrap), with lengths from g_run_len.
 * ---------------------------------------------------------------------- */
/* Every parameter at its boot default: what the device plays if the player
 * never touches one. */
static const uint8_t k_macro[ST_FX_COUNT] = {
	[ST_FX_FILTER]  = ST_FX_MACRO_DEFAULT_FILTER,
	[ST_FX_ECHO]    = ST_FX_MACRO_DEFAULT_ECHO,
	[ST_FX_DIRT]    = ST_FX_MACRO_DEFAULT_DIRT,
	[ST_FX_STUTTER] = ST_FX_MACRO_DEFAULT_STUTTER,
};

/* What render() hands st_fx_prepare(); a case may point it elsewhere. */
static const uint8_t *g_render_macro = k_macro;
/* Stem gains for the prepared mixer; unity unless a case says otherwise. */
static int32_t g_render_gain[ST11_STEM_COUNT] = { 256, 256, 256, 256 };
/* Run length inside a block: 0 = one run per block, otherwise a repeating
 * pattern seeded from this value. */
static uint32_t g_run_len;
/* When true the rack is NOT run between PUT and GET: the insertion alone. */
static bool g_skip_rack;

#define SCOPE_NONE   0
#define SCOPE_STEM   1
#define SCOPE_GLOBAL 2

static void render(int scope, uint8_t mask, uint32_t target_stem,
		   uint32_t first_frame, uint32_t n,
		   int16_t *out_l, int16_t *out_r, bool silence_input_after,
		   uint32_t silence_from)
{
	static st_fx_t fx;
	static st_fx_ins_t ins;
	st_stem_mix_channel_t ch[ST11_STEM_COUNT];
	st_stem_mix_prepared_t prep;
	uint32_t s, done = 0u, lcg = g_run_len * 2654435761u + 1u;

	for (s = 0; s < ST11_STEM_COUNT; s++) {
		ch[s].gain_q8 = g_render_gain[s];
		ch[s].mute = false;
		ch[s].solo = false;
	}
	st_stem_mix_prepare(ch, &prep);
	st_fx_reset(&fx);

	while (done < n) {
		const uint32_t in_block = done % ST_FX_BLOCK_FRAMES;
		uint32_t run = ST_FX_BLOCK_FRAMES - in_block;
		st_fx_ins_mode_t mode;
		uint32_t k;

		/* ---- stem_audio_block(): the rack, once per block ----------
		 * 120 BPM at 48 kHz, unity pitch. The exact tempo does not
		 * matter to a wiring question, but it must be a real one: with
		 * no tempo the two tempo-locked effects pass their input, and
		 * a gate that tested that path would prove nothing. */
		if (in_block == 0u) {
			st_fx_prepare(&fx, 24000u, ST_FX_RATE_ONE, mask, g_render_macro);
		}
		if (g_run_len != 0u) {
			lcg = lcg * 1664525u + 1013904223u;
			run = 1u + (lcg >> 16) % g_run_len;
			if (run > ST_FX_BLOCK_FRAMES - in_block) {
				run = ST_FX_BLOCK_FRAMES - in_block;
			}
		}
		if (run > n - done) {
			run = n - done;
		}

		/* ---- stem_render_run() ------------------------------------ */
		mode = st_fx_ins_mode(st_fx_running(&fx), scope == SCOPE_STEM,
				      scope == SCOPE_GLOBAL, run);
		for (k = 0; k < run; k++) {
			/* THE FIXTURE READ WRAPS. The frozen fixture is 43
			 * sectors -- 14,620 frames, about 0.3 s -- shorter than
			 * a beat, so it is read modulo its length. The wrap
			 * puts one waveform discontinuity per lap into the
			 * material; that is irrelevant to whether the rack is
			 * in the path, and this file makes no seam claims. */
			const uint32_t f = first_frame + done + k;
			const uint32_t src = f % g_fix_frames;
			const uint32_t sec = src / ST11_FRAMES_PER_SECTOR;
			const uint32_t fis = src % ST11_FRAMES_PER_SECTOR;
			st11_audio_frame_t frame;
			int16_t stem_l, stem_r;

			st11_sector_decode_frame(g_fix + (size_t)sec * ST11_SECTOR_BYTES,
						 fis, &frame);

			/* For the echo test: cut the source dead partway
			 * through, so anything still audible afterwards came
			 * from the rack. */
			if (silence_input_after && done + k >= silence_from) {
				memset(frame.stem_l, 0, sizeof(frame.stem_l));
				memset(frame.stem_r, 0, sizeof(frame.stem_r));
			}

			st_stem_mix_frame_prepared_inline(&frame, &prep, &stem_l, &stem_r);

			if (mode == ST_FX_INS_STEM) {
				st_fx_ins_put_stem(&ins, k, frame.stem_l[target_stem],
						    frame.stem_r[target_stem],
						    prep.gain_q8[target_stem], stem_l, stem_r);
			} else if (mode == ST_FX_INS_GLOBAL) {
				st_fx_ins_put_global(&ins, k, stem_l, stem_r);
			} else {
				out_l[done + k] = stem_l;
				out_r[done + k] = stem_r;
			}
		}
		if (mode != ST_FX_INS_OFF) {
			if (!g_skip_rack) {
				st_fx_ins_run(&ins, &fx, run);
			}
			for (k = 0; k < run; k++) {
				if (mode == ST_FX_INS_STEM) {
					st_fx_ins_get_stem(&ins, k, prep.gain_q8[target_stem],
							    &out_l[done + k], &out_r[done + k]);
				} else {
					st_fx_ins_get_global(&ins, k, &out_l[done + k],
							      &out_r[done + k]);
				}
			}
		}
		done += run;
	}
}

/* ---------------------------------------------------------------------- *
 * Properties this file measures for itself. None of these consults st_fx.
 * ---------------------------------------------------------------------- */

/* Crude high-frequency energy: the first difference is a one-pole highpass,
 * so its mean magnitude falls when a lowpass is inserted and does not fall
 * merely because the signal got quieter overall (that is what the companion
 * total-energy figure is for). */
static double hf_energy(const int16_t *x, uint32_t n)
{
	double acc = 0.0;
	uint32_t i;

	for (i = 1; i < n; i++)
		acc += fabs((double)x[i] - (double)x[i - 1]);
	return acc / (double)(n - 1);
}

static double total_energy(const int16_t *x, uint32_t n)
{
	double acc = 0.0;
	uint32_t i;

	for (i = 0; i < n; i++)
		acc += fabs((double)x[i]);
	return acc / (double)n;
}

static uint32_t differing_samples(const int16_t *a, const int16_t *b, uint32_t n)
{
	uint32_t i, d = 0;

	for (i = 0; i < n; i++)
		if (a[i] != b[i])
			d++;
	return d;
}

/* Longest run of exact zeroes -- what a gate closing actually produces, and
 * something ordinary programme material essentially never does for long. */
static uint32_t longest_zero_run(const int16_t *x, uint32_t n)
{
	uint32_t i, run = 0, best = 0;

	for (i = 0; i < n; i++) {
		if (x[i] == 0) {
			run++;
			if (run > best) best = run;
		} else {
			run = 0;
		}
	}
	return best;
}

/* Two seconds at 48 kHz. Four beats at the 120 BPM test tempo, so the
 * 0.375-beat echo repeats many times and the 1/16 gate opens and closes
 * many times inside one buffer. The fixture is looped underneath to fill
 * it (see render()). */
#define N 96000u

static int16_t dry_l[N], dry_r[N], wet_l[N], wet_r[N];

/* ======================================================================
 * 1. NOTHING HELD MUST CHANGE NOTHING. The most important case in the file:
 *    it is the one that protects ordinary playback. If this ever fails, the
 *    rack is colouring audio for people who never opened FX.
 * ====================================================================== */
static void t_bypass_is_bit_exact(void)
{
	printf("\n-- no effect held: both scopes are bit-exact passthrough\n");
	render(SCOPE_NONE, 0, 0, 0, N, dry_l, dry_r, false, 0);

	render(SCOPE_STEM, 0, 0, 0, N, wet_l, wet_r, false, 0);
	CHECK(differing_samples(dry_l, wet_l, N) == 0,
	      "STEM scope with an empty mask altered %u of %u left samples",
	      differing_samples(dry_l, wet_l, N), N);
	CHECK(differing_samples(dry_r, wet_r, N) == 0,
	      "STEM scope with an empty mask altered the right channel");

	render(SCOPE_GLOBAL, 0, 0, 0, N, wet_l, wet_r, false, 0);
	CHECK(differing_samples(dry_l, wet_l, N) == 0,
	      "GLOBAL scope with an empty mask altered %u of %u left samples",
	      differing_samples(dry_l, wet_l, N), N);
	CHECK(differing_samples(dry_r, wet_r, N) == 0,
	      "GLOBAL scope with an empty mask altered the right channel");
	printf("     dry energy %.1f, %u frames of real fixture audio\n",
	       total_energy(dry_l, N), N);
}

/* ======================================================================
 * 2. EACH EFFECT REACHES THE AUDIO, IN BOTH SCOPES. Difference alone would
 *    be satisfied by any bug that merely corrupted samples, so each one is
 *    also checked to move the signal the way its name claims.
 * ====================================================================== */
static void t_filter_reaches_audio(void)
{
	double dry_hf, wet_hf;

	/* The filter three quarters closed (position 16, 452 Hz): the wiring
	 * question is whether the rack's PARAMETER reaches the audio as well
	 * as its on/off, and at the default 1.8 kHz the fixture has too
	 * little above the cutoff for a crude HF measure to be decisive. */
	static const uint8_t closed[ST_FX_COUNT] = {
		[ST_FX_FILTER]  = 16u,
		[ST_FX_ECHO]    = ST_FX_MACRO_DEFAULT_ECHO,
		[ST_FX_DIRT]    = ST_FX_MACRO_DEFAULT_DIRT,
		[ST_FX_STUTTER] = ST_FX_MACRO_DEFAULT_STUTTER,
	};

	printf("\n-- Filter (T1) reaches the audio and removes highs\n");
	render(SCOPE_GLOBAL, 0, 0, 0, N, dry_l, dry_r, false, 0);
	g_render_macro = closed;
	render(SCOPE_GLOBAL, ST_FX_BIT(ST_FX_FILTER), 0, 0, N,
	       wet_l, wet_r, false, 0);
	g_render_macro = k_macro;

	CHECK(differing_samples(dry_l, wet_l, N) > N / 2u,
	      "filter changed only %u of %u samples -- is it in the path?",
	      differing_samples(dry_l, wet_l, N), N);

	dry_hf = hf_energy(dry_l, N);
	wet_hf = hf_energy(wet_l, N);
	CHECK(wet_hf < dry_hf * 0.8,
	      "filter did not remove high frequencies: dry HF %.1f, wet HF %.1f",
	      dry_hf, wet_hf);
	printf("     HF energy %.1f -> %.1f (%.0f%% removed)\n",
	       dry_hf, wet_hf, 100.0 * (1.0 - wet_hf / dry_hf));
}

static void t_stutter_reaches_audio(void)
{
	/* 24000 frames per beat, default position: a 1/16 note, 6000 frames. */
	const uint32_t L = 6000u;
	uint32_t k, first_differ = 0u, not_periodic = 0u, same_as_dry = 0u, counted = 0u;

	printf("\n-- Stutter (T4) reaches the audio and repeats a captured fragment\n");
	render(SCOPE_GLOBAL, 0, 0, 0, N, dry_l, dry_r, false, 0);
	render(SCOPE_GLOBAL, ST_FX_BIT(ST_FX_STUTTER), 0, 0, N,
	       wet_l, wet_r, false, 0);

	for (k = 0; k < L; k++) {
		if (wet_l[k] != dry_l[k] || wet_r[k] != dry_r[k]) first_differ++;
	}
	CHECK(first_differ == 0u,
	      "the first fragment is not the live mix (%u frames differ)", first_differ);
	for (k = 3u * L; k < N; k++) {
		if ((k % L) < 2u * ST_FX_STUTTER_SPLICE) {
			continue;
		}
		counted++;
		if (wet_l[k] != wet_l[k - L]) not_periodic++;
		if (wet_l[k] == dry_l[k]) same_as_dry++;
	}
	CHECK(not_periodic == 0u,
	      "the output does not repeat every fragment (%u of %u frames)",
	      not_periodic, counted);
	CHECK(same_as_dry < counted / 4u,
	      "the output is still the live mix (%u of %u frames) -- is it in the path?",
	      same_as_dry, counted);
	CHECK(longest_zero_run(wet_l, N) < longest_zero_run(dry_l, N) + 64u,
	      "the stutter produced silence the source does not have: it must "
	      "repeat audio, not gate it");
	printf("     %u frames checked: periodic at %u, %u coincide with the live mix\n",
	       counted, L, same_as_dry);
}

static void t_dirt_reaches_audio(void)
{
	double dry_e, wet_e;

	printf("\n-- Distortion (T3) reaches the audio and keeps its level\n");
	render(SCOPE_GLOBAL, 0, 0, 0, N, dry_l, dry_r, false, 0);
	render(SCOPE_GLOBAL, ST_FX_BIT(ST_FX_DIRT), 0, 0, N,
	       wet_l, wet_r, false, 0);

	CHECK(differing_samples(dry_l, wet_l, N) > N / 2u,
	      "distortion changed only %u of %u samples",
	      differing_samples(dry_l, wet_l, N), N);

	dry_e = total_energy(dry_l, N);
	wet_e = total_energy(wet_l, N);
	/* st68 asserted the opposite here -- "adds level" -- because it did:
	 * that was the defect. */
	CHECK(wet_e < dry_e * 1.6 && wet_e > dry_e * 0.5,
	      "distortion moved the level by more than a few dB: dry %.1f, wet %.1f",
	      dry_e, wet_e);
	printf("     mean level %.1f -> %.1f\n", dry_e, wet_e);
}

static void t_echo_reaches_audio(void)
{
	const uint32_t cut = N / 3u;
	double tail_dry, tail_wet;

	printf("\n-- Delay/Echo (T2) reaches the audio and outlives the source\n");
	/* Kill the source a third of the way in. Anything audible after that
	 * point cannot have come from the fixture. */
	render(SCOPE_GLOBAL, 0, 0, 0, N, dry_l, dry_r, true, cut);
	render(SCOPE_GLOBAL, ST_FX_BIT(ST_FX_ECHO), 0, 0, N,
	       wet_l, wet_r, true, cut);

	tail_dry = total_energy(dry_l + cut + 2000u, N - cut - 2000u);
	tail_wet = total_energy(wet_l + cut + 2000u, N - cut - 2000u);

	CHECK(tail_dry == 0.0,
	      "the dry tail is not silent (%.3f) -- the source cut did not work",
	      tail_dry);
	CHECK(tail_wet > 0.0,
	      "echo produced nothing after the source stopped -- is it in the path?");
	printf("     energy after the source stops: dry %.3f, wet %.1f\n",
	       tail_dry, tail_wet);
}

/* ======================================================================
 * 3. THE STEM SCOPE IS A DIFFERENT INSERTION POINT, and must work too. It
 *    touches ONE stem before the mix, so its effect on the mixed output is
 *    real but smaller than the global scope's -- which is itself the check
 *    that it went in where the contract says.
 * ====================================================================== */
static void t_stem_scope_reaches_audio(void)
{
	static const uint8_t closed[ST_FX_COUNT] = {
		[ST_FX_FILTER]  = 16u,
		[ST_FX_ECHO]    = ST_FX_MACRO_DEFAULT_ECHO,
		[ST_FX_DIRT]    = ST_FX_MACRO_DEFAULT_DIRT,
		[ST_FX_STUTTER] = ST_FX_MACRO_DEFAULT_STUTTER,
	};
	double hf_dry, hf_stem, hf_global;
	uint32_t diff_stem;

	printf("\n-- STEM scope reaches the mix through one stem only\n");
	render(SCOPE_NONE, 0, 0, 0, N, dry_l, dry_r, false, 0);
	hf_dry = hf_energy(dry_l, N);

	g_render_macro = closed;
	render(SCOPE_STEM, ST_FX_BIT(ST_FX_FILTER), 0, 0, N,
	       wet_l, wet_r, false, 0);
	diff_stem = differing_samples(dry_l, wet_l, N);
	hf_stem = hf_energy(wet_l, N);
	CHECK(diff_stem > N / 10u,
	      "STEM-scope filter changed only %u of %u samples", diff_stem, N);

	render(SCOPE_GLOBAL, ST_FX_BIT(ST_FX_FILTER), 0, 0, N,
	       wet_l, wet_r, false, 0);
	hf_global = hf_energy(wet_l, N);
	g_render_macro = k_macro;

	/* Filtering one stem of four must take away SOME of the mix's highs,
	 * and filtering the whole mix must take away more. (st68 compared
	 * counts of changed samples, which stopped discriminating once both
	 * renders changed nearly every sample.) */
	CHECK(hf_stem < hf_dry && hf_global < hf_stem,
	      "HF energy dry %.1f, one stem filtered %.1f, whole mix filtered %.1f "
	      "-- the insertion points look swapped or missing",
	      hf_dry, hf_stem, hf_global);
	printf("     HF energy: dry %.1f, one stem filtered %.1f, whole mix %.1f\n",
	       hf_dry, hf_stem, hf_global);
}

/* ======================================================================
 * 4. EACH OF THE FOUR TARGETS IS REACHABLE. One rack, moved -- so pointing
 *    it at a different stem must produce a different result, or the target
 *    index is being ignored.
 * ====================================================================== */
static void t_every_stem_target_is_reachable(void)
{
	uint32_t s;

	printf("\n-- the rack's target actually selects a stem\n");
	render(SCOPE_NONE, 0, 0, 0, N, dry_l, dry_r, false, 0);

	for (s = 0; s < ST11_STEM_COUNT; s++) {
		uint32_t d;

		render(SCOPE_STEM, ST_FX_BIT(ST_FX_FILTER), s, 0, N,
		       wet_l, wet_r, false, 0);
		d = differing_samples(dry_l, wet_l, N);
		CHECK(d > 0, "stem %u as the target changed nothing", s);
		printf("     target stem %u: %u of %u samples changed\n", s, d, N);
	}
}

/* ======================================================================
 * 5. THE GLOBAL INSERTION'S OWN ARITHMETIC IS LOSSLESS. main.c shifts the
 *    mixer's int16 up 8 into the rack's Q23 domain and saturates back. That
 *    round trip must be the identity, or merely opening FX would degrade the
 *    signal before any effect ran. Checked over every int16, not sampled.
 * ====================================================================== */
static void t_global_shift_roundtrip_is_identity(void)
{
	int v;
	int bad = 0;

	printf("\n-- the GLOBAL scope's <<8 / >>8 round trip is the identity\n");
	for (v = INT16_MIN; v <= INT16_MAX; v++) {
		int32_t g = (int32_t)v << 8;

		g >>= 8;
		if (g > INT16_MAX) g = INT16_MAX;
		if (g < INT16_MIN) g = INT16_MIN;
		if ((int16_t)g != (int16_t)v)
			bad++;
	}
	CHECK(bad == 0, "%d of 65536 int16 values do not survive the round trip",
	      bad);
	printf("     all 65536 int16 values survive unchanged\n");
}

/* ======================================================================
 *    A LATCHED EFFECT SURVIVES THE OVERLAY CLOSING, AND ITS RELEASE IS A
 *    RAMP RATHER THAN A STEP.
 *
 *    st_fx_ctl.c's own close path says so in its own words: "Latches and
 *    scope are NOT cleared: latched effects keep sounding in the rack's
 *    last scope, and reopening restores them." bank_service() backs it up,
 *    clearing `momentary` and leaving `latch` standing.
 *
 *    main.c did not honour it. Both insertion flags were computed as
 *    `fx_out.fx_open && scope == ...`, so closing the overlay stopped the
 *    rack being called at all while the latch bit was still set: a latched
 *    effect went from FULL WET to FULLY DRY in one sample, wet[] could
 *    never reach zero so the st48 stale-state reset never fired, and
 *    reopening snapped straight back to full wet. Every toggle of an
 *    ADC-ladder-decoded volume chord was therefore a full-scale step
 *    discontinuity -- heard as a click, and as crackling when the chord
 *    decoded intermittently, on every effect equally.
 *
 *    THIS GATE ALREADY MODELLED THE CONTRACT (`scope == X &&
 *    st_fx_running(&fx)`, see render()), which is exactly why it did not
 *    catch the divergence: the model was right and the production wiring
 *    was not. So this case asserts the CONTROL side of the contract
 *    directly, and the CI step that runs this binary asserts the
 *    production side by reading main.c's own assignment.
 *
 *    Two measurements, neither taken from the code under test:
 *      1. st_fx_ctl, driven through open -> latch -> close, still reports
 *         the latch bit in active_mask after the close.
 *      2. With the mask then dropped to zero, the ENVELOPE of the wet
 *         contribution -- max |wet - dry| per 32-frame window -- decays
 *         across the release rather than vanishing in the first window,
 *         and the rack goes idle after about ST_FX_ENGAGE_FRAMES.
 *
 *    THE ENVELOPE, NOT THE SAMPLE STEP. The first version of this case
 *    measured the largest single-frame change in (wet - dry), and it could
 *    not distinguish anything: a lowpass's contribution IS the high
 *    frequency content it removes, so that difference legitimately swings
 *    at full audio bandwidth on every frame whether the release is ramped
 *    or not. The ramp lives in the ENVELOPE of that difference, so that is
 *    what is measured.
 * ====================================================================== */
static void t_latch_outlives_the_overlay(void)
{
	st_fx_ctl_t ctl;
	st_fx_in_t in;
	st_fx_out_t out;
	st_fx_t fx;
	uint32_t k;
	int32_t worst_held_diff = 0;
	uint32_t settled = 0;
	/* Release envelope: max |wet - dry| per 32-frame window. */
#define REL_WIN   32u
#define REL_NWIN  40u
	int32_t rel_env[REL_NWIN];
	uint32_t rel_seen = 0, release_at = 0, nonzero_wins = 0, w;

	printf("\n-- a latched effect outlives the overlay, and releases on a ramp\n");

	/* ---- 1. the control contract ---- */
	memset(&ctl, 0, sizeof(ctl));
	memset(&in, 0, sizeof(in));

	/* Volume chord down, then both released inside the window: opens. */
	in.now_ms = 100u; in.vol_minus_down = true; in.vol_plus_down = true;
	st_fx_ctl_service(&ctl, &in, &out);
	in.now_ms = 200u; in.vol_minus_down = false; in.vol_plus_down = false;
	st_fx_ctl_service(&ctl, &in, &out);
	CHECK(out.fx_open, "the volume chord did not open the FX overlay");

	/* FUNCTION held, Track 1 tapped once: LATCH the filter. Since st70 the
	 * overlay latches on the dispatcher's word that the tap was single
	 * (fn_tap_mask) -- a second tap would have made it a reverse -- so the
	 * dispatcher's part is played here by setting that bit on the pass
	 * after the release, which is when st_ctl_pass.h delivers it.
	 * test_fx_compose_gate.c runs the two together for real. */
	in.now_ms = 300u; in.function_down = true; in.track_down = 0x1u;
	st_fx_ctl_service(&ctl, &in, &out);
	in.now_ms = 320u; in.track_down = 0u; in.function_down = false;
	st_fx_ctl_service(&ctl, &in, &out);
	in.now_ms = 328u; in.fn_tap_mask = ST_FX_BIT(ST_FX_FILTER);
	st_fx_ctl_service(&ctl, &in, &out);
	in.fn_tap_mask = 0u;
	CHECK((out.latch_mask & ST_FX_BIT(ST_FX_FILTER)) != 0u,
	      "FUNCTION + Track 1 did not latch the filter (latch_mask=0x%02x)",
	      (unsigned)out.latch_mask);

	/* Close the overlay with the same chord. */
	in.now_ms = 500u; in.vol_minus_down = true; in.vol_plus_down = true;
	st_fx_ctl_service(&ctl, &in, &out);
	in.now_ms = 600u; in.vol_minus_down = false; in.vol_plus_down = false;
	st_fx_ctl_service(&ctl, &in, &out);
	CHECK(!out.fx_open, "the volume chord did not close the FX overlay");
	CHECK((out.active_mask & ST_FX_BIT(ST_FX_FILTER)) != 0u,
	      "the latch did not survive the close -- active_mask=0x%02x, so "
	      "st_fx_ctl.c's own \"latched effects keep sounding\" contract is "
	      "broken at the source", (unsigned)out.active_mask);
	printf("     after close: fx_open=%d active_mask=0x%02x\n",
	       (int)out.fx_open, (unsigned)out.active_mask);

	/* ---- 2. the release is a ramp ---- */
	memset(rel_env, 0, sizeof(rel_env));
	st_fx_reset(&fx);
	for (k = 0; k < 4u * ST_FX_ENGAGE_FRAMES; k++) {
		uint32_t src = k % g_fix_frames;
		uint32_t sec = src / ST11_FRAMES_PER_SECTOR;
		uint32_t fis = src % ST11_FRAMES_PER_SECTOR;
		st11_audio_frame_t frame;
		int32_t dry, wet;
		/* Held for the first half, then the mask goes to zero -- which
		 * is precisely what unlatching, or closing the overlay under
		 * the OLD wiring, presented to the rack. */
		const bool held = (k < 2u * ST_FX_ENGAGE_FRAMES);

		st11_sector_decode_frame(g_fix + (size_t)sec * ST11_SECTOR_BYTES,
					  fis, &frame);
		dry = frame.stem_l[0];
		wet = dry;

		if ((k % 256u) == 0u) {
			st_fx_prepare(&fx, 24000u, ST_FX_RATE_ONE,
				       held ? ST_FX_BIT(ST_FX_FILTER) : 0u, k_macro);
		}
		if (st_fx_running(&fx)) {
			int32_t io[2] = { wet, frame.stem_r[0] };

			st_fx_process_block(&fx, io, 1u);
			wet = io[0];
		}

		if (held && k > ST_FX_ENGAGE_FRAMES) {
			int32_t d = wet - dry;

			if (d < 0) d = -d;
			if (d > worst_held_diff) worst_held_diff = d;
		}
		if (!held) {
			int32_t d = wet - dry;
			uint32_t idx;

			if (release_at == 0u) release_at = k;
			if (d < 0) d = -d;
			idx = (k - release_at) / REL_WIN;
			if (idx < REL_NWIN) {
				if (d > rel_env[idx]) rel_env[idx] = d;
				if (idx + 1u > rel_seen) rel_seen = idx + 1u;
			}
			if (settled == 0u && !st_fx_running(&fx)) settled = k;
		}
	}

	CHECK(worst_held_diff > 0,
	      "the latched filter never altered the signal, so this case "
	      "measured nothing");
	CHECK(settled != 0u,
	      "the rack never stopped running after the mask went to zero -- "
	      "st_fx_running() stayed true, so nothing ever released");
	/* THE RAMP, AS AN ENVELOPE. ST_FX_ENGAGE_FRAMES is 576, so at 32
	 * frames per window a correct release spans about 18 windows in which
	 * the wet contribution is still nonzero. A STEP release leaves at most
	 * one -- the coefficient goes straight to zero and every window after
	 * the first reads exactly 0. Requiring a quarter of the ramp's windows
	 * is far above what a step can produce and far below the full 18, so
	 * it cannot be met accidentally and cannot fail on material that
	 * happens to be quiet. */
	for (w = 0; w < rel_seen; w++) {
		if (rel_env[w] != 0) nonzero_wins++;
	}
	CHECK(nonzero_wins * REL_WIN * 4u >= ST_FX_ENGAGE_FRAMES,
	      "the wet contribution was still audible in only %u windows of %u "
	      "frames after the mask cleared -- that is a step, not a %u-frame "
	      "ramp", (unsigned)nonzero_wins, (unsigned)REL_WIN,
	      (unsigned)ST_FX_ENGAGE_FRAMES);
	/* And it must actually finish: a rack that never releases would also
	 * satisfy the bound above. */
	CHECK(settled != 0u && settled - release_at < 2u * ST_FX_ENGAGE_FRAMES,
	      "the rack took %u frames to go idle after the mask cleared, "
	      "against a %u-frame ramp",
	      settled ? (unsigned)(settled - release_at) : 0u,
	      (unsigned)ST_FX_ENGAGE_FRAMES);
	printf("     held wet/dry difference %d; release audible across %u of "
	       "%u windows (%u frames); rack idle %u frames after release\n",
	       (int)worst_held_diff, (unsigned)nonzero_wins, (unsigned)rel_seen,
	       (unsigned)(nonzero_wins * REL_WIN),
	       settled ? (unsigned)(settled - release_at) : 0u);
}

/* ======================================================================
 * st69. THE INSERTION ALONE CHANGES NOTHING. With the rack skipped between
 * PUT and GET, what comes back out must be the mixer's output, bit for bit:
 * for every stem as the target, at unity and at reduced gains, and with the
 * mix driven into the mixer's clamp. That identity is what the stutter's
 * first pass and every engage ramp stand on.
 * ====================================================================== */
static void t_insertion_alone_is_the_identity(void)
{
	static const int32_t gains[3][ST11_STEM_COUNT] = {
		{ 256, 256, 256, 256 }, { 181, 256, 37, 128 }, { 256, 0, 256, 256 },
	};
	uint32_t g, s, clipped = 0u, k;

	printf("\n-- PUT then GET with no rack between them is the mixer's output\n");
	g_skip_rack = true;
	for (g = 0; g < 3u; g++) {
		memcpy(g_render_gain, gains[g], sizeof(g_render_gain));
		render(SCOPE_NONE, 0, 0, 0, N, dry_l, dry_r, false, 0);
		for (k = 0; k < N; k++) {
			if (dry_l[k] == INT16_MAX || dry_l[k] == INT16_MIN) clipped++;
		}
		for (s = 0; s < ST11_STEM_COUNT; s++) {
			/* an effect "held", so the insertion is active */
			render(SCOPE_STEM, ST_FX_BIT(ST_FX_FILTER), s, 0, N, wet_l, wet_r, false, 0);
			CHECK(differing_samples(dry_l, wet_l, N) == 0u &&
			      differing_samples(dry_r, wet_r, N) == 0u,
			      "gain set %u, target stem %u: STEM-scope PUT/GET altered %u samples",
			      g, s, differing_samples(dry_l, wet_l, N));
		}
		render(SCOPE_GLOBAL, ST_FX_BIT(ST_FX_FILTER), 0, 0, N, wet_l, wet_r, false, 0);
		CHECK(differing_samples(dry_l, wet_l, N) == 0u &&
		      differing_samples(dry_r, wet_r, N) == 0u,
		      "gain set %u: GLOBAL-scope PUT/GET altered %u samples", g,
		      differing_samples(dry_l, wet_l, N));
	}
	g_skip_rack = false;
	memcpy(g_render_gain, gains[0], sizeof(g_render_gain));
	printf("     3 gain sets x (4 targets + GLOBAL), %u frames each; %u of the "
	       "reference samples sat on the mixer's clamp\n", N, clipped);
}

/* ======================================================================
 * st69. THE STUTTER'S FIRST PASS, THROUGH THE REAL INSERTION, IS THE DRY MIX.
 * In STEM scope the rack returns the target stem untouched for one fragment;
 * the mix that leaves must then be the mix that would have left with no rack
 * at all -- the other three stems, the fader and the clamp included.
 * ====================================================================== */
static void t_stutter_first_pass_is_the_dry_mix_in_stem_scope(void)
{
	const uint32_t L = 6000u;
	uint32_t s;

	printf("\n-- STEM scope: a stutter's first fragment leaves the mix untouched\n");
	render(SCOPE_NONE, 0, 0, 0, N, dry_l, dry_r, false, 0);
	for (s = 0; s < ST11_STEM_COUNT; s++) {
		uint32_t later;

		render(SCOPE_STEM, ST_FX_BIT(ST_FX_STUTTER), s, 0, N, wet_l, wet_r, false, 0);
		CHECK(differing_samples(dry_l, wet_l, L) == 0u &&
		      differing_samples(dry_r, wet_r, L) == 0u,
		      "target %u: %u of the first %u frames differ from the dry mix", s,
		      differing_samples(dry_l, wet_l, L), L);
		later = differing_samples(dry_l + 2u * L, wet_l + 2u * L, N - 2u * L);
		CHECK(later > (N - 2u * L) / 20u,
		      "target %u: after it, only %u frames differ -- the repeats are not "
		      "reaching the mix", s, later);
	}
}

/* ======================================================================
 * st69. HOW THE TRANSPORT SPLITS A BLOCK INTO RUNS MUST NOT MATTER. A sector
 * boundary or a loop wrap ends a run mid-block; the rack is then called for
 * each piece. The audio must be the same as if the block were one run.
 * ====================================================================== */
static void t_run_boundaries_are_inaudible(void)
{
	static int16_t one_l[N], one_r[N];
	const uint8_t all = ST_FX_BIT(ST_FX_FILTER) | ST_FX_BIT(ST_FX_ECHO) |
			    ST_FX_BIT(ST_FX_DIRT) | ST_FX_BIT(ST_FX_STUTTER);
	static const uint32_t pattern[] = { 1u, 7u, 61u, 200u };
	uint32_t p;

	printf("\n-- splitting a block into runs changes no sample\n");
	g_run_len = 0u;
	render(SCOPE_STEM, all, 2, 0, N, one_l, one_r, false, 0);
	for (p = 0; p < 4u; p++) {
		g_run_len = pattern[p];
		render(SCOPE_STEM, all, 2, 0, N, wet_l, wet_r, false, 0);
		CHECK(differing_samples(one_l, wet_l, N) == 0u &&
		      differing_samples(one_r, wet_r, N) == 0u,
		      "STEM scope, runs of up to %u: %u samples differ", pattern[p],
		      differing_samples(one_l, wet_l, N));
	}
	g_run_len = 0u;
	render(SCOPE_GLOBAL, all, 0, 0, N, one_l, one_r, false, 0);
	g_run_len = 61u;
	render(SCOPE_GLOBAL, all, 0, 0, N, wet_l, wet_r, false, 0);
	CHECK(differing_samples(one_l, wet_l, N) == 0u &&
	      differing_samples(one_r, wet_r, N) == 0u,
	      "GLOBAL scope, runs of up to 61: %u samples differ",
	      differing_samples(one_l, wet_l, N));
	g_run_len = 0u;
}

/* ======================================================================
 * st69. A STEM THE RACK CHANGED GOES BACK INTO THE MIX THE WAY THE MIXER
 * WOULD HAVE MIXED IT. st_fx_insert.h restates the mixer's per-stem
 * arithmetic (the mixer does not expose it). The identity case above cannot
 * see a wrong restatement -- PUT and GET would be wrong together -- so here
 * the target stem is replaced with different audio and the result is compared
 * with the REAL mixer run on a frame carrying that replacement.
 *
 * Exact wherever the original four-stem mix was inside int16; where it had
 * clipped, the remainder is the clipped mix's and the comparison is skipped
 * (and counted).
 * ====================================================================== */
static void t_changed_stem_is_mixed_like_the_mixer(void)
{
	static const int32_t gains[3][ST11_STEM_COUNT] = {
		{ 256, 256, 256, 256 }, { 181, 97, 37, 128 }, { 255, 1, 256, 13 },
	};
	static st_fx_ins_t ins;
	uint32_t g, t, f, wrong = 0u, compared = 0u, skipped = 0u;

	printf("\n-- a processed stem re-enters the mix exactly as the mixer mixes it\n");
	for (g = 0; g < 3u; g++) {
		st_stem_mix_channel_t ch[ST11_STEM_COUNT];
		st_stem_mix_prepared_t prep;

		for (t = 0; t < ST11_STEM_COUNT; t++) {
			ch[t].gain_q8 = gains[g][t];
			ch[t].mute = false;
			ch[t].solo = false;
		}
		st_stem_mix_prepare(ch, &prep);
		for (t = 0; t < ST11_STEM_COUNT; t++) {
			for (f = 0; f < g_fix_frames; f += 3u) {
				const uint32_t sec = f / ST11_FRAMES_PER_SECTOR;
				const uint32_t fis = f % ST11_FRAMES_PER_SECTOR;
				const uint32_t other = (t + 1u) % ST11_STEM_COUNT;
				st11_audio_frame_t frame, swapped;
				int16_t ml, mr, el, er, al, ar;

				st11_sector_decode_frame(g_fix + (size_t)sec * ST11_SECTOR_BYTES,
							 fis, &frame);
				st_stem_mix_frame_prepared_inline(&frame, &prep, &ml, &mr);
				if (ml == INT16_MAX || ml == INT16_MIN || mr == INT16_MAX ||
				    mr == INT16_MIN) {
					skipped++;
					continue;
				}
				/* what the rack "returned": another stem's audio,
				 * negated, so it is unrelated to the dry stem */
				swapped = frame;
				swapped.stem_l[t] = -frame.stem_l[other];
				swapped.stem_r[t] = -frame.stem_r[other];
				st_stem_mix_frame_prepared_inline(&swapped, &prep, &el, &er);

				st_fx_ins_put_stem(&ins, 0u, frame.stem_l[t], frame.stem_r[t],
						    prep.gain_q8[t], ml, mr);
				ins.work[0] = swapped.stem_l[t] * (1 << ST_FX_STEM_SHIFT);
				ins.work[1] = swapped.stem_r[t] * (1 << ST_FX_STEM_SHIFT);
				st_fx_ins_get_stem(&ins, 0u, prep.gain_q8[t], &al, &ar);
				compared++;
				if (al != el || ar != er) wrong++;
			}
		}
	}
	CHECK(wrong == 0u && compared > 10000u,
	      "%u of %u frames differ from the real mixer's result", wrong, compared);
	printf("     %u frames compared across 3 gain sets x 4 targets (%u skipped: the "
	       "dry mix was on the clamp)\n", compared, skipped);
}

int main(void)
{
	printf("== Stem Tape FX PRODUCTION WIRING gate ==\n");
	printf("real four-stem fixture audio, through the firmware's own insertion\n");
	printf("(st_fx_insert.h) at both scopes. Properties are measured here; no\n");
	printf("expected sample is taken from the function under test.\n");

	load_fixture();
	printf("fixture: %u sectors, %u frames\n", g_fix_sectors, g_fix_frames);

	t_bypass_is_bit_exact();
	t_filter_reaches_audio();
	t_stutter_reaches_audio();
	t_dirt_reaches_audio();
	t_echo_reaches_audio();
	t_stem_scope_reaches_audio();
	t_every_stem_target_is_reachable();
	t_global_shift_roundtrip_is_identity();
	t_latch_outlives_the_overlay();
	t_insertion_alone_is_the_identity();
	t_changed_stem_is_mixed_like_the_mixer();
	t_stutter_first_pass_is_the_dry_mix_in_stem_scope();
	t_run_boundaries_are_inaudible();

	printf("\n%d checks, %d failures\n", g_checks, g_failures);
	if (g_failures) {
		printf("FX WIRING GATE FAILED\n");
		return 1;
	}
	printf("FX WIRING GATE PASSED\n");
	printf("NOTE: this proves the rack is IN the audio path and changes it.\n");
	printf("It is still not a listening test.\n");
	return 0;
}
