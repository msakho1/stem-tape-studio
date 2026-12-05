/*
 * scratch_render.c -- LISTEN TO THE SCRATCH (st74). An offline tool, not a
 * gate and not firmware.
 *
 * Three hardware rounds were judged by ear on the device and came back
 * "inaudible", "not vinyl", "a horn". Every one of them had passed its host
 * gates, because a gate can prove a position and cannot hear. This renders
 * what the gates check as AUDIO, so a response model can be listened to
 * before it is flashed.
 *
 * WHAT IS REAL. This file includes the composition rig the gates use
 * (test_reverse_compose_gate.c -> test_transport_gate.c), with two hooks:
 * the tape is real PCM instead of the gates' ramp, and every rendered output
 * frame is handed here. So the audio comes out of:
 *
 *   st_scratch.h      the gesture (rail -> debounce -> command) and the
 *                     audio thread's signed velocity
 *   st_ctl_pass.h     the one control pass, at the firmware's cadence
 *   st_transport.h    the group moving both ways, the turn, the governor,
 *                     what is asked of storage
 *   st_stem_stream.c, st_stem_bufmbox.c, st_planar.c, st_rs_cursor.h
 *                     the heads, the ring, the planar decode and the
 *                     resampler cursor -- the interpolation that is heard
 *
 * WHAT IS NOT. The streamer is the gates' model (the real producer calls,
 * a read cost per fill). The mixer, the FX rack, the DAC and the device's
 * own analogue path are not here: what is written is the four stems summed.
 * And main.c's stem_audio_block() is the gates' TRANSCRIPTION of it, pinned
 * by the wiring check, not the function itself.
 *
 * THE COMPARISON MODELS live here and nowhere else. The firmware contains
 * one response; the others exist so that the same gestures over the same
 * audio can be heard side by side:
 *
 *   playback   no hand at all
 *   st74       the firmware's: st_scr_xport_block(), unmodified -- a held
 *              direction is the song's own rate x 19/16 (1.1875x at pitch 0)
 *   a100/a125/a150
 *              the same direct model at a fixed 1.00x / 1.25x / 1.50x.
 *              a125 is st74's own first draft: the speed at which the
 *              storage governor starts to take part in a held stroke
 *   b          a directional FORCE: the speed builds while the rocker is
 *              held and falls when it is let go
 *   c          the speed of each stroke set from how long the last one
 *              was, so that strokes cover about the same tape
 *   st73       last round's stroke: thrown to 2x, running down to 0.75x.
 *              Built with -DRENDER_ST73 -DST_SCR_USE_SHARED_DEBOUNCE
 *              -DTG_SCR_NO_CENTRED_RING so the gesture timing and the ring
 *              are st73's too. Re-created from the st73 source, not the
 *              st73 binary.
 *
 * THE SOURCE AUDIO is synthesised here -- a drum break, a bass line, chord
 * stabs and a formant-synthesised vocal-like phrase -- because the
 * repository holds no audio and none may be borrowed. It is original, it is
 * transient-rich, and it is NOT a recording of a voice or a record. Real
 * stems can be given instead: --stems a.wav b.wav c.wav d.wav (48 kHz,
 * 16-bit, mono or stereo).
 *
 * Nothing here can tell anyone how it sounds. It makes a file.
 */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RCG_NO_MAIN
#define TG_RENDER_HOOKS
#define TG_SCR_MODEL_FN render_model
#include "st_scratch.h"
static bool render_model(st_scr_xport_t *x, uint32_t cmd, uint32_t normal_q16, uint32_t cap_q16);
#include "test_reverse_compose_gate.c"

#define SR 48000u
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ------------------------------------------------------------ the tape */

static int16_t *AUD[NS];          /* mono per stem */
static uint32_t AUD_FRAMES;
static int      g_solo = -1;

static void tg_tape_frame(uint32_t stem, uint32_t frame, int16_t *l, int16_t *r)
{
	const int16_t v = (frame < AUD_FRAMES) ? AUD[stem][frame] : 0;

	*l = v;
	*r = v;
}

static int16_t *OUT;
static uint32_t OUT_N, OUT_CAP, g_block_frames;

static void out_push(int32_t v)
{
	if (OUT_N < OUT_CAP) {
		OUT[OUT_N++] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
	}
}
static void tg_out_frame(const int32_t *l, const int32_t *r)
{
	int32_t m = 0;
	uint32_t k;

	for (k = 0; k < NS; k++) {
		if (g_solo < 0 || (uint32_t)g_solo == k) {
			m += (l[k] + r[k]) / 2;
		}
	}
	out_push(m);
	g_block_frames++;
}

/* --------------------------------------------------- original test audio */

static uint32_t g_rng = 0x1234567u;
static double frand(void)
{
	g_rng = g_rng * 1664525u + 1013904223u;
	return ((double)(g_rng >> 8) / 8388608.0) - 1.0;
}
static void add(int16_t *buf, uint32_t at, double v)
{
	if (at < AUD_FRAMES) {
		double s = buf[at] + v * 32767.0;

		buf[at] = (int16_t)(s > 32767.0 ? 32767.0 : s < -32768.0 ? -32768.0 : s);
	}
}

#define BPM 96.0
static uint32_t at_beat(double beat)
{
	return (uint32_t)(beat * 60.0 / BPM * SR);
}

static void synth_drums(int16_t *b)
{
	uint32_t bars = (uint32_t)(AUD_FRAMES / (4.0 * 60.0 / BPM * SR)) + 1u, bar, i;
	static const double kick[] = { 0.0, 1.5, 2.25, 2.5 };
	static const double snare[] = { 1.0, 3.0 };

	for (bar = 0; bar < bars; bar++) {
		uint32_t k;

		for (k = 0; k < 4u; k++) {
			const uint32_t t0 = at_beat(bar * 4.0 + kick[k]);
			double ph = 0.0;

			for (i = 0; i < SR / 3u; i++) {
				const double t = (double)i / SR;

				ph += 2.0 * M_PI * (48.0 + 110.0 * exp(-t / 0.028)) / SR;
				add(b, t0 + i, 0.30 * sin(ph) * exp(-t / 0.16) +
						(i < 96u ? 0.10 * frand() : 0.0));
			}
		}
		for (k = 0; k < 2u; k++) {
			const uint32_t t0 = at_beat(bar * 4.0 + snare[k]);
			double lp = 0.0;

			for (i = 0; i < SR / 4u; i++) {
				const double t = (double)i / SR;
				const double n = frand();

				lp += 0.35 * (n - lp);
				add(b, t0 + i, 0.20 * (n - lp) * exp(-t / 0.07) +
						0.12 * sin(2.0 * M_PI * 188.0 * t) * exp(-t / 0.05));
			}
		}
		for (k = 0; k < 8u; k++) {
			/* swung eighths */
			const uint32_t t0 = at_beat(bar * 4.0 + k * 0.5 + ((k & 1u) ? 0.07 : 0.0));
			double prev = 0.0;

			for (i = 0; i < SR / 20u; i++) {
				const double n = frand();

				add(b, t0 + i, 0.07 * (n - prev) * exp(-(double)i / SR / 0.018));
				prev = n;
			}
		}
	}
}

static const double g_roots[4] = { 55.0, 65.41, 49.0, 58.27 };   /* A  C  G  Bb */

static void synth_bass(int16_t *b)
{
	uint32_t beats = (uint32_t)(AUD_FRAMES / (60.0 / BPM * SR)) + 1u, bt, i;
	static const double pat[] = { 0.0, 0.75, 1.5, 2.5, 3.25 };

	for (bt = 0; bt < beats; bt += 4u) {
		uint32_t k;
		const double f = g_roots[(bt / 4u) & 3u];

		for (k = 0; k < 5u; k++) {
			const uint32_t t0 = at_beat(bt + pat[k]);
			const double fk = (k == 3u) ? f * 1.5 : f;

			for (i = 0; i < SR / 3u; i++) {
				const double t = (double)i / SR;
				const double a = (t < 0.004 ? t / 0.004 : 1.0) * exp(-t / 0.22);
				const double p = fmod(fk * t, 1.0);

				add(b, t0 + i, 0.24 * a * (sin(2.0 * M_PI * fk * t) + 0.35 * (2.0 * p - 1.0)));
			}
		}
	}
}

static void synth_keys(int16_t *b)
{
	uint32_t beats = (uint32_t)(AUD_FRAMES / (60.0 / BPM * SR)) + 1u, bt, i;
	static const double stab[] = { 0.5, 1.75, 2.5, 3.5 };
	static const double iv[] = { 1.0, 1.1892, 1.4983, 2.0 };   /* minor chord + octave */

	for (bt = 0; bt < beats; bt += 4u) {
		uint32_t k, n;
		const double f = g_roots[(bt / 4u) & 3u] * 4.0;

		for (k = 0; k < 4u; k++) {
			const uint32_t t0 = at_beat(bt + stab[k]);

			for (i = 0; i < SR / 2u; i++) {
				const double t = (double)i / SR;
				const double a = (t < 0.003 ? t / 0.003 : 1.0) * exp(-t / 0.19);
				double v = 0.0;

				for (n = 0; n < 4u; n++) {
					const double w = 2.0 * M_PI * f * iv[n] * t;

					v += sin(w + 1.4 * exp(-t / 0.08) * sin(2.0 * w));
				}
				add(b, t0 + i, 0.045 * a * v);
			}
		}
	}
}

/* A formant-synthesised, vocal-LIKE phrase: a glottal pulse train through
 * three resonators, with noise for the consonants. Not a voice. */
typedef struct { double f[3]; } vowel_t;
static const vowel_t V_A = { { 800.0, 1200.0, 2500.0 } }, V_E = { { 400.0, 2000.0, 2600.0 } },
		     V_I = { { 300.0, 2300.0, 3000.0 } }, V_O = { { 450.0, 800.0, 2600.0 } };

static void syllable(int16_t *b, uint32_t t0, const vowel_t *v, double dur, double f0a,
		     double f0b, int cons)
{
	const uint32_t n = (uint32_t)(dur * SR), nc = cons ? (uint32_t)(0.035 * SR) : 0u;
	double y1[3] = { 0, 0, 0 }, y2[3] = { 0, 0, 0 }, ph = 0.0, prev = 0.0;
	uint32_t i, k;

	for (i = 0; i < nc; i++) {
		const double nz = frand();

		/* 1 = a plosive burst, 2 = a fricative hiss */
		add(b, t0 + i, (cons == 1 ? 0.22 * exp(-(double)i / SR / 0.008)
					  : 0.10 * sin(M_PI * i / nc)) * (nz - prev));
		prev = nz;
	}
	for (i = 0; i < n; i++) {
		const double t = (double)i / n;
		const double f0 = f0a + (f0b - f0a) * t + 3.0 * sin(2.0 * M_PI * 5.5 * i / SR);
		const double env = (t < 0.06 ? t / 0.06 : t > 0.75 ? (1.0 - t) / 0.25 : 1.0);
		double src, out = 0.0;

		ph += f0 / SR;
		ph -= floor(ph);
		src = (ph < 0.6 ? ph / 0.6 : (1.0 - ph) / 0.4) * 2.0 - 1.0;
		src += 0.03 * frand();
		for (k = 0; k < 3u; k++) {
			const double r = exp(-M_PI * (90.0 + 40.0 * k) / SR);
			const double c = 2.0 * r * cos(2.0 * M_PI * v->f[k] / SR);
			const double y = (1.0 - r) * src + c * y1[k] - r * r * y2[k];

			y2[k] = y1[k];
			y1[k] = y;
			out += y * (k == 0 ? 1.0 : k == 1 ? 0.7 : 0.35);
		}
		add(b, t0 + nc + i, 1.6 * env * out);
	}
}

static void synth_vox(int16_t *b)
{
	uint32_t bars = (uint32_t)(AUD_FRAMES / (4.0 * 60.0 / BPM * SR)) + 1u, bar;

	for (bar = 0; bar < bars; bar++) {
		const double b0 = bar * 4.0;

		if ((bar & 1u) == 0u) {
			syllable(b, at_beat(b0 + 0.0), &V_A, 0.30, 196.0, 220.0, 0);   /* "ah"    */
			syllable(b, at_beat(b0 + 1.0), &V_E, 0.22, 233.0, 196.0, 1);   /* "yeah"  */
			syllable(b, at_beat(b0 + 2.5), &V_O, 0.34, 175.0, 165.0, 1);   /* "go"    */
			syllable(b, at_beat(b0 + 3.5), &V_I, 0.16, 262.0, 247.0, 2);   /* "see"   */
		} else {
			syllable(b, at_beat(b0 + 0.5), &V_E, 0.26, 220.0, 247.0, 2);   /* "fresh" */
			syllable(b, at_beat(b0 + 1.5), &V_A, 0.42, 196.0, 147.0, 1);   /* "dah"   */
			syllable(b, at_beat(b0 + 3.0), &V_O, 0.20, 165.0, 196.0, 0);   /* "oh"    */
		}
	}
}

/* ------------------------------------------------------------------ WAV */

static void wav_write(const char *path, const int16_t *pcm, uint32_t n)
{
	FILE *f = fopen(path, "wb");
	const uint32_t bytes = n * 2u, riff = 36u + bytes, fmt = 16u, sr = SR, br = SR * 2u;
	const uint16_t pcmfmt = 1u, ch = 1u, ba = 2u, bits = 16u;

	if (f == NULL) {
		fprintf(stderr, "cannot write %s\n", path);
		exit(2);
	}
	fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
	fwrite(&fmt, 4, 1, f); fwrite(&pcmfmt, 2, 1, f); fwrite(&ch, 2, 1, f);
	fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f); fwrite(&ba, 2, 1, f); fwrite(&bits, 2, 1, f);
	fwrite("data", 1, 4, f); fwrite(&bytes, 4, 1, f); fwrite(pcm, 2, n, f);
	fclose(f);
}

/* 16-bit PCM, 48 kHz, mono or stereo. Returns frames read into a new buffer. */
static int16_t *wav_read(const char *path, uint32_t *frames)
{
	FILE *f = fopen(path, "rb");
	uint8_t h[12], ck[8];
	uint16_t ch = 1, bits = 16;
	uint32_t sr = SR;

	if (f == NULL || fread(h, 1, 12, f) != 12 || memcmp(h, "RIFF", 4) != 0) {
		fprintf(stderr, "%s: not a WAV file\n", path);
		exit(2);
	}
	while (fread(ck, 1, 8, f) == 8) {
		uint32_t len;

		memcpy(&len, ck + 4, 4);
		if (memcmp(ck, "fmt ", 4) == 0) {
			uint8_t fm[16];

			if (len < 16 || fread(fm, 1, 16, f) != 16) {
				break;
			}
			memcpy(&ch, fm + 2, 2);
			memcpy(&sr, fm + 4, 4);
			memcpy(&bits, fm + 14, 2);
			fseek(f, (long)(len - 16u + (len & 1u)), SEEK_CUR);
		} else if (memcmp(ck, "data", 4) == 0) {
			const uint32_t n = len / (2u * ch);
			int16_t *raw = malloc((size_t)len + 2u), *out = malloc((size_t)n * 2u + 2u);
			uint32_t i;

			if (bits != 16 || sr != SR || ch < 1 || ch > 2) {
				fprintf(stderr, "%s: need 16-bit %u Hz mono or stereo\n", path, SR);
				exit(2);
			}
			if (fread(raw, 1, len, f) != len) {
				break;
			}
			for (i = 0; i < n; i++) {
				out[i] = (ch == 2) ? (int16_t)((raw[2u * i] + raw[2u * i + 1u]) / 2)
						   : raw[i];
			}
			free(raw);
			fclose(f);
			*frames = n;
			return out;
		} else {
			fseek(f, (long)(len + (len & 1u)), SEEK_CUR);
		}
	}
	fprintf(stderr, "%s: no usable data chunk\n", path);
	exit(2);
}

/* ------------------------------------------------- the comparison models */

static const char *g_model = "st74";
static uint32_t    g_stroke_q16;     /* st73's, and model c's, one word of state */
static uint32_t    g_len_now, g_len_prev = 19u;   /* model c: stroke lengths, blocks */

static int32_t slew_to(int32_t v, int32_t t, int32_t slew)
{
	int32_t d = t - v;

	return v + (d > slew ? slew : d < -slew ? -slew : d);
}

/* Everything but the target speed is the firmware's shape: engage from the
 * transport's rate, release back to it, rest is zero, the cap is honoured. */
static bool model_generic(st_scr_xport_t *x, uint32_t cmd, uint32_t normal, uint32_t cap,
			  uint32_t speed, uint32_t slew)
{
	const bool on = (cmd & ST_SCR_CMD_ON) != 0u;
	const int dir = st_scr_cmd_dir(cmd);
	const bool scrub = on && dir != 0 && (cmd & ST_SCR_CMD_SCRUB) != 0u;
	uint32_t want;
	int32_t t;

	x->governed = false;
	x->struck = false;
	if (!x->active) {
		if (!on) {
			return false;
		}
		x->active = true;
		x->v_q16 = (int32_t)normal;
		x->dir = 0;
	}
	if (cap < ST_SCR_CRAWL_Q16) {
		cap = ST_SCR_CRAWL_Q16;
	}
	want = scrub ? ST_SCR_SUSTAIN_Q16 : speed;
	x->governed = on && dir != 0 && want > cap;
	if (want > cap) {
		want = cap;
	}
	t = !on ? (int32_t)normal : dir > 0 ? (int32_t)want : dir < 0 ? -(int32_t)want : 0;
	x->struck = on && dir != 0 && dir != (int)x->dir;
	x->dir = (int8_t)(on ? dir : 0);
	x->target_q16 = t;
	/* into the scrub: the firmware's own gentle climb, so that these
	 * models differ from st74 in the stroke and in nothing else */
	if (scrub && slew >= speed &&
	    ((t > 0 && x->v_q16 >= (int32_t)speed && x->v_q16 < t) ||
	     (t < 0 && x->v_q16 <= -(int32_t)speed && x->v_q16 > t))) {
		slew = ST_SCR_SCRUB_SLEW_Q16;
	}
	x->v_q16 = slew_to(x->v_q16, t, (int32_t)slew);
	if (!on && x->v_q16 == t) {
		x->active = false;
		return false;
	}
	return true;
}

#ifdef RENDER_ST73
/* st73, from its source at 7db38e3: peak 2x, an eighth of the excess over a
 * 0.75x drag given up per block once reached, slew 1x a block. */
static bool model_st73(st_scr_xport_t *x, uint32_t cmd, uint32_t normal, uint32_t cap)
{
	const uint32_t PEAK = 2u * ST_RS_ONE, DRAG = (3u * ST_RS_ONE) / 4u;
	const bool on = (cmd & ST_SCR_CMD_ON) != 0u;
	const int dir = st_scr_cmd_dir(cmd);
	const uint8_t seq = (uint8_t)((cmd & ST_SCR_CMD_SEQ_MASK) >> ST_SCR_CMD_SEQ_SHIFT);
	const bool scrub = on && dir != 0 && (cmd & ST_SCR_CMD_SCRUB) != 0u;
	int32_t t, slew = (int32_t)ST_RS_ONE;
	uint32_t want;

	x->governed = false;
	x->struck = false;
	if (!x->active) {
		if (!on) {
			return false;
		}
		x->active = true;
		x->v_q16 = (int32_t)normal;
		g_stroke_q16 = DRAG;
		x->dir = 0;
		x->seq = (uint8_t)(seq - 1u);
	}
	if (cap < ST_SCR_CRAWL_Q16) {
		cap = ST_SCR_CRAWL_Q16;
	}
	if (!on) {
		t = (int32_t)normal;
		x->dir = 0;
	} else if (dir == 0) {
		t = 0;
		x->dir = 0;
		g_stroke_q16 = DRAG;
	} else {
		if (dir != (int)x->dir || seq != x->seq) {
			g_stroke_q16 = PEAK;
			x->struck = true;
		}
		x->dir = (int8_t)dir;
		x->seq = seq;
		want = scrub ? ST_SCR_SUSTAIN_Q16 : g_stroke_q16;
		x->governed = want > cap;
		if (want > cap) {
			want = cap;
		}
		t = dir > 0 ? (int32_t)want : -(int32_t)want;
		if (scrub && ((t > 0 && x->v_q16 >= (int32_t)DRAG && x->v_q16 < t) ||
			      (t < 0 && x->v_q16 <= -(int32_t)DRAG && x->v_q16 > t))) {
			slew = (int32_t)(ST_RS_ONE / 32u);
		}
	}
	x->target_q16 = t;
	x->v_q16 = slew_to(x->v_q16, t, slew);
	if (on && dir != 0 && !scrub && x->v_q16 == t) {
		g_stroke_q16 -= (g_stroke_q16 - DRAG) >> 3;
	}
	if (!on && x->v_q16 == t) {
		x->active = false;
		return false;
	}
	return true;
}
#endif

static bool render_model(st_scr_xport_t *x, uint32_t cmd, uint32_t normal, uint32_t cap)
{
	const int dir = st_scr_cmd_dir(cmd);

	if (strcmp(g_model, "playback") == 0) {
		return false;
	}
#ifdef RENDER_ST73
	if (strcmp(g_model, "st73") == 0) {
		return model_st73(x, cmd, normal, cap);
	}
#endif
	if (strcmp(g_model, "a100") == 0) {
		return model_generic(x, cmd, normal, cap, ST_RS_ONE, ST_RS_ONE);
	}
	if (strcmp(g_model, "a125") == 0) {
		return model_generic(x, cmd, normal, cap, ST_RS_ONE + ST_RS_ONE / 4u,
				     ST_RS_ONE + ST_RS_ONE / 4u);
	}
	if (strcmp(g_model, "a150") == 0) {
		return model_generic(x, cmd, normal, cap, ST_SCR_SUSTAIN_Q16, ST_SCR_SUSTAIN_Q16);
	}
	if (strcmp(g_model, "b") == 0) {
		/* FORCE: the speed builds at 0.2x a block towards 1.5x while a
		 * direction is held, and falls at the same rate when it is not. */
		return model_generic(x, cmd, normal, cap, ST_SCR_SUSTAIN_Q16, ST_RS_ONE / 5u);
	}
	if (strcmp(g_model, "c") == 0) {
		/* CADENCE: a stroke's speed is set, when it begins, so that at
		 * the length of the LAST stroke it would cover 5760 frames
		 * (120 ms of tape); held steady for the stroke; 0.75x..1.5x. */
		static int last_dir;

		if (dir != 0 && dir != last_dir) {
			uint64_t v;

			if (g_len_now != 0u) {
				g_len_prev = g_len_now;
			}
			g_len_now = 0u;
			v = ((uint64_t)5760u << 16) / ((uint64_t)BLK_FRAMES * g_len_prev);
			g_stroke_q16 = (uint32_t)(v < (3u * ST_RS_ONE) / 4u ? (3u * ST_RS_ONE) / 4u
						  : v > ST_SCR_SUSTAIN_Q16 ? ST_SCR_SUSTAIN_Q16 : v);
		}
		if (dir != 0) {
			g_len_now++;
		}
		last_dir = dir;
		return model_generic(x, cmd, normal, cap, g_stroke_q16 ? g_stroke_q16 : ST_RS_ONE,
				     ST_SCR_SUSTAIN_Q16);
	}
	return st_scr_xport_block(x, cmd, normal, cap);      /* st74: the firmware's */
}

/* ----------------------------------------------------------- the gestures */

typedef struct {
	uint32_t    t_ms;
	bool        fn;
	int         rocker;
	const char *label;
} ev_t;

static ev_t     EV[512];
static uint32_t EV_N, g_t;

static void ev(bool fn, int rocker, uint32_t dur_ms, const char *label)
{
	EV[EV_N].t_ms = g_t;
	EV[EV_N].fn = fn;
	EV[EV_N].rocker = rocker;
	EV[EV_N].label = label;
	EV_N++;
	g_t += dur_ms;
}

/* One take: every gesture the request lists, FUNCTION held throughout. */
static void script(void)
{
	uint32_t i;

	g_t = 0u;
	ev(false, 0, 1500u, "playback");
	ev(true, 0, 250u, "FUNCTION down, rocker at rest (no change expected)");
	ev(true, 1, 60u, "single short forward, 60 ms");
	ev(true, 0, 400u, "rest");
	ev(true, -1, 60u, "single short backward, 60 ms");
	ev(true, 0, 400u, "rest");
	ev(true, 1, 100u, "equal pair: forward 100 ms");
	ev(true, -1, 100u, "equal pair: backward 100 ms");
	ev(true, 0, 400u, "rest");
	for (i = 0; i < 8u; i++) {
		ev(true, 1, 90u, i == 0u ? "baby scratches: 8 x (forward 90, backward 90)" : NULL);
		ev(true, -1, 90u, NULL);
	}
	ev(true, 0, 400u, "rest");
	for (i = 0; i < 12u; i++) {
		ev(true, 1, 50u, i == 0u ? "rapid alternation: 12 x (50, 50)" : NULL);
		ev(true, -1, 50u, NULL);
	}
	ev(true, 0, 400u, "rest");
	for (i = 0; i < 4u; i++) {
		ev(true, 1, 60u, i == 0u ? "unequal: 4 x (forward 60, backward 140)" : NULL);
		ev(true, -1, 140u, NULL);
	}
	ev(true, 0, 300u, "rest");
	for (i = 0; i < 4u; i++) {
		ev(true, 1, 140u, i == 0u ? "unequal: 4 x (forward 140, backward 60)" : NULL);
		ev(true, -1, 60u, NULL);
	}
	ev(true, 0, 400u, "rest");
	for (i = 0; i < 2u; i++) {
		ev(true, 1, 50u, i == 0u ? "short, short, long: 2 x (50/50, 50/50, 250/250)" : NULL);
		ev(true, -1, 50u, NULL);
		ev(true, 1, 50u, NULL);
		ev(true, -1, 50u, NULL);
		ev(true, 1, 250u, NULL);
		ev(true, -1, 250u, NULL);
	}
	ev(true, 0, 600u, "stationary hold, 600 ms");
	ev(true, 1, 1600u, "forward held 1.6 s: scrub from 750 ms");
	ev(true, 0, 250u, "rest");
	ev(true, -1, 1600u, "backward held 1.6 s: scrub from 750 ms");
	ev(true, 0, 250u, "rest");
	ev(false, 0, 1800u, "FUNCTION released: playback from here");
	ev(false, 0, 0u, "end");
}

static int64_t pos_q16(void)
{
	const int64_t p = (int64_t)master(), f = (int64_t)FRAC[TRANSPORT];

	return (XDIR < 0) ? (((p + 1) << 16) - f) : (((p - 1) << 16) + f);
}

int main(int argc, char **argv)
{
	const char *prefix = "scratch";
	const char *stems[NS] = { NULL, NULL, NULL, NULL };
	char path[512];
	FILE *tr, *gs;
	uint32_t k, e = 0u, block = 0u, total_blocks, start_ms = 3000u;
	int i;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--model") == 0 && i + 1 < argc) {
			g_model = argv[++i];
		} else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
			prefix = argv[++i];
		} else if (strcmp(argv[i], "--solo") == 0 && i + 1 < argc) {
			g_solo = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--start-ms") == 0 && i + 1 < argc) {
			start_ms = (uint32_t)atoi(argv[++i]);
		} else if (strcmp(argv[i], "--stems") == 0 && i + 4 < argc) {
			for (k = 0; k < NS; k++) {
				stems[k] = argv[++i];
			}
		} else {
			fprintf(stderr, "usage: %s --model playback|st74|a100|a125|a150|b|c|st73 "
				"--out PREFIX [--solo 0..3] [--start-ms N] "
				"[--stems vox.wav drums.wav bass.wav inst.wav]\n", argv[0]);
			return 2;
		}
	}

	script();
	if (stems[0] != NULL) {
		AUD_FRAMES = UINT32_MAX;
		for (k = 0; k < NS; k++) {
			uint32_t n = 0u;

			AUD[k] = wav_read(stems[k], &n);
			if (n < AUD_FRAMES) {
				AUD_FRAMES = n;
			}
		}
	} else {
		AUD_FRAMES = 40u * SR;
		for (k = 0; k < NS; k++) {
			AUD[k] = calloc(AUD_FRAMES, sizeof(int16_t));
		}
		synth_vox(AUD[0]);       /* stem 0: vocal   */
		synth_drums(AUD[1]);     /* stem 1: drums   */
		synth_bass(AUD[2]);      /* stem 2: bass    */
		synth_keys(AUD[3]);      /* stem 3: instrument */
	}

	total_blocks = (uint32_t)(((uint64_t)g_t * 1000u) / BLOCK_US) + 2u;
	OUT_CAP = total_blocks * BLK_FRAMES;
	OUT = calloc(OUT_CAP, sizeof(int16_t));

	rig_init(0);
	machine_init(AUD_FRAMES - (AUD_FRAMES % FPS));
	set_rate(rate_for_half(0));
	/* into the song, with nothing recorded, so the take starts mid-phrase */
	{
		const uint32_t cap = OUT_CAP;

		OUT_CAP = 0u;
		step((start_ms * 1000u) / BLOCK_US);
		OUT_CAP = cap;
		OUT_N = 0u;
	}

	snprintf(path, sizeof(path), "%s.trace.csv", prefix);
	tr = fopen(path, "w");
	snprintf(path, sizeof(path), "%s.gestures.csv", prefix);
	gs = fopen(path, "w");
	if (tr == NULL || gs == NULL) {
		fprintf(stderr, "cannot write traces for %s\n", prefix);
		return 2;
	}
	fprintf(tr, "block,t_ms,function,rocker,cmd_dir,scrub,v_target,v_effective,"
		    "position_frames,runway_frames,governed,stalled,reads\n");
	fprintf(gs, "t_ms,function,rocker,label\n");
	for (k = 0; k < EV_N; k++) {
		fprintf(gs, "%u,%d,%d,%s\n", (unsigned)EV[k].t_ms, (int)EV[k].fn, EV[k].rocker,
			EV[k].label ? EV[k].label : "");
	}
	fclose(gs);

	R.t_us = 0u;
	R.next_pass_us = 0u;
	for (block = 0u; block < total_blocks; block++) {
		const uint32_t t_ms = (uint32_t)(((uint64_t)block * BLOCK_US) / 1000u);
		const uint32_t g0 = O.scr_governed, s0 = O.scr_stalled;
		const uint32_t n0 = OUT_N;

		while (e < EV_N && EV[e].t_ms <= t_ms) {
			R.fn = EV[e].fn;
			R.ain1 = EV[e].rocker > 0 ? A_RUP : EV[e].rocker < 0 ? A_RDOWN : A_IDLE;
			e++;
		}
		while (R.next_pass_us <= R.t_us) {
			control_pass();
		}
		g_block_frames = 0u;
		step(1u);
		R.t_us += BLOCK_US;
		/* a block the transport could not fill is silence, as on the device */
		while (OUT_N - n0 < BLK_FRAMES) {
			out_push(0);
		}
		fprintf(tr, "%u,%u,%d,%d,%d,%d,%.4f,%.4f,%.3f,%u,%d,%d,%u\n", (unsigned)block,
			(unsigned)t_ms, (int)R.fn,
			R.ain1 == A_RUP ? 1 : R.ain1 == A_RDOWN ? -1 : 0,
			st_scr_cmd_dir(C.scr_cmd), (int)((C.scr_cmd & ST_SCR_CMD_SCRUB) != 0u),
			SCR.active ? SCR.target_q16 / 65536.0 : C.rate_q16 / 65536.0,
			SCR.active ? SCR.v_q16 / 65536.0 : C.rate_q16 / 65536.0,
			(double)pos_q16() / 65536.0,
			(unsigned)(O.scr_runway_last == UINT32_MAX ? 0u : O.scr_runway_last),
			(int)(O.scr_governed != g0), (int)(O.scr_stalled != s0),
			(unsigned)ST.reads);
	}
	fclose(tr);
	snprintf(path, sizeof(path), "%s.wav", prefix);
	wav_write(path, OUT, OUT_N);
	printf("%-9s %s.wav  %.1f s  governed %u blocks, stalled %u, strokes %u, reads %u\n",
	       g_model, prefix, (double)OUT_N / SR, (unsigned)O.scr_governed,
	       (unsigned)O.scr_stalled, (unsigned)O.scr_struck, (unsigned)ST.reads);
	(void)fx_chord; (void)reverse_gesture; (void)latch_gesture; (void)n_reversed;
	(void)forward_stems_together; (void)run_ms;
	return 0;
}
