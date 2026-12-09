/*
 * test_st_led_mvp.c — the Stem Tape LED acceptance matrix.
 *
 * Drives the REAL production decision, st_led_mvp_decide(), and the REAL
 * st_beat_pulse() -- the same object files linked into the firmware, the
 * same functions main.c's led_service() calls. Not a reference model.
 *
 * WHAT THIS PROVES: given a described runtime state, the production decision
 * assigns the eight LEDs the levels the product behaviour calls for.
 *
 * WHAT IT DOES NOT PROVE: that the physical device looks right. No GPIO, no
 * TIMER3, no eye. Brightness and fade timing are a human check on hardware.
 *
 *   cc -std=c11 -Wall -Wextra -I../src ../src/st_led_mvp.c ../src/st_beat_phase.c \
 *      test_st_led_mvp.c -o test_st_led_mvp && ./test_st_led_mvp
 */

#include <stdio.h>
#include <string.h>

#include "st_led_mvp.h"
#include "st_ladder.h"   /* ST_LADDER_T1..T4: the SAME bit order */

static int g_checks, g_failures, g_cases;

#define CHECK(cond, ...) do { \
		g_checks++; \
		if (cond) { printf("[OK  ] " __VA_ARGS__); printf("\n"); } \
		else { g_failures++; printf("[FAIL] " __VA_ARGS__); \
		       printf("  (%s:%d: %s)\n", __FILE__, __LINE__, #cond); } \
	} while (0)

static void show(const char *label, const st_led_frame_t *f)
{
	printf("      %-30s T[%3u %3u %3u %3u]  S[%3u %3u %3u %3u]\n", label,
	       f->level[0], f->level[1], f->level[2], f->level[3],
	       f->level[ST_LED_S1], f->level[ST_LED_S2],
	       f->level[ST_LED_S3], f->level[ST_LED_S4]);
}

static bool tracks_all(const st_led_frame_t *f, uint8_t v)
{
	return f->level[0] == v && f->level[1] == v &&
	       f->level[2] == v && f->level[3] == v;
}
static bool side_all(const st_led_frame_t *f, uint8_t v)
{
	return f->level[ST_LED_S1] == v && f->level[ST_LED_S2] == v &&
	       f->level[ST_LED_S3] == v && f->level[ST_LED_S4] == v;
}

/* The side row lights exactly S1..S<level>, everything above it dark. */
static bool side_gauge(const st_led_frame_t *f, int level)
{
	int i;

	for (i = 0; i < (int)ST_LED_SIDE_COUNT; i++) {
		uint8_t want = (i < level) ? ST_LED_MAX : 0u;

		if (f->level[ST_LED_SIDE_FIRST + i] != want) {
			return false;
		}
	}
	return true;
}

/* A song, playing, with a valid tempo. 120 BPM at 48 kHz = 24000 frames/beat. */
static void make_playing(st_led_inputs_t *in, uint32_t song_frame, uint8_t activity)
{
	st_beat_timing_t timing;
	int i;

	memset(in, 0, sizeof(*in));
	in->song_selected = true;
	in->playing = true;
	(void)st_beat_timing_init(&timing, 120u << 8, 0u, 48000u);
	st_beat_pulse(&timing, song_frame, &in->beat);
	for (i = 0; i < (int)ST_LED_TRACK_COUNT; i++) {
		in->stem_activity[i] = activity;
	}
}

/* ======================= 1. boot sequence ================================ */
static void case_boot(void)
{
	st_led_inputs_t in; st_led_frame_t f;

	g_cases++;
	printf("\n-- Power-on sequence\n");
	memset(&in, 0, sizeof(in));
	in.sequence = ST_LED_SEQ_BOOT;
	in.batt_state = ST_LED_BATT_CHARGER_ABSENT;
	in.batt_level = 3u;

	in.sequence_ms = 0u;
	st_led_mvp_decide(&in, &f);
	show("t=0 (blink + side on)", &f);
	CHECK(tracks_all(&f, ST_LED_MAX), "all four Track LEDs blink together at t=0");
	CHECK(side_all(&f, ST_LED_MAX), "all four side LEDs illuminate together at t=0");

	in.sequence_ms = ST_LED_TRACK_BLINK_MS;
	st_led_mvp_decide(&in, &f);
	show("t=100 (blink done)", &f);
	CHECK(tracks_all(&f, 0u), "the Track blink finishes and they go completely dark");

	in.sequence_ms = ST_LED_SIDE_HOLD_MS + (ST_LED_SIDE_FADE_MS / 2u);
	st_led_mvp_decide(&in, &f);
	show("mid-fade", &f);
	CHECK(f.level[ST_LED_S1] > 0u && f.level[ST_LED_S1] < ST_LED_MAX,
	      "the side row is mid-fade: partially lit, which needs real brightness");
	CHECK(side_all(&f, f.level[ST_LED_S1]), "all four fade together");

	in.sequence_ms = ST_LED_BOOT_FADE_END_MS;
	st_led_mvp_decide(&in, &f);
	show("battery preview lv3", &f);
	CHECK(tracks_all(&f, 0u), "Track LEDs stay dark through the battery preview");
	CHECK(f.level[ST_LED_S1] == ST_LED_MAX && f.level[ST_LED_S2] == ST_LED_MAX &&
	      f.level[ST_LED_S3] == ST_LED_MAX && f.level[ST_LED_S4] == 0u,
	      "battery level 3 of 4 previews as S1-S3");
}

/* ==================== 2. battery preview levels ========================== */
static void case_preview_levels(void)
{
	st_led_inputs_t in; st_led_frame_t f;
	const uint8_t expect[5][4] = {
		{ 0, 0, 0, 0 },                                  /* unused */
		{ ST_LED_MAX, 0, 0, 0 },                          /* level 1: S1 */
		{ ST_LED_MAX, ST_LED_MAX, 0, 0 },                 /* level 2: S1-S2 */
		{ ST_LED_MAX, ST_LED_MAX, ST_LED_MAX, 0 },        /* level 3: S1-S3 */
		{ ST_LED_MAX, ST_LED_MAX, ST_LED_MAX, ST_LED_MAX },/* full: S1-S4 */
	};
	int lv;

	g_cases++;
	printf("\n-- Battery preview, each level\n");
	for (lv = 1; lv <= 4; lv++) {
		char lbl[40];

		memset(&in, 0, sizeof(in));
		in.sequence = ST_LED_SEQ_BOOT;
		in.sequence_ms = ST_LED_BOOT_FADE_END_MS + 10u;
		in.batt_state = ST_LED_BATT_CHARGER_ABSENT;
		in.batt_level = (uint8_t)lv;
		st_led_mvp_decide(&in, &f);
		snprintf(lbl, sizeof(lbl), "preview level %d", lv);
		show(lbl, &f);
		CHECK(f.level[ST_LED_S1] == expect[lv][0] && f.level[ST_LED_S2] == expect[lv][1] &&
		      f.level[ST_LED_S3] == expect[lv][2] && f.level[ST_LED_S4] == expect[lv][3],
		      "level %d lights exactly S1..S%d", lv, lv);
		CHECK(tracks_all(&f, 0u), "Track LEDs dark during the preview");
	}

	/* Untrustworthy data must not fabricate a level. */
	memset(&in, 0, sizeof(in));
	in.sequence = ST_LED_SEQ_BOOT;
	in.sequence_ms = ST_LED_BOOT_FADE_END_MS + 10u;
	in.batt_state = ST_LED_BATT_UNAVAILABLE;
	in.batt_level = 0u;
	st_led_mvp_decide(&in, &f);
	show("preview, no reading", &f);
	CHECK(side_all(&f, 0u), "an unavailable reading previews as darkness, never a level");
}

/* ============ 3. stopped: the PERSISTENT battery gauge ==================
 *
 * The product rule: whenever the SP-1 is powered on and no song is playing,
 * the side row continuously shows the current trustworthy battery level.
 * There is no "idle, therefore dark" state. An earlier revision of this
 * matrix asserted the opposite -- that the side row went dark once the boot
 * preview elapsed -- and so proved the wrong requirement; every such
 * assertion is gone.
 */
static void case_stopped_gauge(void)
{
	st_led_inputs_t in; st_led_frame_t f;
	int lv;

	g_cases++;
	printf("\n-- Stopped: persistent battery gauge on the side row\n");

	/* Rows 1-4 of the matrix: stopped with a song loaded, each level. */
	for (lv = 1; lv <= 4; lv++) {
		char lbl[48];

		memset(&in, 0, sizeof(in));
		in.song_selected = true;            /* a song IS loaded, stopped */
		in.batt_state = ST_LED_BATT_CHARGER_ABSENT;
		in.batt_level = (uint8_t)lv;
		st_led_mvp_decide(&in, &f);
		snprintf(lbl, sizeof(lbl), "stopped, battery level %d", lv);
		show(lbl, &f);
		CHECK(side_gauge(&f, lv),
		      "stopped at level %d lights exactly S1..S%d, continuously -- not for a "
		      "preview window, and not only while charging", lv, lv);
		CHECK(tracks_all(&f, 0u),
		      "level %d: Track LEDs are completely off -- a loaded but stopped song "
		      "does NOT light them", lv);
	}

	/* Matrix row: no song selected at all. */
	memset(&in, 0, sizeof(in));
	in.song_selected = false;
	in.batt_state = ST_LED_BATT_CHARGER_ABSENT;
	in.batt_level = 3u;
	st_led_mvp_decide(&in, &f);
	show("no song selected, level 3", &f);
	CHECK(side_gauge(&f, 3), "with NO song selected the gauge still shows S1-S3");
	CHECK(tracks_all(&f, 0u), "no song selected: Track LEDs dark");

	/* Matrix row: low battery renders its measured level continuously, and
	 * is emphatically not a reason to darken the row. */
	memset(&in, 0, sizeof(in));
	in.song_selected = true;
	in.batt_state = ST_LED_BATT_LOW;
	in.batt_level = 1u;
	st_led_mvp_decide(&in, &f);
	show("stopped, LOW battery", &f);
	CHECK(side_gauge(&f, 1), "a LOW battery renders S1 solid and continuous");
	CHECK(tracks_all(&f, 0u), "low battery: Track LEDs dark");

	/* Matrix row: untrustworthy readings darken the side row rather than
	 * inventing a level. This is the ONLY stopped-state darkness. */
	memset(&in, 0, sizeof(in));
	in.song_selected = true;
	in.batt_state = ST_LED_BATT_UNAVAILABLE;
	in.batt_level = 0u;
	st_led_mvp_decide(&in, &f);
	show("stopped, no reading yet", &f);
	CHECK(side_all(&f, 0u),
	      "an UNAVAILABLE reading leaves the side row dark -- never a fabricated level");

	memset(&in, 0, sizeof(in));
	in.song_selected = true;
	in.batt_state = ST_LED_BATT_FAULT;
	in.batt_level = 3u;                 /* a stale level, deliberately nonzero */
	st_led_mvp_decide(&in, &f);
	show("stopped, FAULTed reading", &f);
	CHECK(side_all(&f, 0u),
	      "a FAULTed reading darkens the row even though a previous level exists -- a "
	      "distrusted gauge is never shown");

	/* Never-seeded level with an otherwise-plausible state. */
	memset(&in, 0, sizeof(in));
	in.song_selected = true;
	in.batt_state = ST_LED_BATT_CHARGER_ABSENT;
	in.batt_level = 0u;                 /* never seeded */
	st_led_mvp_decide(&in, &f);
	show("stopped, unseeded level", &f);
	CHECK(side_all(&f, 0u), "an unseeded level (0) is never rendered as a charge");

	/* Matrix row: an untrusted gauge darkens the SIDE row only. The Track
	 * row keeps whatever it would normally be doing -- here, a held solo. */
	memset(&in, 0, sizeof(in));
	in.song_selected = true;
	in.batt_state = ST_LED_BATT_FAULT;
	in.batt_level = 2u;
	in.solo_mask = ST_LADDER_T2;
	st_led_mvp_decide(&in, &f);
	show("faulted gauge + solo", &f);
	CHECK(side_all(&f, 0u), "faulted gauge: side row dark");
	CHECK(f.level[1] == ST_LED_MAX && f.level[0] == 0u && f.level[2] == 0u &&
	      f.level[3] == 0u,
	      "and the Track row is in its NORMAL state -- the held solo still shows, because "
	      "a distrusted battery reading is a side-row fact and nothing more");
}

/* ================= 4. playing: the Track row IS the audio ================= *
 *
 * REWRITTEN AGAINST THE CURRENT CONTRACT, and worth saying why rather than
 * quietly editing the numbers. This case used to assert the opposite of what
 * it asserts now: a shared beat envelope on all four Track LEDs, a full-
 * brightness chase accent on the beat's own lane, and everything dark between
 * pulses. That display told the player what the clock was doing -- which they
 * can hear -- instead of what each stem was doing, which they cannot see any
 * other way. The Track row now carries each stem's own enveloped level with no
 * beat gate and no accent; S4 keeps the beat, and is the only light that has
 * it. tests/test_led_audio_reactive.c is the behavioural proof against real
 * synthesised material; this case pins the frame-level contract.
 */
static void case_playing(void)
{
	st_led_inputs_t in; st_led_frame_t f;
	uint32_t fpb = 24000u;   /* 120 BPM @ 48 kHz */
	int b;

	g_cases++;
	printf("\n-- Playing: the Track row is per-stem audio; S4 alone is the beat\n");

	for (b = 0; b < 4; b++) {
		char lbl[48];
		/* A little way into beat b, near the envelope peak. */
		uint32_t frame = (uint32_t)b * fpb + (fpb / ST_BEAT_PULSE_DEN) / 2u;
		int k;

		make_playing(&in, frame, 128u);
		st_led_mvp_decide(&in, &f);
		snprintf(lbl, sizeof(lbl), "beat %d, all stems at 128", b + 1);
		show(lbl, &f);

		CHECK(in.beat.beat_index == (uint8_t)b,
		      "beat index %d derives from STIX timing and song_frame", b);
		/* NO ACCENT. With every stem at the same activity, every Track
		 * LED must read the same -- the bar position must not leak into
		 * the row at all. */
		for (k = 0; k < 4; k++) {
			CHECK(f.level[k] == in.stem_activity[k],
			      "T%d carries its own stem's activity exactly (%u, "
			      "expected %u) -- beat %d must not accent it",
			      k + 1, f.level[k], in.stem_activity[k], b + 1);
		}
		CHECK(f.level[ST_LED_S4] == in.beat.envelope,
		      "S4 still pulses with the beat envelope -- the tempo was "
		      "removed from the Track row, not from the device");
		CHECK(f.level[ST_LED_S1] == 0u && f.level[ST_LED_S2] == 0u &&
		      f.level[ST_LED_S3] == 0u, "S1-S3 are off during playback");
	}

	/* BETWEEN BEATS: the Track row is UNCHANGED, because the audio is. */
	{
		st_led_frame_t on_beat, off_beat;
		uint32_t at   = 1u * fpb + (fpb / ST_BEAT_PULSE_DEN) / 2u;
		uint32_t away = (fpb / ST_BEAT_PULSE_DEN) + (fpb / 2u);

		make_playing(&in, at, 200u);
		st_led_mvp_decide(&in, &on_beat);
		make_playing(&in, away, 200u);
		st_led_mvp_decide(&in, &off_beat);
		show("on the beat,  activity 200", &on_beat);
		show("between beats, activity 200", &off_beat);

		CHECK(!in.beat.in_pulse, "the second frame is outside the pulse window");
		CHECK(tracks_all(&off_beat, 200u),
		      "between beats the Track row still shows the audio -- going "
		      "dark here is the beat-indicator display this replaced");
		CHECK(on_beat.level[0] == off_beat.level[0] &&
		      on_beat.level[1] == off_beat.level[1] &&
		      on_beat.level[2] == off_beat.level[2] &&
		      on_beat.level[3] == off_beat.level[3],
		      "and it is IDENTICAL on and off the beat for identical "
		      "audio: the beat must not reach the Track row at all");
		CHECK(off_beat.level[ST_LED_S4] == 0u,
		      "S4, which IS the beat light, is dark between pulses");
	}

	/* Louder stems read brighter, on or off the beat. */
	{
		st_led_frame_t loud, quiet;
		uint32_t frame = 1u * fpb + (fpb / ST_BEAT_PULSE_DEN) / 2u;   /* beat 2 */

		make_playing(&in, frame, 255u);
		st_led_mvp_decide(&in, &loud);
		make_playing(&in, frame, 40u);
		st_led_mvp_decide(&in, &quiet);
		show("beat 2, loud stems", &loud);
		show("beat 2, quiet stems", &quiet);
		CHECK(loud.level[0] > quiet.level[0],
		      "a louder stem reads brighter than a quiet one (T1)");
		CHECK(loud.level[1] > quiet.level[1],
		      "and so does T2 -- there is no accented lane exempt from "
		      "the audio any more");
	}

	/* No tempo: no fabricated pulse. */
	{
		st_beat_timing_t bad;

		memset(&in, 0, sizeof(in));
		in.song_selected = true;
		in.playing = true;
		(void)st_beat_timing_init(&bad, 0u, 0u, 48000u);   /* absent tempo */
		st_beat_pulse(&bad, 12345u, &in.beat);
		st_led_mvp_decide(&in, &f);
		show("playing, no tempo", &f);
		CHECK(!in.beat.valid, "an absent tempo yields an invalid pulse, not a guess");
		CHECK(tracks_all(&f, 0u), "and no fabricated animation");
	}
}

/* ================ 4b. the loop chase, locked to the song BPM ==============
 *
 * While a loop runs, the Track row becomes a POSITION display rather than a
 * beat pulse: exactly one LED at full brightness, advancing T1 -> T2 -> T3 ->
 * T4 in tempo, T1 on the downbeat, and HELD between beats rather than pulsed.
 *
 * The frames below are computed from the real 120 BPM @ 48 kHz timing the
 * other playing cases use -- 24000 frames per beat -- and fed through the
 * real st_beat_pulse(), so the chase is proven to derive from bpm_q8 and the
 * downbeat rather than from a counter of the LED layer's own.
 */
static void case_loop_chase(void)
{
	st_led_inputs_t in; st_led_frame_t f;
	const uint32_t fpb = 24000u;   /* 120 BPM @ 48 kHz */
	const st_led_loop_t states[2] = { ST_LED_LOOP_MOMENTARY,
					   ST_LED_LOOP_LATCHED };
	int b, s;

	g_cases++;
	printf("\n-- Looping: bright T1->T2->T3->T4 chase locked to the song BPM\n");

	for (s = 0; s < 2; s++) {
		for (b = 0; b < 4; b++) {
			char lbl[64];
			int k, lit = 0;
			/* Deep BETWEEN beats -- three quarters of the way into
			 * the beat, far outside the pulse window -- which is
			 * exactly where a pulse display would be dark. */
			uint32_t frame = (uint32_t)b * fpb + (fpb * 3u) / 4u;

			make_playing(&in, frame, 0u);
			in.loop_state = states[s];
			st_led_mvp_decide(&in, &f);
			snprintf(lbl, sizeof(lbl), "%s loop, beat %d, between pulses",
				 s ? "latched" : "momentary", b + 1);
			show(lbl, &f);

			CHECK(!in.beat.in_pulse,
			      "the frame is outside the pulse window, where a "
			      "pulse display would be dark");
			CHECK(in.beat.beat_index == (uint8_t)b,
			      "beat index %d derives from the STIX bpm_q8/downbeat "
			      "and the song frame", b);
			CHECK(f.level[b] == ST_LED_MAX,
			      "T%d is FULLY bright on beat %d", b + 1, b + 1);
			for (k = 0; k < (int)ST_LED_TRACK_COUNT; k++) {
				if (f.level[k]) {
					lit++;
				}
			}
			CHECK(lit == 1,
			      "exactly one Track LED is lit -- a position, not a "
			      "pulse (%d lit)", lit);
		}
	}

	/* T1 IS THE DOWNBEAT, at the downbeat frame itself. */
	make_playing(&in, 0u, 0u);
	in.loop_state = ST_LED_LOOP_MOMENTARY;
	st_led_mvp_decide(&in, &f);
	show("looping, exactly on the downbeat", &f);
	CHECK(f.level[0] == ST_LED_MAX && f.level[1] == 0u &&
	      f.level[2] == 0u && f.level[3] == 0u,
	      "T1 represents the downbeat");

	/* ACTIVITY DOES NOT TOUCH IT. The chase is a position display; a loud
	 * or silent stem must not change which lane is lit or how brightly. */
	{
		st_led_frame_t loud, silent;
		uint32_t frame = 2u * fpb + (fpb * 3u) / 4u;   /* beat 3 */

		make_playing(&in, frame, 255u);
		in.loop_state = ST_LED_LOOP_LATCHED;
		st_led_mvp_decide(&in, &loud);
		make_playing(&in, frame, 0u);
		in.loop_state = ST_LED_LOOP_LATCHED;
		st_led_mvp_decide(&in, &silent);
		CHECK(memcmp(loud.level, silent.level, ST_LED_TRACK_COUNT) == 0,
		      "stem activity does not modulate the chase");
		CHECK(loud.level[2] == ST_LED_MAX, "and beat 3 lights T3");
	}

	/* THE LATCHED MARKER SURVIVES. S1 solid is the shipped, physically
	 * verified indication and the chase must not displace it. */
	make_playing(&in, 1u * fpb + (fpb * 3u) / 4u, 0u);
	in.loop_state = ST_LED_LOOP_LATCHED;
	st_led_mvp_decide(&in, &f);
	CHECK(f.level[ST_LED_S1] == ST_LED_MAX,
	      "a latched loop still shows S1 solid alongside the chase");

	/* NO TEMPO, NO CHASE. A song with no bpm_q8 must not fabricate one. */
	{
		st_beat_timing_t bad;

		memset(&in, 0, sizeof(in));
		in.song_selected = true;
		in.playing = true;
		in.loop_state = ST_LED_LOOP_MOMENTARY;
		(void)st_beat_timing_init(&bad, 0u, 0u, 48000u);
		st_beat_pulse(&bad, 99999u, &in.beat);
		st_led_mvp_decide(&in, &f);
		show("looping, no tempo", &f);
		CHECK(tracks_all(&f, 0u),
		      "an absent tempo yields no chase, not a guessed one");
	}

	/* AND WITHOUT A LOOP, the row is the audio -- including between
	 * pulses. This used to assert the row was DARK here, which was the
	 * beat-indicator contract; see case_playing()'s own note. The scoping
	 * claim it was really making -- that the chase belongs to looping and
	 * changes nothing else -- is still checked, just against the display
	 * that now exists. */
	{
		st_led_frame_t before;

		make_playing(&in, 1u * fpb + (fpb * 3u) / 4u, 200u);
		st_led_mvp_decide(&in, &before);
		show("NOT looping, between pulses", &before);
		CHECK(tracks_all(&before, 200u),
		      "without a loop the Track row shows each stem's activity, "
		      "between pulses as much as on them");
	}

	/* NO TEMPO, BUT STILL AUDIO. A song whose STIX record carries no usable
	 * BPM has no beat to show and never did -- but it still has sound, and
	 * the Track row must still show it. The old beat-driven row went dark
	 * here and had nothing else to draw; this is the case that records the
	 * difference. */
	{
		st_beat_timing_t bad;
		st_led_frame_t f2;
		int k;

		memset(&in, 0, sizeof(in));
		in.song_selected = true;
		in.playing = true;
		for (k = 0; k < 4; k++) {
			in.stem_activity[k] = (uint8_t)(60u + 40u * (unsigned)k);
		}
		(void)st_beat_timing_init(&bad, 0u, 0u, 48000u);
		st_beat_pulse(&bad, 99999u, &in.beat);
		st_led_mvp_decide(&in, &f2);
		show("no usable tempo, stems sounding", &f2);
		CHECK(!in.beat.valid, "the tempo really is unusable");
		for (k = 0; k < 4; k++) {
			CHECK(f2.level[k] == in.stem_activity[k],
			      "T%d still shows its stem (%u) with no tempo at all",
			      k + 1, f2.level[k]);
		}
		CHECK(f2.level[ST_LED_S4] == 0u,
		      "and S4 shows nothing rather than a fabricated beat");
	}
}

/* ================= 4c. the FX, reverse and loop LAYERS (st70) =============
 *
 * The overlay used to be a tier that drew the whole frame. It is a layer now:
 * the transport's frame is drawn first, exactly as with the overlay shut, and
 * the effects, the reverse and the target are drawn over it. These are the
 * decision's own rules, with hand-set inputs; test_led_compose_gate.c feeds
 * the same decision from the real rack and the real control pass.
 */
static uint8_t fx_light_expect3(uint8_t level, uint8_t floor, uint8_t cap)
{
	uint32_t x = level;

	if (x > ST_LED_FX_LEVEL_SPAN) {
		x = ST_LED_FX_LEVEL_SPAN;
	}
	/* st73: the square of the level (st_led_mvp.c, fx_level_to_light()) */
	return (uint8_t)(floor + (((uint32_t)cap - floor) * x * x) /
			 (ST_LED_FX_LEVEL_SPAN * ST_LED_FX_LEVEL_SPAN));
}

/* On the Track row with no loop chase on it: the whole range (st73). */
static uint8_t fx_light_expect(uint8_t level, uint8_t floor)
{
	return fx_light_expect3(level, floor, ST_LED_FX_TRACK_MAX);
}

static void case_fx_overlay(void)
{
	st_led_inputs_t in; st_led_frame_t f;
	const uint32_t fpb = 24000u;
	const uint32_t between = 1u * fpb + (fpb * 3u) / 4u;   /* beat 2, outside the pulse */
	const uint32_t on_beat = 1u * fpb + (fpb / ST_BEAT_PULSE_DEN) / 2u;
	int i, lit;

	g_cases++;
	printf("\n-- FX / reverse / loop layers: each drawn over the transport's frame\n");

	/* st74: OPENING THE OVERLAY CHANGES NO LIGHT. Nothing engaged: the
	 * frame is the one a device that never opened it draws -- the four
	 * meters, the beat, the loop marker -- at every point of the beat,
	 * with and without a loop. */
	{
		static const uint32_t at[] = { 0u, 1u, 2u, 3u, 5u, 7u };
		unsigned a, lp, same = 0u, n = 0u;

		for (a = 0; a < 6u; a++) {
			for (lp = 0; lp < 3u; lp++) {
				st_led_frame_t shut_f;

				make_playing(&in, 4u * fpb + (at[a] * fpb) / 8u, 200u);
				in.stem_activity[1] = 31u;
				in.stem_activity[3] = 0u;
				in.loop_state = (st_led_loop_t)lp;
				st_led_mvp_decide(&in, &shut_f);
				in.fx_open = true;
				st_led_mvp_decide(&in, &f);
				n++;
				if (memcmp(f.level, shut_f.level, ST_LED_COUNT) == 0) same++;
				if (a == 3u && lp == 0u) {
					show("FX open, nothing engaged: the song's own frame", &f);
					CHECK(f.level[0] == 200u && f.level[1] == 31u &&
					      f.level[2] == 200u && f.level[3] == 0u,
					      "the Track row is still the four stem meters "
					      "(%u %u %u %u)", f.level[0], f.level[1], f.level[2],
					      f.level[3]);
				}
			}
		}
		CHECK(same == n, "overlay open with nothing engaged is EXACTLY the overlay-shut "
		      "frame, all eight LEDs, in %u of %u states", same, n);
	}

	/* The filter latched and sounding: IT takes its LED, the other three
	 * are still their stems, and the side row is still the song's. */
	make_playing(&in, between, 200u);
	in.fx_open = true;
	in.fx_latched = 1u << 0;
	in.fx_live = 1u << 0;
	in.fx_level_filter = 10u;
	st_led_mvp_decide(&in, &f);
	show("FX open, Filter latched at relative level 10", &f);
	CHECK(f.level[0] == fx_light_expect(10u, ST_LED_FX_FLOOR) && f.level[0] > ST_LED_FX_FLOOR,
	      "T1 shows the filtered signal's level (%u), not stem 1's meter", f.level[0]);
	CHECK(f.level[1] == 200u && f.level[2] == 200u && f.level[3] == 200u,
	      "the other three effects are off, so their LEDs are their stems' meters "
	      "(%u %u %u)", f.level[1], f.level[2], f.level[3]);
	lit = 0;
	for (i = 0; i < (int)ST_LED_SIDE_COUNT; i++) {
		if (f.level[ST_LED_SIDE_FIRST + i]) lit++;
	}
	CHECK(lit == 0, "and the side row shows nothing of the overlay: between beats, no "
	      "loop, it is dark exactly as it is with the overlay shut (%d lit)", lit);

	/* st74: WHERE THE CUTOFF IS sets the light's ceiling. */
	{
		uint8_t prev = 255u, pos;
		bool falls = true;

		in.fx_level_filter = 16u;
		for (pos = 0u; pos <= 20u; pos++) {
			in.fx_filter_pos = pos;
			st_led_mvp_decide(&in, &f);
			if (pos > 0u && f.level[0] >= prev) falls = false;
			prev = f.level[0];
			if (pos == 0u) {
				CHECK(f.level[0] == ST_LED_FX_TRACK_MAX,
				      "filter wide open, full level: the whole range (%u)", f.level[0]);
			}
		}
		CHECK(falls, "each position toward closed lowers the light's ceiling");
		CHECK(prev == ST_LED_FX_TRACK_MAX - ((ST_LED_FX_TRACK_MAX - ST_LED_FX_FLOOR) *
						      (100u - ST_LED_FX_FILTER_SHUT)) / 100u,
		      "fully closed, full level: %u%% of the way up (%u)", ST_LED_FX_FILTER_SHUT,
		      prev);
		in.fx_level_filter = 0u;
		st_led_mvp_decide(&in, &f);
		CHECK(f.level[0] == ST_LED_FX_FLOOR, "and its floor does not move: engaged and "
		      "silent is the same light wherever the cutoff is (%u)", f.level[0]);
		/* the other effects' lights do not read the filter's parameter */
		in.fx_latched = 1u << 2;
		in.fx_live = 1u << 2;
		in.fx_level_dirt = 16u;
		st_led_mvp_decide(&in, &f);
		CHECK(f.level[2] == ST_LED_FX_TRACK_MAX, "the distortion's light is not under "
		      "the filter's ceiling (%u)", f.level[2]);
		in.fx_latched = 1u << 0;
		in.fx_live = 1u << 0;
		in.fx_filter_pos = 0u;
		in.fx_level_filter = 10u;
	}

	/* THE LIGHT FOLLOWS THE LEVEL, monotonically, between a floor and a cap. */
	{
		uint8_t prev = 0u, lv;
		bool mono = true, moved = false;

		for (lv = 0u; lv <= 24u; lv++) {
			in.fx_level_filter = lv;
			st_led_mvp_decide(&in, &f);
			if (f.level[0] < prev) mono = false;
			if (lv > 0u && f.level[0] != prev) moved = true;
			prev = f.level[0];
			if (lv == 0u) {
				CHECK(f.level[0] == ST_LED_FX_FLOOR,
				      "an engaged effect on a silent stem sits at the floor "
				      "(%u), not dark", f.level[0]);
			}
		}
		CHECK(mono && moved, "louder is never dimmer, and the light does move");
		CHECK(prev == ST_LED_FX_TRACK_MAX,
		      "with no loop chase on the row, full scale is the whole range (%u)",
		      prev);
		/* and under a loop chase it stays under the chase's ceiling */
		in.loop_state = ST_LED_LOOP_LATCHED;
		in.fx_level_filter = 16u;
		st_led_mvp_decide(&in, &f);
		{
			/* plain unsigned on purpose: the mutation that makes the
			 * effects' cap 255 must COMPILE to be caught */
			const unsigned fxcap = ST_LED_FX_MAX, full = ST_LED_MAX;
			unsigned mx = 0u, chase;
			int q;

			for (q = 0; q < 4; q++) {
				if ((uint8_t)q != in.beat.beat_index && f.level[q] > mx) {
					mx = f.level[q];
				}
			}
			chase = f.level[in.beat.beat_index];
			CHECK(mx <= fxcap && fxcap < full && chase > fxcap,
			      "with a loop chase on the row an effect's light is capped at "
			      "%u (saw %u) and the chase LED is still the brightest (%u)",
			      fxcap, mx, chase);
		}
		in.loop_state = ST_LED_LOOP_NONE;
	}

	/* DISTORTION and ECHO read their own levels, not each other's. */
	make_playing(&in, between, 90u);
	in.fx_open = true;
	in.fx_momentary = (1u << 1) | (1u << 2);
	in.fx_live = (1u << 1) | (1u << 2);
	in.fx_level_echo = 5u;
	in.fx_level_dirt = 14u;
	in.fx_level_filter = 16u;                /* not engaged, not live: ignored */
	st_led_mvp_decide(&in, &f);
	CHECK(f.level[1] == fx_light_expect(5u, ST_LED_FX_FLOOR) &&
	      f.level[2] == fx_light_expect(14u, ST_LED_FX_FLOOR) && f.level[2] > f.level[1],
	      "T2 is the echo's level, T3 the distortion's (%u, %u)", f.level[1], f.level[2]);
	CHECK(f.level[0] == 90u && f.level[3] == 90u,
	      "and an effect that is neither engaged nor live leaves its LED to the stem "
	      "(%u, %u)", f.level[0], f.level[3]);

	/* THE ECHO'S TAIL: released, still ringing. No floor -- it goes dark
	 * between repeats -- and the LED is the tail's, not the stem's, until
	 * the rack says the echo has rung out. */
	make_playing(&in, between, 140u);
	in.fx_open = true;
	in.fx_live = 1u << 1;
	in.fx_level_echo = 9u;
	st_led_mvp_decide(&in, &f);
	CHECK(f.level[1] == fx_light_expect(9u, 0u) && f.level[1] > 0u,
	      "a released echo still ringing is still lit (%u)", f.level[1]);
	in.fx_level_echo = 0u;
	st_led_mvp_decide(&in, &f);
	CHECK(f.level[1] == 0u, "dark between two repeats -- the stem's meter (140) does "
	      "not fill the gap (%u)", f.level[1]);
	in.fx_live = 0u;
	st_led_mvp_decide(&in, &f);
	CHECK(f.level[1] == 140u, "and the stem's again once the tail has rung out (%u)",
	      f.level[1]);

	/* THE STUTTER: one flash per retrigger, at the retrigger. */
	{
		uint8_t ph;
		int on = 0, off = 0;

		make_playing(&in, between, 170u);
		in.fx_open = true;
		in.fx_momentary = 1u << 3;
		in.fx_live = 1u << 3;
		in.fx_stutter_state = ST_LED_STUT_REPEAT;
		for (ph = 0u; ph < 16u; ph++) {
			in.fx_stutter_phase = ph;
			st_led_mvp_decide(&in, &f);
			if (f.level[3] == ST_LED_FX_TRACK_MAX && ph < 8u) on++;
			if (f.level[3] == 0u && ph >= 8u) off++;
		}
		CHECK(on == 8 && off == 8,
		      "T4 is on for the first half of each repeated fragment and fully "
		      "dark for the second -- stem 4's meter (170) does not show through "
		      "(%d on, %d off)", on, off);
		in.fx_stutter_state = ST_LED_STUT_FIRST;
		in.fx_stutter_phase = 12u;
		st_led_mvp_decide(&in, &f);
		CHECK(f.level[3] == ST_LED_FX_TRACK_MAX, "during the first, live pass it is on throughout");
		in.fx_live = 0u;
		in.fx_stutter_state = ST_LED_STUT_IDLE;
		st_led_mvp_decide(&in, &f);
		CHECK(f.level[3] == ST_LED_FX_FLOOR,
		      "engaged with nothing to repeat (no tempo): the floor, not a flash");
	}

	/* ---- THE LOOP CHASE IS STILL THERE, and where it would have been ----
	 * st71: and the effect whose LED the chase is on is still visible there,
	 * as a dip -- while the chase LED stays the brightest on the row. */
	{
		uint32_t k;

		for (k = 0; k < 4u; k++) {
			st_led_frame_t open_f, shut_f, quiet_f, off_f;
			const uint32_t fr = 8u * fpb + k * fpb + fpb / 2u;
			unsigned j;

			make_playing(&in, fr, 90u);
			in.loop_state = ST_LED_LOOP_LATCHED;
			st_led_mvp_decide(&in, &shut_f);

			/* all four effects at full */
			in.fx_open = true;
			in.fx_latched = 0x0Fu;
			in.fx_live = 0x0Fu;
			in.fx_level_filter = 16u;
			in.fx_level_echo = 16u;
			in.fx_level_dirt = 16u;
			in.fx_stutter_state = ST_LED_STUT_REPEAT;
			in.fx_stutter_phase = 0u;
			st_led_mvp_decide(&in, &open_f);
			if (k == 1u) show("loop latched + all four effects at full, beat 2", &open_f);
			/* the same, every effect silent / in its off phase */
			in.fx_level_filter = 0u;
			in.fx_level_echo = 0u;
			in.fx_level_dirt = 0u;
			in.fx_stutter_phase = 12u;
			st_led_mvp_decide(&in, &quiet_f);
			/* and with no effect on the chase's own button */
			in.fx_latched = (uint8_t)(0x0Fu & ~(1u << k));
			in.fx_live = in.fx_latched;
			st_led_mvp_decide(&in, &off_f);

			CHECK(shut_f.level[k] == ST_LED_MAX, "beat %u: overlay shut, T%u is the "
			      "chase at full", k + 1u, k + 1u);
			CHECK(off_f.level[k] == ST_LED_MAX, "beat %u: overlay open, no effect on "
			      "T%u: the chase at full", k + 1u, k + 1u);
			CHECK(open_f.level[k] == ST_LED_MAX - ST_LED_FX_DIP,
			      "beat %u: T%u's effect at full shows on the chase LED as a dip to "
			      "%u (got %u)", k + 1u, k + 1u, ST_LED_MAX - ST_LED_FX_DIP,
			      open_f.level[k]);
			CHECK(quiet_f.level[k] > open_f.level[k] + 50u,
			      "beat %u: and the dip moves with the effect: %u quiet, %u loud",
			      k + 1u, quiet_f.level[k], open_f.level[k]);
			for (j = 0; j < 4u; j++) {
				if (j == k) continue;
				CHECK(open_f.level[j] == ST_LED_FX_MAX,
				      "beat %u: T%u carries its effect, capped at %u (%u)", k + 1u,
				      j + 1u, ST_LED_FX_MAX, open_f.level[j]);
				CHECK(open_f.level[k] > open_f.level[j] &&
				      quiet_f.level[k] > quiet_f.level[j],
				      "beat %u: the chase LED is brighter than T%u, loud (%u > %u) "
				      "and quiet (%u > %u)", k + 1u, j + 1u, open_f.level[k],
				      open_f.level[j], quiet_f.level[k], quiet_f.level[j]);
			}
		}
		CHECK(ST_LED_MAX - ST_LED_FX_DIP > ST_LED_FX_MAX,
		      "the dipped chase LED (%u) is above the effects' cap (%u)",
		      ST_LED_MAX - ST_LED_FX_DIP, ST_LED_FX_MAX);
	}

	/* ---- REVERSE: the engine's state, on the stem's own Track LED ---- */
	make_playing(&in, between, 60u);
	in.reverse_mask = 1u << 1;
	st_led_mvp_decide(&in, &f);
	show("stem 2 reversed, overlay shut, between beats", &f);
	CHECK(f.level[1] == ST_LED_REVERSE && f.level[0] == 60u && f.level[2] == 60u,
	      "overlay shut: T2 is lifted to the reverse level over its meter (%u); "
	      "the others are their meters", f.level[1]);
	make_playing(&in, on_beat, 60u);
	in.reverse_mask = 1u << 1;
	st_led_mvp_decide(&in, &f);
	CHECK(in.beat.in_pulse && f.level[1] == 0u && f.level[0] == 60u,
	      "ON the beat it blinks off -- the inverse of the beat pulse (%u)", f.level[1]);
	CHECK(f.level[ST_LED_S4] > 0u, "while S4 pulses on, as always");

	make_playing(&in, between, 60u);
	in.reverse_mask = 1u << 1;
	in.fx_open = true;
	in.fx_latched = 1u << 1;                 /* the ECHO, on the same button */
	in.fx_live = 1u << 1;
	in.fx_level_echo = 0u;
	st_led_mvp_decide(&in, &f);
	show("stem 2 reversed, overlay open, echo latched (same button)", &f);
	CHECK(f.level[1] == ST_LED_FX_FLOOR,
	      "overlay open, the echo engaged on T2: T2 is the echo's light and nothing "
	      "else (%u) -- the reverse glow is not laid over an effect's light",
	      f.level[1]);
	CHECK(f.level[ST_LED_SIDE_FIRST + 1] == 0u,
	      "and it has not moved to the side row either (st74): that row is the "
	      "song's (%u)", f.level[ST_LED_SIDE_FIRST + 1]);
	in.fx_latched = 0u;
	in.fx_live = 0u;
	st_led_mvp_decide(&in, &f);
	CHECK(f.level[1] == ST_LED_REVERSE && f.level[0] == 60u && f.level[2] == 60u,
	      "with no effect on that button the reverse is on T2, overlay open, exactly "
	      "as with it shut (%u)", f.level[1]);
	make_playing(&in, on_beat, 60u);
	in.reverse_mask = 1u << 1;
	in.fx_open = true;
	st_led_mvp_decide(&in, &f);
	CHECK(f.level[1] == 0u && f.level[0] == 60u, "and notched off on the beat");
	/* stopped: nothing claims a reverse the engine is not running */
	make_playing(&in, between, 0u);
	in.playing = false;
	in.reverse_mask = 0x0Fu;
	st_led_mvp_decide(&in, &f);
	for (i = 0; i < (int)ST_LED_TRACK_COUNT; i++) {
		CHECK(f.level[i] == 0u, "stopped: no reverse light on T%d", i + 1);
	}

	/* ---- A PARAMETER BEING MOVED: the side row is a bar ---- */
	{
		static const struct { uint8_t v; uint8_t s[4]; } bar[] = {
			{ 0u,  { ST_LED_FX_FLOOR, 0u, 0u, 0u } },
			{ 3u,  { 153u, 0u, 0u, 0u } },
			{ 5u,  { 255u, 0u, 0u, 0u } },
			{ 12u, { 255u, 255u, 102u, 0u } },
			{ 20u, { 255u, 255u, 255u, 255u } },
		};
		unsigned b;

		for (b = 0; b < sizeof(bar) / sizeof(bar[0]); b++) {
			make_playing(&in, between, 0u);
			in.fx_open = true;
			in.fx_param_show = true;
			in.fx_param_value = bar[b].v;
			st_led_mvp_decide(&in, &f);
			CHECK(memcmp(&f.level[ST_LED_SIDE_FIRST], bar[b].s, 4) == 0,
			      "parameter %u draws %u %u %u %u", bar[b].v,
			      f.level[4], f.level[5], f.level[6], f.level[7]);
		}
	}

	/* FX OUTRANKS SOLO while the overlay is open. */
	make_playing(&in, between, 200u);
	in.fx_open = true;
	in.solo_mask = 0x0Fu;
	st_led_mvp_decide(&in, &f);
	CHECK(f.level[0] == 200u && f.level[1] == 200u && f.level[2] == 200u && f.level[3] == 200u,
	      "a solo mask does NOT redraw the track row while the overlay is open: it is "
	      "still the four meters");

	/* ---- OVERLAY SHUT ---- */
	{
		st_led_frame_t shut_f, never_f, latched_f;

		make_playing(&in, between, 77u);
		in.loop_state = ST_LED_LOOP_LATCHED;
		st_led_mvp_decide(&in, &never_f);

		make_playing(&in, between, 77u);
		in.loop_state = ST_LED_LOOP_LATCHED;
		in.fx_open = false;
		in.fx_filter_pos = 17u;              /* the overlay's memory of itself */
		st_led_mvp_decide(&in, &shut_f);
		CHECK(memcmp(shut_f.level, never_f.level, ST_LED_COUNT) == 0,
		      "shut with nothing engaged: EXACTLY the frame of a device that "
		      "never opened it");

		in.fx_filter_pos = 0u;
		in.fx_latched = (1u << 0) | (1u << 3);
		in.fx_live = (1u << 0) | (1u << 3);
		in.fx_level_filter = 12u;
		in.fx_stutter_state = ST_LED_STUT_REPEAT;
		in.fx_stutter_phase = 2u;
		st_led_mvp_decide(&in, &latched_f);
		show("overlay shut, filter + stutter latched, loop latched", &latched_f);
		CHECK(memcmp(latched_f.level, never_f.level, ST_LED_TRACK_COUNT) == 0 &&
		      latched_f.level[ST_LED_S1] == never_f.level[ST_LED_S1] &&
		      latched_f.level[ST_LED_S4] == never_f.level[ST_LED_S4],
		      "shut with effects latched: the Track row, the loop marker and the "
		      "beat are untouched");
		CHECK(latched_f.level[ST_LED_S2] == fx_light_expect3(12u, ST_LED_FX_SIDE_FLOOR, ST_LED_FX_SIDE_MAX),
		      "S2 carries the tone effects -- here the filter's level (%u)",
		      latched_f.level[ST_LED_S2]);
		CHECK(latched_f.level[ST_LED_S3] == ST_LED_FX_SIDE_MAX,
		      "S3 the time effects -- here the stutter's flash (%u)",
		      latched_f.level[ST_LED_S3]);
		in.fx_stutter_phase = 10u;
		st_led_mvp_decide(&in, &latched_f);
		CHECK(latched_f.level[ST_LED_S3] == 0u, "which goes out on the fragment's second half");
	}

	/* ---- BOUNDED: no input combination over-drives a light ---- */
	{
		uint32_t seed = 0x1234567u, n, worst_fx = 0u;

		for (n = 0; n < 20000u; n++) {
			unsigned j;

			seed = seed * 1664525u + 1013904223u;
			make_playing(&in, (seed >> 4) % (64u * fpb), 0u);
			in.fx_open = true;
			in.fx_momentary = (uint8_t)(seed >> 8) & 0xFu;
			in.fx_latched = (uint8_t)(seed >> 12) & 0xFu;
			in.fx_live = (uint8_t)(seed >> 16) & 0xFu;
			in.fx_level_filter = (uint8_t)((seed >> 20) % 40u);
			in.fx_level_echo = (uint8_t)((seed >> 3) % 40u);
			in.fx_level_dirt = (uint8_t)((seed >> 7) % 40u);
			in.fx_stutter_state = (uint8_t)((seed >> 26) & 3u);
			in.fx_stutter_phase = (uint8_t)((seed >> 28) & 15u);
			st_led_mvp_decide(&in, &f);
			for (j = 0; j < 4u; j++) {
				if (f.level[j] > worst_fx) worst_fx = f.level[j];
			}
		}
		CHECK(worst_fx == ST_LED_FX_TRACK_MAX,
		      "20000 random rack states, levels beyond full scale included: no "
		      "effect light ever exceeds the cap (worst %u)", (unsigned)worst_fx);
	}
}

/* ==================== 5. immediate momentary solo ======================== */
static void case_solo(void)
{
	st_led_inputs_t in; st_led_frame_t f, before;
	uint32_t fpb = 24000u;
	uint32_t frame = 2u * fpb + (fpb / ST_BEAT_PULSE_DEN) / 2u;   /* beat 3 */

	g_cases++;
	printf("\n-- Immediate momentary solo (Track 2 held)\n");

	make_playing(&in, frame, 200u);
	st_led_mvp_decide(&in, &before);
	show("before press", &before);

	in.solo_mask = ST_LADDER_T2;    /* Track 2 */
	st_led_mvp_decide(&in, &f);
	show("Track 2 held", &f);
	CHECK(f.level[1] == ST_LED_MAX,
	      "the held stem is at MAXIMUM brightness -- never faint, never ghosted");
	CHECK(f.level[0] == 0u && f.level[2] == 0u && f.level[3] == 0u,
	      "every other Track LED is completely off");
	CHECK(f.level[ST_LED_S4] == before.level[ST_LED_S4],
	      "S4 keeps its tempo pulse under a solo -- solo overrides only the track row");

	in.solo_mask = 0u;
	st_led_mvp_decide(&in, &f);
	show("released", &f);
	CHECK(memcmp(&f, &before, sizeof(f)) == 0,
	      "release restores the beat/chase at the SAME song position -- the decision "
	      "holds no state, so nothing restarts");

	/* Solo outranks even a stopped transport -- and touches ONLY the track
	 * row, so the stopped-state battery gauge stays lit underneath it. */
	memset(&in, 0, sizeof(in));
	in.song_selected = true;
	in.solo_mask = ST_LADDER_T4;
	in.batt_state = ST_LED_BATT_CHARGER_ABSENT;
	in.batt_level = 3u;
	st_led_mvp_decide(&in, &f);
	show("solo while stopped, lv3", &f);
	CHECK(f.level[3] == ST_LED_MAX && f.level[0] == 0u,
	      "solo shows immediately even with the transport stopped");
	CHECK(side_gauge(&f, 3),
	      "and the stopped-state battery gauge stays on S1-S3 underneath it -- solo is a "
	      "Track-row override, never a side-row one");
}

/* ============ 5b. MULTI-STEM SOLO CHORDS on the Track row ================
 *
 * The LED row is driven by the SAME mask main.c hands the mixer, so a chord
 * is not a special case here -- more bits are set, more LEDs are lit, and
 * every Track that is not held is dark. ALL FIFTEEN masks are exercised:
 * physical measurement (docs/ladder-measured.json) shows the ladder resolves
 * every one of them, including the four containing both Track 3 and Track 4
 * that st15 wrongly declared undecodable.
 */
static void case_solo_chords(void)
{
	st_led_inputs_t in; st_led_frame_t f;
	uint32_t fpb = 24000u;
	uint32_t frame = (fpb / ST_BEAT_PULSE_DEN) / 2u;
	int i;
	/* Every multi-button mask the ladder resolves: 2 through 15 with more
	 * than one bit set. */
	const uint8_t chords[] = {
		0x3u, 0x5u, 0x6u, 0x7u, 0x9u, 0xAu, 0xBu,
		0xCu, 0xDu, 0xEu, 0xFu,
	};

	g_cases++;
	printf("\n-- Multi-stem solo chords (every decodable mask)\n");

	for (i = 0; i < (int)(sizeof(chords) / sizeof(chords[0])); i++) {
		uint8_t m = chords[i];
		char lbl[48];
		bool exact = true;
		int k, held = 0;

		make_playing(&in, frame, 128u);
		in.solo_mask = m;
		st_led_mvp_decide(&in, &f);
		snprintf(lbl, sizeof(lbl), "chord %c%c%c%c",
			 (m & ST_LADDER_T1) ? '1' : '0', (m & ST_LADDER_T2) ? '1' : '0',
			 (m & ST_LADDER_T3) ? '1' : '0', (m & ST_LADDER_T4) ? '1' : '0');
		show(lbl, &f);
		for (k = 0; k < (int)ST_LED_TRACK_COUNT; k++) {
			uint8_t want = ((m >> k) & 1u) ? ST_LED_MAX : 0u;

			if (f.level[k] != want) {
				exact = false;
			}
			if ((m >> k) & 1u) {
				held++;
			}
		}
		CHECK(exact,
		      "%s: exactly the %d held Track LEDs are at MAXIMUM and the rest are "
		      "completely dark -- no partial brightness, no beat pulse bleeding "
		      "through", lbl, held);
		CHECK(f.level[ST_LED_S4] == in.beat.envelope,
		      "%s: S4 keeps its tempo pulse -- a chord overrides the Track row only",
		      lbl);
	}

	/* ADD a finger: the existing member must not move. */
	make_playing(&in, frame, 128u);
	in.solo_mask = ST_LADDER_T1;
	st_led_mvp_decide(&in, &f);
	CHECK(f.level[0] == ST_LED_MAX && f.level[1] == 0u,
	      "T1 alone: only T1 lit");
	in.solo_mask = ST_LADDER_T1 | ST_LADDER_T2;
	st_led_mvp_decide(&in, &f);
	show("added T2 to T1", &f);
	CHECK(f.level[0] == ST_LED_MAX && f.level[1] == ST_LED_MAX &&
	      f.level[2] == 0u && f.level[3] == 0u,
	      "adding Track 2 lights T2 and leaves T1 exactly where it was");

	/* REMOVE one member: the survivor stays lit, the leaver goes dark. */
	in.solo_mask = ST_LADDER_T2;
	st_led_mvp_decide(&in, &f);
	show("released T1, T2 held", &f);
	CHECK(f.level[0] == 0u && f.level[1] == ST_LED_MAX,
	      "releasing Track 1 darkens only T1 -- Track 2 is still soloed and still lit");

	/* RELEASE ALL: straight back to the beat/chase at the current phase, not
	 * to some restart or a blank row. */
	{
		st_led_frame_t normal;

		make_playing(&in, frame, 128u);
		in.solo_mask = 0u;
		st_led_mvp_decide(&in, &normal);
		in.solo_mask = ST_LADDER_T1 | ST_LADDER_T2 | ST_LADDER_T4;
		st_led_mvp_decide(&in, &f);
		in.solo_mask = 0u;
		st_led_mvp_decide(&in, &f);
		show("all released", &f);
		CHECK(memcmp(&f, &normal, sizeof(f)) == 0,
		      "releasing every Track restores the normal playback animation at the "
		      "SAME musical phase -- the decision holds no state, so nothing restarts");
	}
}

/* ======================= 6. charging gauge =============================== */
static void case_charging(void)
{
	st_led_inputs_t in; st_led_frame_t f;

	g_cases++;
	printf("\n-- Charging gauge (stopped)\n");
	memset(&in, 0, sizeof(in));
	in.song_selected = true;
	in.batt_state = ST_LED_BATT_CHARGING;
	in.batt_level = 2u;

	in.batt_blink_on = true;
	st_led_mvp_decide(&in, &f);
	show("charging lv2, blink on", &f);
	CHECK(f.level[ST_LED_S1] == ST_LED_MAX, "completed step S1 stays solid");
	CHECK(f.level[ST_LED_S2] == ST_LED_MAX, "the current step S2 is lit on the on-phase");

	in.batt_blink_on = false;
	st_led_mvp_decide(&in, &f);
	show("charging lv2, blink off", &f);
	CHECK(f.level[ST_LED_S1] == ST_LED_MAX, "S1 does NOT blink with it");
	CHECK(f.level[ST_LED_S2] == 0u, "only the current step blinks");
	CHECK(tracks_all(&f, 0u), "Track LEDs stay off while charging and stopped");

	in.batt_state = ST_LED_BATT_CHARGE_COMPLETE;
	st_led_mvp_decide(&in, &f);
	show("fully charged", &f);
	CHECK(side_all(&f, ST_LED_MAX), "fully charged leaves all four side LEDs solid");

	/* Playback outranks the charging display. */
	{
		uint32_t fpb = 24000u;

		make_playing(&in, (fpb / ST_BEAT_PULSE_DEN) / 2u, 128u);
		in.batt_state = ST_LED_BATT_CHARGING;
		in.batt_level = 2u;
		st_led_mvp_decide(&in, &f);
		show("playing while charging", &f);
		CHECK(f.level[ST_LED_S1] == 0u && f.level[ST_LED_S2] == 0u &&
		      f.level[ST_LED_S3] == 0u,
		      "playback outranks charging: S1-S3 off");
		CHECK(f.level[ST_LED_S4] == in.beat.envelope, "only S4 pulses with tempo");
	}
}

/* ========================== 7. transfer ================================== */
static void case_transfer(void)
{
	st_led_inputs_t in; st_led_frame_t f;

	g_cases++;
	printf("\n-- Transfer\n");
	memset(&in, 0, sizeof(in));
	in.song_selected = true;
	in.transfer_active = true;
	in.batt_state = ST_LED_BATT_CHARGING;   /* would otherwise paint the side row */
	in.batt_level = 3u;

	in.transfer_blink_on = true;
	in.batt_blink_on = true;
	st_led_mvp_decide(&in, &f);
	show("transfer, blink on", &f);
	CHECK(tracks_all(&f, ST_LED_MAX), "all four Track LEDs blink together");
	CHECK(f.level[ST_LED_S1] == ST_LED_MAX && f.level[ST_LED_S2] == ST_LED_MAX &&
	      f.level[ST_LED_S3] == ST_LED_MAX && f.level[ST_LED_S4] == 0u,
	      "the side row KEEPS the battery gauge through a transfer (S1-S3 at level 3) -- "
	      "the four blinking Track LEDs are the transfer indication, and a transfer is a "
	      "powered-on not-playing state like any other");

	in.transfer_blink_on = false;
	st_led_mvp_decide(&in, &f);
	show("transfer, blink off", &f);
	CHECK(tracks_all(&f, 0u), "and go dark together");
	CHECK(f.level[ST_LED_S1] == ST_LED_MAX && f.level[ST_LED_S3] == ST_LED_MAX,
	      "the gauge does NOT blink with the Track row -- the two are independent");

	/* Charging through a transfer: the current step keeps blinking. ADC
	 * sampling is paused during a transfer, so this is the STICKY last
	 * trustworthy reading being displayed, which is the intent. */
	in.batt_blink_on = false;
	st_led_mvp_decide(&in, &f);
	show("transfer, charging off-phase", &f);
	CHECK(f.level[ST_LED_S3] == 0u && f.level[ST_LED_S2] == ST_LED_MAX,
	      "mid-transfer the charging step S3 still blinks while completed steps stay "
	      "solid -- charge progress is not frozen by the transfer");

	/* Not charging, mid-transfer: a continuous, non-blinking gauge. */
	in.batt_state = ST_LED_BATT_CHARGER_ABSENT;
	st_led_mvp_decide(&in, &f);
	show("transfer, on battery", &f);
	CHECK(side_gauge(&f, 3), "on battery mid-transfer the gauge is solid S1-S3, no blink");

	/* An untrusted reading is still never fabricated, transfer or not. */
	in.batt_state = ST_LED_BATT_UNAVAILABLE;
	in.batt_level = 0u;
	st_led_mvp_decide(&in, &f);
	show("transfer, no reading", &f);
	CHECK(side_all(&f, 0u), "an untrusted gauge stays dark through a transfer too");
}

/* ======================= 8. power-off sequence =========================== */
static void case_shutdown(void)
{
	st_led_inputs_t in; st_led_frame_t f;

	g_cases++;
	printf("\n-- Power-off sequence\n");
	memset(&in, 0, sizeof(in));
	in.sequence = ST_LED_SEQ_SHUTDOWN;
	/* Deliberately assert states that must NOT show through: shutdown is
	 * the highest priority there is. */
	in.playing = true;
	in.song_selected = true;
	in.transfer_active = true;
	in.solo_mask = ST_LADDER_MASK_ALL;
	in.batt_state = ST_LED_BATT_CHARGING;
	in.batt_level = 2u;

	in.sequence_ms = 0u;
	st_led_mvp_decide(&in, &f);
	show("t=0 flash + blink", &f);
	CHECK(side_all(&f, ST_LED_MAX), "all four side LEDs flash together");
	CHECK(tracks_all(&f, ST_LED_MAX),
	      "all four Track LEDs blink once -- outranking playing, transfer AND solo");

	in.sequence_ms = ST_LED_TRACK_BLINK_MS;
	st_led_mvp_decide(&in, &f);
	CHECK(tracks_all(&f, 0u), "the Track blink ends dark");

	in.sequence_ms = ST_LED_SIDE_HOLD_MS + (ST_LED_SIDE_FADE_MS / 2u);
	st_led_mvp_decide(&in, &f);
	show("mid-fade", &f);
	CHECK(f.level[ST_LED_S1] > 0u && f.level[ST_LED_S1] < ST_LED_MAX,
	      "the side row fades rather than snapping off");

	in.sequence_ms = ST_LED_SHUTDOWN_TOTAL_MS;
	st_led_mvp_decide(&in, &f);
	show("sequence end", &f);
	CHECK(tracks_all(&f, 0u) && side_all(&f, 0u),
	      "the sequence ends with every LED dark, before SYSTEM_OFF may be entered");
}

/* ====================== 9. priority + invariants ========================= */
static void case_priority(void)
{
	st_led_inputs_t in; st_led_frame_t f;

	g_cases++;
	printf("\n-- Priority order and invariants\n");

	/* Boot outranks transfer and playing. */
	memset(&in, 0, sizeof(in));
	in.sequence = ST_LED_SEQ_BOOT;
	in.sequence_ms = 0u;
	in.transfer_active = true;
	in.playing = true;
	in.song_selected = true;
	st_led_mvp_decide(&in, &f);
	CHECK(side_all(&f, ST_LED_MAX),
	      "boot outranks transfer and playing (side row full at t=0)");

	/* Transfer outranks solo and playing. */
	memset(&in, 0, sizeof(in));
	in.transfer_active = true;
	in.transfer_blink_on = false;
	in.solo_mask = ST_LADDER_T1;
	in.playing = true;
	in.song_selected = true;
	st_led_mvp_decide(&in, &f);
	CHECK(tracks_all(&f, 0u), "transfer outranks solo (blink-off phase wins over T1)");

	/* No LED left unassigned. A zeroed input is the never-seeded gauge
	 * (batt_level 0, state UNAVAILABLE), so the correct frame really is
	 * all-dark -- and every one of the eight must be WRITTEN to get there,
	 * not merely left holding the 0xEE this pre-fills. */
	memset(&in, 0, sizeof(in));
	memset(&f, 0xEE, sizeof(f));
	st_led_mvp_decide(&in, &f);
	CHECK(side_all(&f, 0u) && tracks_all(&f, 0u),
	      "an unseeded, stopped device assigns all eight explicitly -- no LED carries a "
	      "previous value");

	/* Stopped with a TRUSTWORTHY gauge is the common case, and it must not
	 * be reachable by accident from a stale frame either. */
	memset(&in, 0, sizeof(in));
	in.batt_state = ST_LED_BATT_CHARGER_ABSENT;
	in.batt_level = 2u;
	memset(&f, 0xEE, sizeof(f));
	st_led_mvp_decide(&in, &f);
	CHECK(side_gauge(&f, 2) && tracks_all(&f, 0u),
	      "stopped at level 2 writes S1-S2 lit, S3-S4 dark and all four Track LEDs dark, "
	      "overwriting every stale byte");

	/* Purity. */
	{
		st_led_frame_t a, b;
		int n;

		make_playing(&in, 24000u + 1000u, 90u);
		st_led_mvp_decide(&in, &a);
		for (n = 0; n < 50; n++) {
			st_led_mvp_decide(&in, &b);
		}
		CHECK(memcmp(&a, &b, sizeof(a)) == 0,
		      "the decision is pure: 50 identical calls give an identical frame");
	}
}

/* ------------------------------------------------------------------ */
/* st72: THE HAND ON THE TAPE                                          */
/* ------------------------------------------------------------------ */
static void case_scratch(void)
{
	st_led_inputs_t in;
	st_led_frame_t plain, f;
	unsigned i, k;
	static const struct {
		int8_t dir;
		bool   scrub;
		uint8_t want[4];
		const char *what;
	} pat[] = {
		{  0, false, { 0u, ST_LED_SCR_REST, ST_LED_SCR_REST, 0u }, "held still" },
		{  1, false, { 0u, 0u, ST_LED_SCR_MOVE, 0u },              "forward" },
		{  1, true,  { 0u, 0u, ST_LED_SCR_MOVE, ST_LED_SCR_MOVE }, "forward, scrub" },
		{ -1, false, { 0u, ST_LED_SCR_MOVE, 0u, 0u },              "backward" },
		{ -1, true,  { ST_LED_SCR_MOVE, ST_LED_SCR_MOVE, 0u, 0u }, "backward, scrub" },
	};

	g_cases++;
	printf("\n-- Master scratch (st72): the side row says what the tape is doing; the "
	       "Track row carries on; the loop chase follows the tape's own position\n");

	/* every state, over ordinary playback, a loop, and the overlay */
	for (k = 0; k < 3u; k++) {
		make_playing(&in, 48000u * 7u + 1234u, 120u);
		if (k >= 1u) {
			in.loop_state = ST_LED_LOOP_LATCHED;
		}
		if (k == 2u) {
			in.fx_open = true;
			in.fx_latched = 0x2u;
			in.fx_live = 0x2u;
			in.fx_level_echo = 9u;
			in.reverse_mask = 0x1u;
		}
		st_led_mvp_decide(&in, &plain);
		for (i = 0; i < sizeof(pat) / sizeof(pat[0]); i++) {
			unsigned j, side_bad = 0, track_bad = 0;

			in.scr_on = true;
			in.scr_dir = pat[i].dir;
			in.scr_scrub = pat[i].scrub;
			st_led_mvp_decide(&in, &f);
			if (k == 0u) {
				show(pat[i].what, &f);
			}
			for (j = 0; j < 4u; j++) {
				if (f.level[ST_LED_SIDE_FIRST + j] != pat[i].want[j]) {
					side_bad++;
				}
				if (f.level[ST_LED_TRACK_FIRST + j] != plain.level[ST_LED_TRACK_FIRST + j]) {
					track_bad++;
				}
			}
			CHECK(side_bad == 0u, "%s (context %u): the side row is the pattern "
			      "(%u %u %u %u)", pat[i].what, k, f.level[4], f.level[5], f.level[6],
			      f.level[7]);
			CHECK(track_bad == 0u, "%s (context %u): the Track row is exactly what it was",
			      pat[i].what, k);
		}
		in.scr_on = false;
		in.scr_dir = 1;                 /* stale fields mean nothing with the hand off */
		in.scr_scrub = true;
		st_led_mvp_decide(&in, &f);
		CHECK(memcmp(&f, &plain, sizeof(f)) == 0,
		      "context %u: with the hand off the frame is the ordinary one again", k);
	}

	/* the five states are five different pictures */
	{
		st_led_frame_t fr[5];
		unsigned a, b, same = 0;

		make_playing(&in, 48000u * 3u, 90u);
		in.scr_on = true;
		for (i = 0; i < 5u; i++) {
			in.scr_dir = pat[i].dir;
			in.scr_scrub = pat[i].scrub;
			st_led_mvp_decide(&in, &fr[i]);
		}
		for (a = 0; a < 5u; a++) {
			for (b = a + 1u; b < 5u; b++) {
				if (memcmp(&fr[a].level[ST_LED_SIDE_FIRST],
					   &fr[b].level[ST_LED_SIDE_FIRST], 4u) == 0) {
					same++;
				}
			}
		}
		CHECK(same == 0u, "the five scratch states are five different side rows (%u alike)", same);
	}

	/* THE CHASE IS THE TAPE'S POSITION. With a loop running, walk the
	 * song frame BACKWARD a beat at a time, as the hand does: the chase
	 * LED must walk backward with it, and with the frame held it must not
	 * move -- this layer has no clock to move it with. */
	{
		int prev = -1, moved_back = 0, moved_fwd = 0;
		const uint32_t fpb = 24000u;      /* make_playing()'s tempo: 120 BPM */
		st_led_frame_t f0, f1;

		for (i = 0; i < 9u; i++) {
			int at = -1;
			unsigned j;

			make_playing(&in, fpb * (40u - i) + 200u, 0u);
			in.loop_state = ST_LED_LOOP_LATCHED;
			in.scr_on = true;
			in.scr_dir = -1;
			st_led_mvp_decide(&in, &f);
			for (j = 0; j < 4u; j++) {
				if (f.level[j] == ST_LED_MAX) {
					at = (int)j;
				}
			}
			if (prev >= 0 && at >= 0) {
				if (at == (prev + 3) % 4) {
					moved_back++;
				} else if (at == (prev + 1) % 4) {
					moved_fwd++;
				}
			}
			prev = at;
		}
		CHECK(moved_back == 8 && moved_fwd == 0,
		      "the tape going back a beat at a time: the chase stepped back %d times "
		      "and forward %d (want 8 and 0)", moved_back, moved_fwd);
		make_playing(&in, fpb * 17u + 5000u, 0u);
		in.loop_state = ST_LED_LOOP_LATCHED;
		in.scr_on = true;
		in.scr_dir = 0;
		st_led_mvp_decide(&in, &f0);
		st_led_mvp_decide(&in, &f1);
		CHECK(memcmp(&f0, &f1, sizeof(f0)) == 0,
		      "the tape held still: two frames in a row are identical");
	}

	/* not while stopped, and never over the boot or shutdown sequence */
	make_playing(&in, 48000u, 100u);
	in.playing = false;
	st_led_mvp_decide(&in, &plain);
	in.scr_on = true;
	in.scr_dir = -1;
	st_led_mvp_decide(&in, &f);
	CHECK(memcmp(&f, &plain, sizeof(f)) == 0, "stopped: the scratch layer draws nothing");
	make_playing(&in, 48000u, 100u);
	in.sequence = ST_LED_SEQ_SHUTDOWN;
	in.sequence_ms = 50u;
	st_led_mvp_decide(&in, &plain);
	in.scr_on = true;
	in.scr_dir = 1;
	st_led_mvp_decide(&in, &f);
	CHECK(memcmp(&f, &plain, sizeof(f)) == 0,
	      "the shutdown animation is not drawn over by the scratch layer");
}

/* ---- st78: song navigation -------------------------------------------- */
static void case_song_nav(void)
{
	st_led_inputs_t in;
	st_led_frame_t f, plain;
	unsigned ctx, ms, j;

	g_cases++;
	printf("\n-- Song navigation (st78): a confirmation on the Track row only; the side "
	       "row and everything after it are untouched\n");

	/* The timings the companion's animated guide is drawn from. */
	CHECK(ST_LED_NAV_STEP_MS == 45u && ST_LED_NAV_CHASE_MS == 180u,
	      "next / previous: 45 ms a light, 180 ms in all");
	CHECK(ST_LED_NAV_BAR_MS == 50u && ST_LED_NAV_RESTART_MS == 200u,
	      "restart: 50 ms a stage, 200 ms in all");
	CHECK(ST_LED_NAV_BLINK_MS == 80u && ST_LED_NAV_EMPTY_MS == 240u, "empty: 80 on / 80 off / 80 on");
	CHECK(ST_LED_NAV_FAIL_MS == 50u && ST_LED_NAV_FAILED_MS == 250u, "failed: three 50 ms flashes, 250 ms");

	for (ctx = 0; ctx < 3u; ctx++) {
		unsigned side_bad = 0, shape_bad = 0, seen[4] = { 0, 0, 0, 0 };
		int last = -1, order_bad = 0;

		if (ctx == 0u) {
			make_playing(&in, 48000u * 9u + 4321u, 140u);
		} else {
			memset(&in, 0, sizeof(in));
			in.song_selected = (ctx == 1u);
			in.batt_state = ST_LED_BATT_CHARGER_ABSENT;
			in.batt_level = 3u;
		}
		st_led_mvp_decide(&in, &plain);

		/* NEXT: exactly one Track LED at a time, T1 -> T4 */
		in.nav_kind = ST_LED_NAV_NEXT;
		for (ms = 0; ms < ST_LED_NAV_CHASE_MS; ms++) {
			int lit = -1, n = 0;

			in.nav_ms = ms;
			st_led_mvp_decide(&in, &f);
			for (j = 0; j < 4u; j++) {
				if (f.level[ST_LED_TRACK_FIRST + j] == ST_LED_MAX) {
					lit = (int)j;
					n++;
				} else if (f.level[ST_LED_TRACK_FIRST + j] != 0u) {
					shape_bad++;
				}
				if (f.level[ST_LED_SIDE_FIRST + j] != plain.level[ST_LED_SIDE_FIRST + j]) {
					side_bad++;
				}
			}
			if (n != 1) {
				shape_bad++;
			} else {
				seen[lit]++;
				if (lit < last) {
					order_bad++;
				}
				last = lit;
			}
			if (ctx == 0u && ms % ST_LED_NAV_STEP_MS == 0u) {
				show("next", &f);
			}
		}
		CHECK(shape_bad == 0u, "context %u, NEXT: exactly one Track LED lit on every frame", ctx);
		CHECK(order_bad == 0 && seen[0] == ST_LED_NAV_STEP_MS && seen[1] == ST_LED_NAV_STEP_MS &&
		      seen[2] == ST_LED_NAV_STEP_MS && seen[3] == ST_LED_NAV_STEP_MS,
		      "context %u, NEXT: T1 -> T2 -> T3 -> T4, %u ms each", ctx, ST_LED_NAV_STEP_MS);
		CHECK(side_bad == 0u, "context %u, NEXT: the side row is exactly what it was", ctx);
		in.nav_ms = ST_LED_NAV_CHASE_MS;
		st_led_mvp_decide(&in, &f);
		CHECK(memcmp(&f, &plain, sizeof(f)) == 0,
		      "context %u, NEXT: at %u ms the frame is exactly the one underneath", ctx,
		      ST_LED_NAV_CHASE_MS);

		/* PREVIOUS: the mirror image */
		in.nav_kind = ST_LED_NAV_PREV;
		last = 4;
		order_bad = 0;
		shape_bad = 0;
		for (ms = 0; ms < ST_LED_NAV_CHASE_MS; ms++) {
			int lit = -1, n = 0;

			in.nav_ms = ms;
			st_led_mvp_decide(&in, &f);
			for (j = 0; j < 4u; j++) {
				if (f.level[ST_LED_TRACK_FIRST + j] == ST_LED_MAX) {
					lit = (int)j;
					n++;
				}
			}
			if (n != 1) {
				shape_bad++;
			} else if (lit > last) {
				order_bad++;
			}
			last = lit;
			if (ctx == 0u && ms % ST_LED_NAV_STEP_MS == 0u) {
				show("previous", &f);
			}
		}
		CHECK(shape_bad == 0u && order_bad == 0 && last == 0,
		      "context %u, PREVIOUS: one light, T4 -> T3 -> T2 -> T1", ctx);

		/* RESTART: a bar collapsing toward T1 -- never the single moving dot */
		in.nav_kind = ST_LED_NAV_RESTART;
		{
			static const uint8_t want[4][4] = {
				{ 255, 255, 255, 255 }, { 255, 255, 255, 0 },
				{ 255, 255, 0, 0 },     { 255, 0, 0, 0 },
			};
			unsigned bad = 0;

			for (ms = 0; ms < ST_LED_NAV_RESTART_MS; ms++) {
				in.nav_ms = ms;
				st_led_mvp_decide(&in, &f);
				if (memcmp(f.level, want[ms / ST_LED_NAV_BAR_MS], 4u) != 0) {
					bad++;
				}
				if (ctx == 0u && ms % ST_LED_NAV_BAR_MS == 0u) {
					show("restart", &f);
				}
			}
			CHECK(bad == 0u, "context %u, RESTART: T1234, T123, T12, T1 -- %u ms each", ctx,
			      ST_LED_NAV_BAR_MS);
			in.nav_ms = 0u;
			st_led_mvp_decide(&in, &f);
			CHECK(tracks_all(&f, ST_LED_MAX),
			      "context %u, RESTART opens with all four -- not a chase's single LED", ctx);
		}

		/* EMPTY: the two outer LEDs, twice */
		in.nav_kind = ST_LED_NAV_EMPTY;
		{
			unsigned bad = 0;

			for (ms = 0; ms < ST_LED_NAV_EMPTY_MS; ms++) {
				const uint8_t lv = ((ms / ST_LED_NAV_BLINK_MS) % 2u == 0u) ? ST_LED_MAX : 0u;

				in.nav_ms = ms;
				st_led_mvp_decide(&in, &f);
				if (f.level[0] != lv || f.level[3] != lv || f.level[1] != 0u ||
				    f.level[2] != 0u) {
					bad++;
				}
			}
			CHECK(bad == 0u, "context %u, EMPTY: T1 + T4 on / off / on, T2 and T3 dark", ctx);
		}

		/* FAILED: all four, three flashes */
		in.nav_kind = ST_LED_NAV_FAILED;
		{
			unsigned bad = 0, rises = 0;
			uint8_t prev = 0u;

			for (ms = 0; ms < ST_LED_NAV_FAILED_MS; ms++) {
				in.nav_ms = ms;
				st_led_mvp_decide(&in, &f);
				if (!tracks_all(&f, f.level[0]) ||
				    (f.level[0] != 0u && f.level[0] != ST_LED_MAX)) {
					bad++;
				}
				if (f.level[0] != 0u && prev == 0u) {
					rises++;
				}
				prev = f.level[0];
			}
			CHECK(bad == 0u && rises == 3u, "context %u, FAILED: all four together, three flashes (%u)",
			      ctx, rises);
		}

		/* LOADING: only once the confirmation is over */
		in.nav_kind = ST_LED_NAV_NEXT;
		in.nav_loading = true;
		in.nav_ms = ST_LED_NAV_CHASE_MS - 1u;
		st_led_mvp_decide(&in, &f);
		CHECK(f.level[3] == ST_LED_MAX && f.level[1] == 0u,
		      "context %u, LOADING does not interrupt the confirmation", ctx);
		in.nav_ms = ST_LED_NAV_CHASE_MS;
		st_led_mvp_decide(&in, &f);
		CHECK(f.level[0] == 0u && f.level[1] == ST_LED_NAV_LOADING &&
		      f.level[2] == ST_LED_NAV_LOADING && f.level[3] == 0u,
		      "context %u, LOADING: T2 + T3 at %u once it has run", ctx, ST_LED_NAV_LOADING);
		in.nav_loading = false;
		st_led_mvp_decide(&in, &f);
		CHECK(memcmp(&f, &plain, sizeof(f)) == 0, "context %u, and nothing once the song is in", ctx);
		in.nav_kind = ST_LED_NAV_NONE;
	}

	/* Power-off, power-on and transfer still outrank it. */
	memset(&in, 0, sizeof(in));
	in.nav_kind = ST_LED_NAV_FAILED;
	in.nav_loading = true;
	in.sequence = ST_LED_SEQ_SHUTDOWN;
	in.sequence_ms = ST_LED_TRACK_BLINK_MS + 10u;
	st_led_mvp_decide(&in, &f);
	CHECK(tracks_all(&f, 0u), "the power-off sequence is not drawn over");
	in.sequence = ST_LED_SEQ_NONE;
	in.transfer_active = true;
	in.transfer_blink_on = false;
	st_led_mvp_decide(&in, &f);
	CHECK(tracks_all(&f, 0u), "nor is the transfer indication");
}

/* ---- st77: a hand on ONE stem ------------------------------------------ */
static void case_stem_scratch(void)
{
	st_led_inputs_t in;
	st_led_frame_t f, plain;
	unsigned k, d, ctx;

	g_cases++;
	printf("\n-- Independent stem scratch (st77): the stem's Track LED is held steady, "
	       "the side row says which way, nothing else changes\n");

	for (ctx = 0; ctx < 3u; ctx++) {
		make_playing(&in, 48000u * 9u + 4321u, 140u);
		if (ctx >= 1u) {
			in.loop_state = ST_LED_LOOP_LATCHED;
		}
		if (ctx == 2u) {
			in.reverse_mask = 0x8u;
		}
		st_led_mvp_decide(&in, &plain);
		for (k = 0; k < 4u; k++) {
			for (d = 0; d < 3u; d++) {
				static const int8_t dirs[3] = { 0, 1, -1 };
				const uint8_t want_trk = dirs[d] ? ST_LED_SCR_MOVE : ST_LED_SCR_REST;
				const uint8_t want_side[4] = {
					0u,
					(dirs[d] < 0) ? ST_LED_SCR_MOVE : (dirs[d] > 0) ? 0u : ST_LED_SCR_REST,
					(dirs[d] > 0) ? ST_LED_SCR_MOVE : (dirs[d] < 0) ? 0u : ST_LED_SCR_REST,
					0u,
				};
				unsigned j, others_bad = 0, side_bad = 0;

				in.sscr_on = true;
				in.sscr_stem = (uint8_t)k;
				in.sscr_dir = dirs[d];
				st_led_mvp_decide(&in, &f);
				if (ctx == 0u && k == 2u) {
					show(dirs[d] == 0 ? "stem 3 held still"
					     : dirs[d] > 0 ? "stem 3 forward" : "stem 3 backward", &f);
				}
				for (j = 0; j < 4u; j++) {
					if (j != k && f.level[ST_LED_TRACK_FIRST + j] !=
						      plain.level[ST_LED_TRACK_FIRST + j]) {
						others_bad++;
					}
					if (f.level[ST_LED_SIDE_FIRST + j] != want_side[j]) {
						side_bad++;
					}
				}
				CHECK(f.level[ST_LED_TRACK_FIRST + k] == want_trk,
				      "context %u, stem %u, dir %d: its Track LED is %u (want %u)",
				      ctx, k, (int)dirs[d], f.level[ST_LED_TRACK_FIRST + k], want_trk);
				CHECK(others_bad == 0u, "context %u, stem %u, dir %d: the other three "
				      "Track LEDs are exactly what they were", ctx, k, (int)dirs[d]);
				CHECK(side_bad == 0u, "context %u, stem %u, dir %d: the side row says "
				      "which way (%u %u %u %u)", ctx, k, (int)dirs[d], f.level[4],
				      f.level[5], f.level[6], f.level[7]);
			}
		}
		/* the hand off: stale fields mean nothing, and the frame is back */
		in.sscr_on = false;
		in.sscr_stem = 3u;
		in.sscr_dir = -1;
		st_led_mvp_decide(&in, &f);
		CHECK(memcmp(&f, &plain, sizeof(f)) == 0,
		      "context %u: with the hand off the frame is the ordinary one again", ctx);
	}

	/* four stems are four different pictures */
	{
		st_led_frame_t fr[4];
		unsigned a, b, same = 0;

		make_playing(&in, 48000u * 2u, 0u);
		in.sscr_on = true;
		in.sscr_dir = 1;
		for (k = 0; k < 4u; k++) {
			in.sscr_stem = (uint8_t)k;
			st_led_mvp_decide(&in, &fr[k]);
		}
		for (a = 0; a < 4u; a++) {
			for (b = a + 1u; b < 4u; b++) {
				if (memcmp(&fr[a], &fr[b], sizeof(fr[a])) == 0) {
					same++;
				}
			}
		}
		CHECK(same == 0u, "each stem under the hand is its own picture (%u alike)", same);
	}

	/* master scratch outranks it: with both reported, the frame is master
	 * scratch's own */
	make_playing(&in, 48000u * 5u, 100u);
	in.scr_on = true;
	in.scr_dir = -1;
	in.scr_scrub = true;
	st_led_mvp_decide(&in, &plain);
	in.sscr_on = true;
	in.sscr_stem = 1u;
	in.sscr_dir = 1;
	st_led_mvp_decide(&in, &f);
	CHECK(memcmp(&f, &plain, sizeof(f)) == 0,
	      "with a master scratch on, the stem layer draws nothing");

	/* the overlay open and an engaged effect on that stem's LED: the
	 * effect keeps it, the side row still says which way */
	make_playing(&in, 48000u * 6u, 100u);
	in.fx_open = true;
	in.fx_latched = 0x2u;
	in.fx_live = 0x2u;
	in.fx_level_echo = 9u;
	st_led_mvp_decide(&in, &plain);
	in.sscr_on = true;
	in.sscr_stem = 1u;
	in.sscr_dir = 1;
	st_led_mvp_decide(&in, &f);
	CHECK(f.level[ST_LED_TRACK_FIRST + 1u] == plain.level[ST_LED_TRACK_FIRST + 1u],
	      "overlay open, the echo engaged on Track 2: the effect keeps that LED");
	in.sscr_stem = 3u;
	st_led_mvp_decide(&in, &f);
	CHECK(f.level[ST_LED_TRACK_FIRST + 3u] == ST_LED_SCR_MOVE,
	      "overlay open: a stem whose LED no effect holds is shown");

	/* the FX acknowledgement is still the topmost thing drawn */
	make_playing(&in, 48000u * 6u, 100u);
	in.sscr_on = true;
	in.sscr_stem = 0u;
	in.sscr_dir = 1;
	in.fx_ack_on = true;
	in.fx_ack_all = true;
	in.fx_ack_ms = ST_LED_ACK_GUARD_MS + 1u;
	st_led_mvp_decide(&in, &f);
	for (k = 0; k < ST_LED_COUNT; k++) {
		if (f.level[k] != ST_LED_MAX) {
			break;
		}
	}
	CHECK(k == ST_LED_COUNT, "an FX acknowledgement is drawn over the stem layer, all eight");

	/* not while stopped, and never over the shutdown sequence */
	make_playing(&in, 48000u, 100u);
	in.playing = false;
	st_led_mvp_decide(&in, &plain);
	in.sscr_on = true;
	in.sscr_stem = 2u;
	st_led_mvp_decide(&in, &f);
	CHECK(memcmp(&f, &plain, sizeof(f)) == 0, "stopped: the stem layer draws nothing");
	make_playing(&in, 48000u, 100u);
	in.sequence = ST_LED_SEQ_SHUTDOWN;
	in.sequence_ms = 50u;
	st_led_mvp_decide(&in, &plain);
	in.sscr_on = true;
	in.sscr_stem = 2u;
	in.sscr_dir = 1;
	st_led_mvp_decide(&in, &f);
	CHECK(memcmp(&f, &plain, sizeof(f)) == 0,
	      "the shutdown animation is not drawn over by the stem layer");
}

/* ---- st73: contrast, the stutter on a shared LED, effects under the hand,
 * and the FX target acknowledgement ------------------------------------- */
static void case_st73(void)
{
	st_led_inputs_t in;
	st_led_frame_t f, plain;
	const uint32_t fpb = 24000u;
	const uint32_t between = 1u * fpb + (fpb * 3u) / 4u;
	unsigned i;

	g_cases++;
	printf("\n-- st73: effect lights with real contrast; the stutter is not hidden by "
	       "the echo; effects stay lit under the hand; two flashes acknowledge an FX "
	       "target\n");

	/* ---- CONTRAST. The echo's tail, each repeat 6 dB under the last. */
	{
		uint8_t lv[5];

		make_playing(&in, between, 0u);
		in.fx_open = true;
		in.fx_live = 1u << 1;
		for (i = 0; i < 5u; i++) {
			in.fx_level_echo = (uint8_t)(16u - 4u * i);
			st_led_mvp_decide(&in, &f);
			lv[i] = f.level[1];
		}
		printf("    echo repeats at 0 / -6 / -12 / -18 / -24 dB: %u %u %u %u %u\n", lv[0],
		       lv[1], lv[2], lv[3], lv[4]);
		CHECK(lv[0] == ST_LED_FX_TRACK_MAX && lv[4] == 0u,
		      "the loudest repeat is full (%u) and the bottom of the window dark (%u)",
		      lv[0], lv[4]);
		CHECK(lv[0] >= lv[1] + 60u && lv[1] >= lv[2] + 40u && lv[2] > lv[3] && lv[3] > lv[4],
		      "each repeat is visibly dimmer than the one before (%u %u %u %u %u)",
		      lv[0], lv[1], lv[2], lv[3], lv[4]);
		CHECK((unsigned)lv[0] >= 3u * lv[2],
		      "a repeat 12 dB down is under a third of the brightness (%u vs %u) -- "
		      "st72 drew it at half", lv[2], lv[0]);
	}
	/* a transient stands clear of the sustain: engaged, floor included */
	{
		uint8_t sustain, hit;

		make_playing(&in, between, 0u);
		in.fx_open = true;
		in.fx_latched = 1u << 2;
		in.fx_live = 1u << 2;
		in.fx_level_dirt = 8u;                   /* a steady driven signal (st_fx.c) */
		st_led_mvp_decide(&in, &f);
		sustain = f.level[2];
		in.fx_level_dirt = 16u;                  /* a note arriving */
		st_led_mvp_decide(&in, &f);
		hit = f.level[2];
		CHECK(sustain > ST_LED_FX_FLOOR && sustain < 120u && hit == ST_LED_FX_TRACK_MAX &&
		      (unsigned)hit >= 2u * sustain,
		      "distortion: a steady signal is %u, an arriving note %u -- at least "
		      "twice as bright", sustain, hit);
	}

	/* ---- THE STUTTER ON S3, with the echo sounding too (overlay shut). */
	make_playing(&in, between, 0u);
	in.fx_latched = (1u << 1) | (1u << 3);
	in.fx_live = (1u << 1) | (1u << 3);
	in.fx_level_echo = 16u;
	in.fx_stutter_state = ST_LED_STUT_REPEAT;
	in.fx_stutter_phase = 3u;
	st_led_mvp_decide(&in, &f);
	CHECK(f.level[ST_LED_S3] == ST_LED_FX_SIDE_MAX, "stutter flash on: S3 full (%u)",
	      f.level[ST_LED_S3]);
	in.fx_stutter_phase = 11u;
	st_led_mvp_decide(&in, &f);
	CHECK(f.level[ST_LED_S3] == 0u,
	      "stutter flash off with the echo at full level: S3 is DARK (%u) -- the "
	      "echo may not fill the gap between two retriggers", f.level[ST_LED_S3]);
	in.fx_stutter_state = ST_LED_STUT_IDLE;
	st_led_mvp_decide(&in, &f);
	CHECK(f.level[ST_LED_S3] == ST_LED_FX_SIDE_MAX,
	      "with the stutter not repeating S3 is the echo's again (%u)",
	      f.level[ST_LED_S3]);

	/* ---- EFFECTS UNDER THE HAND (overlay shut): S2/S3 stay the effects'. */
	{
		static const struct {
			int8_t dir;
			bool scrub;
			uint8_t s1, s4;
			const char *what;
		} pat[] = {
			{  0, false, ST_LED_SCR_REST, ST_LED_SCR_REST, "held still" },
			{  1, false, 0u, ST_LED_SCR_MOVE,              "forward" },
			{  1, true,  ST_LED_SCR_REST, ST_LED_SCR_MOVE, "forward, scrub" },
			{ -1, false, ST_LED_SCR_MOVE, 0u,              "backward" },
			{ -1, true,  ST_LED_SCR_MOVE, ST_LED_SCR_REST, "backward, scrub" },
		};
		st_led_frame_t fr[5];
		unsigned a, b, same = 0;

		make_playing(&in, between, 120u);
		in.loop_state = ST_LED_LOOP_LATCHED;
		in.fx_latched = (1u << 0) | (1u << 1);
		in.fx_live = (1u << 0) | (1u << 1);
		in.fx_level_filter = 11u;
		in.fx_level_echo = 14u;
		st_led_mvp_decide(&in, &plain);
		CHECK(plain.level[ST_LED_S2] != 0u && plain.level[ST_LED_S3] != 0u,
		      "setup: the effects are on S2 and S3 (%u, %u)", plain.level[ST_LED_S2],
		      plain.level[ST_LED_S3]);
		for (i = 0; i < 5u; i++) {
			in.scr_on = true;
			in.scr_dir = pat[i].dir;
			in.scr_scrub = pat[i].scrub;
			st_led_mvp_decide(&in, &fr[i]);
			show(pat[i].what, &fr[i]);
			CHECK(fr[i].level[ST_LED_S2] == plain.level[ST_LED_S2] &&
			      fr[i].level[ST_LED_S3] == plain.level[ST_LED_S3],
			      "%s with effects latched: S2/S3 are still the effects' (%u %u, "
			      "were %u %u)", pat[i].what, fr[i].level[ST_LED_S2],
			      fr[i].level[ST_LED_S3], plain.level[ST_LED_S2],
			      plain.level[ST_LED_S3]);
			CHECK(fr[i].level[ST_LED_S1] == pat[i].s1 && fr[i].level[ST_LED_S4] == pat[i].s4,
			      "%s with effects latched: the hand is the outer LEDs (%u . . %u)",
			      pat[i].what, fr[i].level[ST_LED_S1], fr[i].level[ST_LED_S4]);
			CHECK(memcmp(fr[i].level, plain.level, ST_LED_TRACK_COUNT) == 0,
			      "%s with effects latched: the Track row is what it was",
			      pat[i].what);
		}
		for (a = 0; a < 5u; a++) {
			for (b = a + 1u; b < 5u; b++) {
				if (memcmp(&fr[a], &fr[b], sizeof(fr[a])) == 0) {
					same++;
				}
			}
		}
		CHECK(same == 0u, "the five states are still five pictures (%u pairs alike)",
		      same);
		/* and the effect's light still MOVES under the hand */
		in.fx_level_echo = 4u;
		st_led_mvp_decide(&in, &f);
		CHECK(f.level[ST_LED_S3] < fr[4].level[ST_LED_S3],
		      "under the hand a quieter repeat is still a dimmer S3 (%u < %u)",
		      f.level[ST_LED_S3], fr[4].level[ST_LED_S3]);
	}

	/* ---- THE FX TARGET ACKNOWLEDGEMENT. */
	{
		unsigned ctx, stem;

		for (ctx = 0; ctx < 4u; ctx++) {
			for (stem = 0; stem < 4u; stem++) {
				unsigned t, rises = 0, falls = 0, on_ms = 0, others_bad = 0;
				unsigned full_bad = 0, first_on = 0, gap_ms = 0;
				uint8_t prev;
				bool seen_first = false, in_gap = false;

				make_playing(&in, (ctx & 1u) ? stem * fpb + fpb / 2u : between, 150u);
				in.fx_open = true;
				if (ctx & 1u) {
					/* a loop, and the chase sitting ON this LED */
					in.loop_state = ST_LED_LOOP_LATCHED;
				}
				if (ctx >= 2u) {
					/* and this LED's own effect latched at full level */
					in.fx_latched = 0xFu;
					in.fx_live = 0xFu;
					in.fx_level_filter = in.fx_level_echo = in.fx_level_dirt = 16u;
					in.fx_stutter_state = ST_LED_STUT_FIRST;
				}
				st_led_mvp_decide(&in, &plain);
				if (ctx == 1u) {
					CHECK(plain.level[stem] == ST_LED_MAX,
					      "setup: the chase is on Track %u at full", stem + 1u);
				}
				in.fx_ack_on = true;
				in.fx_ack_stem = (uint8_t)stem;
				/* the frame before the acknowledgement is `plain` */
				prev = plain.level[stem];
				for (t = 0; t < ST_LED_ACK_TOTAL_MS + 40u; t++) {
					unsigned j;
					uint8_t lv;

					in.fx_ack_ms = t;
					st_led_mvp_decide(&in, &f);
					lv = f.level[stem];
					for (j = 0; j < ST_LED_COUNT; j++) {
						if (j != stem && f.level[j] != plain.level[j]) {
							others_bad++;
						}
					}
					if (t < ST_LED_ACK_TOTAL_MS) {
						if (lv != 0u && lv != ST_LED_MAX) {
							full_bad++;
						}
						if (lv == ST_LED_MAX && prev == 0u && t > 0u) {
							rises++;
							if (!seen_first) {
								seen_first = true;
								first_on = t;
							}
							in_gap = false;
						}
						if (lv == 0u && prev == ST_LED_MAX && t > 0u) {
							falls++;
							if (rises == 1u) {
								in_gap = true;
							}
						}
						if (lv == ST_LED_MAX) {
							on_ms++;
						} else if (in_gap) {
							gap_ms++;
						}
					} else if (lv != plain.level[stem]) {
						full_bad++;
					}
					prev = lv;
				}
				CHECK(rises == 2u && falls == 2u,
				      "context %u, Track %u: %u flashes, %u ends (want exactly "
				      "two, each starting from dark and ending in dark)", ctx,
				      stem + 1u, rises, falls);
				CHECK(on_ms == 2u * ST_LED_ACK_ON_MS && gap_ms == ST_LED_ACK_GAP_MS &&
				      first_on == ST_LED_ACK_GUARD_MS,
				      "context %u, Track %u: on for %u ms in all, %u ms dark "
				      "between, first at %u ms", ctx, stem + 1u, on_ms, gap_ms,
				      first_on);
				CHECK(full_bad == 0u,
				      "context %u, Track %u: %u frames were neither full, dark, "
				      "nor (afterwards) the ordinary frame", ctx, stem + 1u,
				      full_bad);
				CHECK(others_bad == 0u,
				      "context %u, Track %u: the acknowledgement changed %u other "
				      "LED frames", ctx, stem + 1u, others_bad);
			}
		}
		_Static_assert(ST_LED_ACK_ON_MS >= 60u && ST_LED_ACK_ON_MS <= 80u &&
			       ST_LED_ACK_GAP_MS >= 50u && ST_LED_ACK_GAP_MS <= 70u &&
			       ST_LED_ACK_TOTAL_MS <= 300u,
			       "approximately 70 on / 60 off / 70 on, and short");
		/* ---- st74: THE MASTER'S ACKNOWLEDGEMENT IS ALL EIGHT LEDs. The
		 * same two flashes at the same times, on every LED at once,
		 * over whatever each one was showing: meters, the chase, an
		 * effect, the beat, the loop marker, a hand on the tape. */
		for (ctx = 0; ctx < 5u; ctx++) {
			unsigned t, j, bad_shape = 0, after_bad = 0, on_ms = 0, mixed = 0;
			unsigned rises = 0, falls = 0;
			uint8_t prev = 1u;

			make_playing(&in, (ctx & 1u) ? 2u * fpb + fpb / 8u : between, 150u);
			in.fx_open = (ctx != 4u);
			if (ctx & 1u) {
				in.loop_state = ST_LED_LOOP_LATCHED;
			}
			if (ctx >= 2u) {
				in.fx_latched = 0x7u;
				in.fx_live = 0x7u;
				in.fx_level_filter = in.fx_level_echo = in.fx_level_dirt = 11u;
				in.reverse_mask = 0x8u;
			}
			if (ctx == 3u) {
				in.scr_on = true;
				in.scr_dir = 1;
			}
			st_led_mvp_decide(&in, &plain);
			in.fx_ack_on = true;
			in.fx_ack_all = true;
			in.fx_ack_stem = 2u;             /* ignored */
			for (t = 0; t < ST_LED_ACK_TOTAL_MS + 40u; t++) {
				in.fx_ack_ms = t;
				st_led_mvp_decide(&in, &f);
				if (t >= ST_LED_ACK_TOTAL_MS) {
					if (memcmp(f.level, plain.level, ST_LED_COUNT) != 0) {
						after_bad++;
					}
					continue;
				}
				for (j = 1; j < ST_LED_COUNT; j++) {
					if (f.level[j] != f.level[0]) {
						mixed++;
					}
				}
				if (f.level[0] != 0u && f.level[0] != ST_LED_MAX) {
					bad_shape++;
				}
				if (f.level[0] == ST_LED_MAX) {
					on_ms++;
					if (prev == 0u) rises++;
				} else if (prev == ST_LED_MAX) {
					falls++;
				}
				prev = (t == 0u && f.level[0] == 0u) ? 0u : f.level[0];
			}
			CHECK(mixed == 0u && bad_shape == 0u,
			      "master ack, context %u: all eight LEDs are one light, full or "
			      "dark (%u mixed frames, %u in between)", ctx, mixed, bad_shape);
			CHECK(rises == 2u && falls == 2u && on_ms == 2u * ST_LED_ACK_ON_MS,
			      "master ack, context %u: two flashes from dark to dark, %u ms on "
			      "(%u rises, %u falls)", ctx, on_ms, rises, falls);
			CHECK(after_bad == 0u,
			      "master ack, context %u: when it is over the frame is the one "
			      "underneath, untouched (%u frames differ)", ctx, after_bad);
			in.fx_ack_all = false;
			in.fx_ack_on = false;
		}
		/* and the two acknowledgements are different lights: one LED / eight */
		make_playing(&in, between, 150u);
		in.fx_open = true;
		st_led_mvp_decide(&in, &plain);
		in.fx_ack_on = true;
		in.fx_ack_ms = ST_LED_ACK_GUARD_MS + 5u;
		in.fx_ack_stem = 1u;
		st_led_mvp_decide(&in, &f);
		{
			unsigned j, full = 0;

			for (j = 0; j < ST_LED_COUNT; j++) {
				full += (f.level[j] == ST_LED_MAX) ? 1u : 0u;
			}
			CHECK(full == 1u && f.level[1] == ST_LED_MAX,
			      "a stem's acknowledgement lights exactly one LED at full (%u)", full);
			in.fx_ack_all = true;
			st_led_mvp_decide(&in, &f);
			full = 0;
			for (j = 0; j < ST_LED_COUNT; j++) {
				full += (f.level[j] == ST_LED_MAX) ? 1u : 0u;
			}
			CHECK(full == ST_LED_COUNT,
			      "the master's lights all eight (%u)", full);
			in.fx_ack_all = false;
		}
		/* with the flag down the elapsed time means nothing */
		make_playing(&in, between, 150u);
		in.fx_open = true;
		st_led_mvp_decide(&in, &plain);
		in.fx_ack_on = false;
		in.fx_ack_ms = ST_LED_ACK_GUARD_MS + 5u;
		in.fx_ack_stem = 1u;
		st_led_mvp_decide(&in, &f);
		CHECK(memcmp(&f, &plain, sizeof(f)) == 0,
		      "no acknowledgement raised: nothing is drawn, whatever the stale "
		      "fields say");
		/* and it yields to shutdown */
		in.fx_ack_on = true;
		in.sequence = ST_LED_SEQ_SHUTDOWN;
		in.sequence_ms = 20u;
		st_led_mvp_decide(&in, &f);
		in.fx_ack_on = false;
		st_led_mvp_decide(&in, &plain);
		CHECK(memcmp(&f, &plain, sizeof(f)) == 0,
		      "the shutdown animation is not drawn over");
	}
}

/* ======================= a stem-based transition (st83) =================== */
/*
 * What the transition may do to the lights, and what it may not. Every frame
 * is compared with the frame the SAME inputs give with no transition armed:
 * outside its 60 ms the layer must be invisible, inside it must touch only the
 * Track LEDs of the stems it is talking about, and never the side row.
 */
static void case_transition(void)
{
	st_led_inputs_t in;
	st_led_frame_t f, plain;
	unsigned ctx, ms, k;

	g_cases++;
	printf("\n-- A stem-based transition (st83): a 60 ms blip on a stem's own Track LED; "
	       "every other light, and every other moment, is what it was\n");

	CHECK(ST_LED_MASH_SLOW_MS == 960u && ST_LED_MASH_FAST_MS == 240u && ST_LED_MASH_BLIP_MS == 60u,
	      "a stem on the incoming song blips once in 960 ms, one that is crossing once in 240 ms, 60 ms each");
	CHECK(ST_LED_NAV_MASH_MS == 240u, "arm / cancel: 240 ms in all");

	for (ctx = 0; ctx < 6u; ctx++) {
		unsigned outside_bad = 0, side_bad = 0, other_bad = 0, blip_bad = 0, blips = 0;
		const uint8_t in_mask = (ctx < 3u) ? 0x6u : 0x0u;       /* drums + bass across */
		const uint8_t mv_mask = (ctx < 3u) ? 0x0u : 0x8u;       /* instruments crossing */
		const uint32_t period = (ctx < 3u) ? ST_LED_MASH_SLOW_MS : ST_LED_MASH_FAST_MS;

		for (ms = 0; ms < 2000u; ms += 5u) {
			make_playing(&in, 48000u * 9u + ms * 48u, (ctx % 3u == 2u) ? 0u : 140u);
			if (ctx % 3u == 1u) {
				in.loop_state = ST_LED_LOOP_LATCHED;    /* the chase and S1 */
			}
			st_led_mvp_decide(&in, &plain);
			in.mash_on = true;
			in.mash_in_mask = in_mask;
			in.mash_moving_mask = mv_mask;
			in.mash_ms = ms;
			st_led_mvp_decide(&in, &f);
			for (k = 0; k < ST_LED_COUNT; k++) {
				const bool track = k < ST_LED_TRACK_COUNT;
				const bool mine = track && (((in_mask | mv_mask) >> k) & 1u) != 0u;
				const bool blip = (ms % period) < ST_LED_MASH_BLIP_MS;

				if (!track && f.level[k] != plain.level[k]) {
					side_bad++;
				} else if (track && !mine && f.level[k] != plain.level[k]) {
					other_bad++;
				} else if (mine && !blip && f.level[k] != plain.level[k]) {
					outside_bad++;
				} else if (mine && blip) {
					const uint8_t want = (plain.level[k] > ST_LED_MASH_DARK_OVER)
							     ? 0u : ST_LED_MASH_BLIP;

					blips++;
					if (f.level[k] != want || f.level[k] == plain.level[k]) {
						blip_bad++;
					}
				}
			}
		}
		CHECK(side_bad == 0, "context %u: the side row is never touched (%u)", ctx, side_bad);
		CHECK(other_bad == 0, "context %u: nor the Track LED of a stem that is not part of it (%u)", ctx, other_bad);
		CHECK(outside_bad == 0, "context %u: outside its 60 ms a stem's LED is exactly what it was (%u)", ctx, outside_bad);
		CHECK(blips > 0 && blip_bad == 0,
		      "context %u: inside it the LED is inverted -- lit goes dark, dark lights -- so it always shows (%u of %u wrong)",
		      ctx, blip_bad, blips);
	}

	/* armed, and no stem across yet: nothing at all */
	{
		unsigned diff = 0;

		for (ms = 0; ms < 2000u; ms += 5u) {
			make_playing(&in, 48000u * 9u + ms * 48u, 140u);
			st_led_mvp_decide(&in, &plain);
			in.mash_on = true;
			in.mash_ms = ms;
			st_led_mvp_decide(&in, &f);
			diff += memcmp(&f, &plain, sizeof(f)) != 0;
		}
		CHECK(diff == 0, "armed with every stem still on the outgoing song: no light changes (%u frames differ)", diff);
	}
	/* not playing: the layer is off */
	{
		memset(&in, 0, sizeof(in));
		in.song_selected = true;
		in.batt_state = ST_LED_BATT_CHARGER_ABSENT;
		in.batt_level = 3u;
		st_led_mvp_decide(&in, &plain);
		in.mash_on = true;
		in.mash_in_mask = 0xFu;
		in.mash_moving_mask = 0xFu;
		in.mash_ms = 10u;
		st_led_mvp_decide(&in, &f);
		CHECK(memcmp(&f, &plain, sizeof(f)) == 0, "stopped: nothing of it shows, the battery gauge is the gauge");
	}
	/* the answers to gestures outrank it, as they outrank everything */
	{
		unsigned bad = 0;

		for (ms = 0; ms < ST_LED_NAV_MASH_MS; ms += 5u) {
			make_playing(&in, 48000u * 9u, 140u);
			in.nav_kind = ST_LED_NAV_MASH_ARM;
			in.nav_ms = ms;
			st_led_mvp_decide(&in, &plain);
			in.mash_on = true;
			in.mash_in_mask = 0xFu;
			in.mash_moving_mask = 0xFu;
			in.mash_ms = ms;
			st_led_mvp_decide(&in, &f);
			bad += memcmp(&f, &plain, sizeof(f)) != 0;
			{
				const bool first = ms < ST_LED_NAV_MASH_MS / 2u;

				bad += !((f.level[0] != 0u) == first && (f.level[3] != 0u) == first &&
					 (f.level[1] != 0u) == !first && (f.level[2] != 0u) == !first);
			}
		}
		CHECK(bad == 0, "ARM: T1 + T4, then T2 + T3, and the blips do not show through it (%u)", bad);
		bad = 0;
		for (ms = 0; ms < ST_LED_NAV_MASH_MS; ms += 5u) {
			const bool first = ms < ST_LED_NAV_MASH_MS / 2u;

			make_playing(&in, 48000u * 9u, 140u);
			in.nav_kind = ST_LED_NAV_MASH_CANCEL;
			in.nav_ms = ms;
			st_led_mvp_decide(&in, &f);
			bad += !((f.level[1] != 0u) == first && (f.level[2] != 0u) == first &&
				 (f.level[0] != 0u) == !first && (f.level[3] != 0u) == !first);
		}
		CHECK(bad == 0, "CANCEL: T2 + T3, then T1 + T4 (%u)", bad);
		make_playing(&in, 48000u * 9u, 140u);
		st_led_mvp_decide(&in, &plain);
		in.nav_kind = ST_LED_NAV_MASH_ARM;
		in.nav_ms = ST_LED_NAV_MASH_MS;
		st_led_mvp_decide(&in, &f);
		CHECK(memcmp(&f, &plain, sizeof(f)) == 0, "and after 240 ms it is gone");
	}
	make_playing(&in, 48000u * 9u, 140u);
	in.mash_on = true;
	in.mash_in_mask = 0x6u;
	in.mash_ms = 0u;
	st_led_mvp_decide(&in, &f);
	show("drums + bass across, blip", &f);
	in.mash_ms = 500u;
	st_led_mvp_decide(&in, &f);
	show("the same, between blips", &f);
}

int main(void)
{
	printf("STEM TAPE LED ACCEPTANCE MATRIX (st13 behaviour)\n");
	printf("driving the REAL st_led_mvp_decide() and the REAL st_beat_pulse()\n");
	printf("T[..] = Track 1-4 levels; S[..] = side S1-S4 levels, 0..255\n");
	printf("st13: the side row shows the battery gauge CONTINUOUSLY whenever the\n"
	       "      device is powered on and not playing -- stopped, no song, mid-\n"
	       "      transfer, soloing, charging or full. Only an untrusted reading\n"
	       "      darkens it. Playing is the one state that takes the row over.\n");

	case_boot();
	case_preview_levels();
	case_stopped_gauge();
	case_playing();
	case_loop_chase();
	case_fx_overlay();
	case_scratch();
	case_stem_scratch();
	case_song_nav();
	case_transition();
	case_st73();
	case_solo();
	case_solo_chords();
	case_charging();
	case_transfer();
	case_shutdown();
	case_priority();

	printf("\n%s (%d cases, %d checks, %d failures)\n",
	       g_failures ? "LED ACCEPTANCE MATRIX FAILED" : "LED ACCEPTANCE MATRIX PASSED",
	       g_cases, g_checks, g_failures);
	printf("NOTE: this proves the production DECISION assigns these levels. It does NOT\n"
	       "      prove the device looks right -- brightness and fade timing must be\n"
	       "      verified physically on real hardware.\n");
	return g_failures ? 1 : 0;
}
