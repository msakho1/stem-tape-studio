/*
 * st_led_mvp.c — see st_led_mvp.h. PURE: no Zephyr, no hardware, no globals,
 * no clock.
 */

#include "st_led_mvp.h"

/* ==========================================================================
 * BATTERY GAUGE
 *
 * Ported from firmware/stemtape/src/led_battery.c (which ported it from the
 * pinned Tape Looper's own standby gauge) rather than linked, because that
 * module includes led_duty.h -- the M0 target's PWM2/PWM3 renderer and its
 * led_channel_table[], neither of which exists in this firmware. The
 * arithmetic is kept line-for-line comparable so the two can be diffed.
 * ========================================================================== */

static const int32_t batt_thr[3] = {
	(int32_t)ST_LED_BATT_THR_1,
	(int32_t)ST_LED_BATT_THR_2,
	(int32_t)ST_LED_BATT_THR_3,
};

void st_led_batt_reset(st_led_batt_gauge_t *g)
{
	g->ema = -1;
	g->level = 0u;
	g->ever_valid = false;
	g->last_read_ok = false;
}

void st_led_batt_update(st_led_batt_gauge_t *g, bool valid, int32_t raw_adc)
{
	uint8_t nl;
	int k;

	g->last_read_ok = valid;
	if (!valid) {
		return;   /* sticky: EMA and level unchanged on a failed read */
	}
	g->ever_valid = true;

	/* Integer DIVISION, not a shift: a shift truncates toward negative
	 * infinity on a falling reading where the source truncates toward zero. */
	g->ema = (g->ema < 0) ? raw_adc
			      : g->ema + (raw_adc - g->ema) / (1 << ST_LED_BATT_EMA_SHIFT);

	nl = 1u;
	for (k = 0; k < 3; k++) {
		if (g->ema > batt_thr[k]) {
			nl = (uint8_t)(k + 2);
		}
	}

	if (g->level == 0u) {
		g->level = nl;
	} else if (nl > g->level &&
		   g->ema > batt_thr[g->level - 1u] + (int32_t)ST_LED_BATT_HYSTERESIS_COUNTS) {
		g->level = nl;
	} else if (nl < g->level &&
		   g->ema < batt_thr[g->level - 2u] - (int32_t)ST_LED_BATT_HYSTERESIS_COUNTS) {
		g->level = nl;
	}
}

st_led_batt_state_t st_led_batt_classify(const st_led_batt_gauge_t *g,
					  bool charger_present, bool charging_now)
{
	/* nCHG asserted with nPGOOD deasserted is "charging with no input
	 * power", which the BQ24232 cannot legitimately report. Distinct, and
	 * never "low": a wiring fault must not read as an empty battery. */
	if (charging_now && !charger_present) {
		return ST_LED_BATT_FAULT;
	}
	if (!g->ever_valid) {
		return ST_LED_BATT_UNAVAILABLE;
	}
	if (!g->last_read_ok) {
		return ST_LED_BATT_FAULT;
	}
	if (charger_present) {
		return charging_now ? ST_LED_BATT_CHARGING : ST_LED_BATT_CHARGE_COMPLETE;
	}
	return (g->level <= ST_LED_BATT_LOW_LEVEL) ? ST_LED_BATT_LOW
						   : ST_LED_BATT_CHARGER_ABSENT;
}

/* ========================================================================== */

static void all_dark(st_led_frame_t *out)
{
	uint8_t i;

	for (i = 0; i < ST_LED_COUNT; i++) {
		out->level[i] = 0u;
	}
}

/* Is the battery reading one we are willing to render at all? */
static bool batt_trustworthy(const st_led_inputs_t *in)
{
	return in->batt_state != ST_LED_BATT_UNAVAILABLE &&
	       in->batt_state != ST_LED_BATT_FAULT &&
	       in->batt_level != 0u;
}

/* The four-step gauge on S1..S4, bottom-up. THE side-row display for every
 * powered-on, not-playing state -- boot preview, idle, stopped-with-a-song,
 * transfer, charging and full alike. `blink_step` blinks the current (topmost
 * lit) step, which only the actively-CHARGING display wants; every other
 * caller passes false and shows every step solid.
 *
 * Untrustworthy readings leave the side row dark and return: an unavailable,
 * faulted or never-seeded gauge is never rendered as a charge level. */
static void gauge_on_side(const st_led_inputs_t *in, st_led_frame_t *out, bool blink_step)
{
	uint8_t level, i;

	for (i = 0; i < ST_LED_SIDE_COUNT; i++) {
		out->level[ST_LED_SIDE_FIRST + i] = 0u;
	}
	if (!batt_trustworthy(in)) {
		return;   /* never fabricate a level */
	}

	level = (in->batt_state == ST_LED_BATT_CHARGE_COMPLETE)
		? ST_LED_BATT_LEVEL_COUNT : in->batt_level;

	for (i = 0; i < ST_LED_SIDE_COUNT; i++) {
		uint8_t step = (uint8_t)(i + 1u);   /* S1 == step 1 */

		if (step < level) {
			out->level[ST_LED_SIDE_FIRST + i] = ST_LED_MAX;   /* completed */
		} else if (step == level) {
			out->level[ST_LED_SIDE_FIRST + i] =
				(blink_step && !in->batt_blink_on) ? 0u : ST_LED_MAX;
		}
	}
}

/* Linear fade from full to dark across ST_LED_SIDE_FADE_MS. */
static uint8_t fade_level(uint32_t into_fade_ms)
{
	uint32_t remain;

	if (into_fade_ms >= ST_LED_SIDE_FADE_MS) {
		return 0u;
	}
	remain = ST_LED_SIDE_FADE_MS - into_fade_ms;
	return (uint8_t)((remain * ST_LED_MAX) / ST_LED_SIDE_FADE_MS);
}

/*
 * 1. POWER-OFF. Side row flashes together, track row blinks once, side fades
 *    out, everything ends dark. main.c holds SYSTEM_OFF until this reports
 *    finished (sequence_ms >= ST_LED_SHUTDOWN_TOTAL_MS), so the animation is
 *    always complete before the GPIO levels latch.
 */
static void decide_shutdown(const st_led_inputs_t *in, st_led_frame_t *out)
{
	uint8_t i;
	uint32_t t = in->sequence_ms;

	all_dark(out);

	for (i = 0; i < ST_LED_TRACK_COUNT; i++) {
		out->level[i] = (t < ST_LED_TRACK_BLINK_MS) ? ST_LED_MAX : 0u;
	}
	for (i = 0; i < ST_LED_SIDE_COUNT; i++) {
		if (t < ST_LED_SIDE_HOLD_MS) {
			out->level[ST_LED_SIDE_FIRST + i] = ST_LED_MAX;
		} else {
			out->level[ST_LED_SIDE_FIRST + i] =
				fade_level(t - ST_LED_SIDE_HOLD_MS);
		}
	}
}

/*
 * 2. POWER-ON. Side row on together, track row blinks once, side fades, then
 *    the measured battery gauge appears on S1..S4 -- and STAYS. When the boot
 *    sequence ends, the stopped state draws the identical gauge, so the
 *    handover is invisible; ST_LED_BATT_PREVIEW_MS is now just the tail of
 *    the boot animation, not a timed window after which the row goes dark.
 */
static void decide_boot(const st_led_inputs_t *in, st_led_frame_t *out)
{
	uint8_t i;
	uint32_t t = in->sequence_ms;

	all_dark(out);

	/* Track row: one blink, then dark for the rest of the sequence. */
	for (i = 0; i < ST_LED_TRACK_COUNT; i++) {
		out->level[i] = (t < ST_LED_TRACK_BLINK_MS) ? ST_LED_MAX : 0u;
	}

	if (t < ST_LED_SIDE_HOLD_MS) {
		for (i = 0; i < ST_LED_SIDE_COUNT; i++) {
			out->level[ST_LED_SIDE_FIRST + i] = ST_LED_MAX;
		}
		return;
	}
	if (t < ST_LED_BOOT_FADE_END_MS) {
		uint8_t lv = fade_level(t - ST_LED_SIDE_HOLD_MS);

		for (i = 0; i < ST_LED_SIDE_COUNT; i++) {
			out->level[ST_LED_SIDE_FIRST + i] = lv;
		}
		return;
	}
	/* Battery preview: solid gauge, no blink, and dark if untrustworthy. */
	gauge_on_side(in, out, /*blink_step=*/false);
}

/*
 * 4. IMMEDIATE MOMENTARY SOLO, ONE OR SEVERAL TRACKS. Every held Track LED
 *    at maximum -- never faint, never ghosted -- and every Track LED that is
 *    NOT held completely off. This overrides the beat/chase display
 *    entirely; it does not blend with it. The side row is left to the
 *    caller's playing/stopped decision so S4 can keep showing tempo, or the
 *    battery gauge can stay lit, while stems are soloed.
 *
 *    A chord is not a special case here: the mask simply has more bits set,
 *    and adding or removing a finger changes exactly the corresponding LED
 *    while the others hold. That falls out of assigning all four from the
 *    mask on every call rather than tracking "which one" is soloed.
 */
static void decide_solo_tracks(const st_led_inputs_t *in, st_led_frame_t *out)
{
	uint8_t i;

	for (i = 0; i < ST_LED_TRACK_COUNT; i++) {
		out->level[i] = ((in->solo_mask >> i) & 1u) ? ST_LED_MAX : 0u;
	}
}

/*
 * 5. PLAYING. THE TRACK ROW FOLLOWS THE AUDIO, NOT THE TEMPO.
 *
 *    Each Track LED carries its own stem's activity level and nothing else:
 *    no beat gate, no pulse window, no chase accent. A stem that is silent
 *    for a bar is dark for that bar however fast the song is; a stem that
 *    sustains across four beats stays lit across all four. The four lights
 *    move together only when the music makes them.
 *
 *    WHAT THIS REPLACED, so it does not come back: the row used to be one
 *    shared beat envelope, with each stem's activity merely SCALING it
 *    inside the pulse window and the beat's own LED forced to full for a
 *    1->2->3->4 chase. Between pulses everything was dark no matter what
 *    the audio was doing. That is four tempo indicators wearing a level
 *    meter's clothes -- it tells the player what the clock is doing, which
 *    they can already hear, instead of what each stem is doing, which they
 *    cannot see any other way.
 *
 *    The activity values arrive already enveloped and already curved
 *    (st_stem_meter.h owns the attack, the release, the noise floor and the
 *    brightness curve). Nothing is re-shaped here, so there is exactly one
 *    place to tune the feel.
 *
 *    S4 STILL CARRIES THE BEAT. The side row is where tempo lives and it is
 *    unchanged -- removing the beat from the Track row is not the same as
 *    removing it from the device.
 */

/*
 * ---- THE LAYERS (st70; st74) ----------------------------------------------
 *
 * Until st70 the FX overlay was a TIER: while it was open decide_fx() drew
 * the whole frame and returned, so the loop chase, the loop marker and the
 * beat simply stopped existing, and every active effect flashed on one shared
 * 1/16 clock whatever it was doing to the sound. Reported from hardware as
 * "the loop animation disappears inside FX mode".
 *
 * st70 made it a layer -- but a layer that still BLANKED what it sat on: with
 * the overlay open the four stem meters came off the Track row and the beat
 * and the loop marker came off the side row, whether or not any effect was
 * doing anything. Reported from hardware (st73) as "entering FX mode makes
 * the LEDs dark until an effect is triggered".
 *
 * st74: OPENING FX MODE CHANGES NO LIGHT. The transport draws the base frame
 * exactly as it does with the overlay shut -- decide_playing(), unchanged --
 * and it stays. Each layer below is drawn over it and takes ONLY the LEDs it
 * has something to say on:
 *
 *   BASE      the four stem meters, or the loop chase, on the Track row; the
 *             loop marker and the beat on the side row    (decide_playing)
 *   REVERSE   which stem the audio engine is playing backwards, on that
 *             stem's Track LED                            (layer_reverse)
 *   FX        what each effect is doing to the audio. Overlay open: on that
 *             effect's own Track LED, and ONLY while the effect is engaged or
 *             still ringing -- an effect that is doing nothing leaves its LED
 *             to the song. Overlay shut: on S2 / S3.       (layer_fx)
 *   SCRATCH   what the tape is doing under the hand, side row (layer_scratch)
 *   SOLO      a held Track button, overlay shut only      (decide_solo_tracks)
 *   ACK       an answer to a gesture, 280 ms, over everything: two flashes
 *             on ALL EIGHT LEDs (FX mode opened on the master; the target
 *             went back to the master) or on ONE Track LED (that stem is now
 *             the target)                                  (layer_fx_ack)
 *
 * No layer owns a clock. The chase is still beat_index from the one
 * st_beat_pulse() call; opening or closing the overlay cannot move it,
 * because the overlay is not consulted when it is computed.
 *
 * AN ENGAGED EFFECT OWNS ITS LED. It is not max()ed with the stem meter under
 * it: a meter showing through the dark half of a stutter flash, or between
 * two echo repeats, would fill in exactly the gaps that make those lights
 * read as what they are. The other three LEDs are still the other three
 * stems. WHILE A LOOP CHASE IS ON THE ROW the effect's light is capped below
 * it (ST_LED_FX_MAX) so the chase's full-brightness LED is still the
 * brightest thing on the row (st73: with no chase there is nothing to stay
 * under and it has the whole range, ST_LED_FX_TRACK_MAX), and an effect on
 * the chase's OWN LED is drawn as a bounded dip in it (st71) -- max() hid
 * that effect for as long as the chase sat there.
 */

static void lift(st_led_frame_t *out, uint8_t led, uint8_t level)
{
	if (level > out->level[led]) {
		out->level[led] = level;
	}
}

/* The rack's relative level (0..ST_LED_FX_LEVEL_SPAN) as light between
 * `floor` and `cap`. The rack has already put the level in the 24 dB below
 * that effect's own recent peak (st_fx.h), so the whole of the range is used
 * whatever the stem's absolute level -- which st70's fixed dBFS window did
 * not do, and a quiet stem's effect light barely moved. */
static uint8_t fx_level_to_light(uint8_t level, uint8_t floor, uint8_t cap)
{
	const uint32_t span = (uint32_t)cap - floor;
	uint32_t x = level;

	if (x > ST_LED_FX_LEVEL_SPAN) {
		x = ST_LED_FX_LEVEL_SPAN;
	}
	/* st73: THE SQUARE OF THE LEVEL, not the level. The rack's steps are
	 * decibels; drawn in proportion, a repeat 6 dB under the last was
	 * three quarters as bright and the eye, which reads brightness by
	 * ratio, saw a light that hardly moved. Squared, the top of the
	 * window is still the cap and the bottom still the floor, but half
	 * way down (-12 dB) is a quarter of the way up: successive echo
	 * repeats step down visibly, and a transient stands clear of the
	 * sustain it sits on. Nothing is brighter than it was at the top. */
	return (uint8_t)(floor + (span * x * x) /
			 (ST_LED_FX_LEVEL_SPAN * ST_LED_FX_LEVEL_SPAN));
}

/*
 * WHAT ONE EFFECT'S LIGHT IS RIGHT NOW, between `floor` and `cap`. `on` =
 * engaged (held or latched); `live` = the rack still has work to do for it
 * (an echo ringing out after release is live and not on).
 *
 *   FILTER      the filtered signal's level -- its notes arriving and dying
 *               (st_fx.h) -- under a ceiling set by where the cutoff is:
 *               close the filter and the light comes down with it.
 *   ECHO        the repeats being read off the delay line: a flash as each
 *               one arrives, each dimmer than the last as the feedback
 *               decays, through the tail, dark when it has rung out.
 *   DISTORTION  the accents in what it is being fed (st74; st_fx.h): mid
 *               brightness on a steady signal, a flash on each hit.
 *   STUTTER     on for the first half of every flash period, off for the
 *               second -- a period being one retrigger, or 2, 4 or 8 of them
 *               when a single one is too short to see (st_fx.h).
 *
 * An engaged effect never goes fully dark (the floor), so "it is on, the
 * stem is just silent" and "it is off" do not look the same. The echo's tail
 * and the stutter's off-phase are the exceptions, and are the point.
 */
static uint8_t fx_light(const st_led_inputs_t *in, uint8_t e, uint8_t floor_on, uint8_t cap)
{
	const uint8_t bit = (uint8_t)(1u << e);
	const bool on = ((in->fx_momentary | in->fx_latched) & bit) != 0u;
	const bool live = (in->fx_live & bit) != 0u;
	const uint8_t floor = on ? floor_on : 0u;

	if (!on && !live) {
		return 0u;
	}
	switch (e) {
	case 0: { /* filter */
		/* st74: WHERE THE CUTOFF IS sets how bright the light can get.
		 * Wide open (position 0, 18 kHz) it has the whole range; fully
		 * closed (position 20, 180 Hz) it tops out ST_LED_FX_FILTER_SHUT
		 * percent of the way up. So turning the filter is seen at once,
		 * a step a position, on a light that is otherwise following the
		 * filtered sound -- not seconds later, when the level's own
		 * reference has caught up with it. */
		const uint32_t pos = (in->fx_filter_pos > 20u) ? 20u : in->fx_filter_pos;
		const uint32_t span = (cap > floor_on) ? (uint32_t)(cap - floor_on) : 0u;
		const uint32_t cut = (span * (100u - ST_LED_FX_FILTER_SHUT) * pos) / (100u * 20u);
		const uint8_t cap_f = (uint8_t)(cap - cut);

		return fx_level_to_light(live ? in->fx_level_filter : 0u, floor,
					 (floor > cap_f) ? floor : cap_f);
	}
	case 1: /* echo */
		return fx_level_to_light(live ? in->fx_level_echo : 0u, floor, cap);
	case 2: /* distortion */
		return fx_level_to_light(live ? in->fx_level_dirt : 0u, floor, cap);
	default: /* stutter */
		if (!live || in->fx_stutter_state == ST_LED_STUT_IDLE) {
			return floor;        /* engaged, nothing captured (no tempo) */
		}
		if (in->fx_stutter_state == ST_LED_STUT_FIRST) {
			return cap;          /* the first pass: heard live */
		}
		return (in->fx_stutter_phase < 8u) ? cap : 0u;
	}
}

/* Has effect `e` anything to show: engaged (held or latched), or still live
 * in the rack (an echo ringing out after its button was let go)? */
static bool fx_shows(const st_led_inputs_t *in, uint8_t e)
{
	return ((in->fx_momentary | in->fx_latched | in->fx_live) & (uint8_t)(1u << e)) != 0u;
}

static void layer_fx(const st_led_inputs_t *in, st_led_frame_t *out, bool loop_chase)
{
	uint8_t i;

	if (in->fx_open) {
		/* st74: THE TRACK ROW IS STILL THE SONG -- the four stem meters,
		 * or the loop chase, exactly as decide_playing() drew them. An
		 * effect takes its own LED only while it has something to show
		 * (engaged, or an echo still ringing). Until st74 the meters were
		 * cleared here unconditionally, and an open overlay with nothing
		 * engaged was four dark LEDs. */
		for (i = 0; i < ST_LED_TRACK_COUNT; i++) {
			uint8_t l;

			if (!fx_shows(in, i)) {
				continue;        /* doing nothing: the LED is the song's */
			}
			/* st73: under the chase's ceiling only when there is a
			 * chase on this row to stay under. */
			l = fx_light(in, i, ST_LED_FX_FLOOR,
				     loop_chase ? ST_LED_FX_MAX : ST_LED_FX_TRACK_MAX);

			if (loop_chase && i == in->beat.beat_index) {
				/* st71: THIS EFFECT'S LED IS THE CHASE LED RIGHT NOW.
				 * max() would show the chase and nothing of the
				 * effect -- for the whole of a short loop. Drawn
				 * as a dip in the chase LED instead: full, less
				 * the effect's light scaled into ST_LED_FX_DIP.
				 * An engaged, silent effect barely dims it; a
				 * flash pulls it most of the way down. */
				out->level[ST_LED_TRACK_FIRST + i] = (uint8_t)(ST_LED_MAX -
					((uint32_t)l * ST_LED_FX_DIP) / ST_LED_FX_MAX);
			} else {
				/* REPLACED, not lifted: the effect owns this LED
				 * while it is on, dark gaps included. */
				out->level[ST_LED_TRACK_FIRST + i] = l;
			}
		}

		/* st74: THE SIDE ROW IS STILL THE SONG'S TOO -- the beat on S4,
		 * the loop marker on S1. (Until st74 it was the target: one stem
		 * at full, or all four low for the master. Where the rack is is
		 * now SAID, by the acknowledgement, when it changes.) The one
		 * thing drawn on it here is an answer to a gesture: */
		if (in->fx_param_show) {
			/* A PARAMETER BEING MOVED: a four-LED bar, five steps
			 * to a LED, 0..20. The first LED never goes fully
			 * dark, so position 0 is not "nothing is shown". */
			for (i = 0; i < ST_LED_SIDE_COUNT; i++) {
				const int32_t v = (int32_t)in->fx_param_value - 5 * (int32_t)i;
				const uint8_t lvl = (v <= 0) ? 0u
						    : (v >= 5) ? ST_LED_MAX : (uint8_t)(v * 51);

				out->level[ST_LED_SIDE_FIRST + i] =
					(i == 0u && lvl < ST_LED_FX_FLOOR) ? ST_LED_FX_FLOOR : lvl;
			}
		}
		return;
	}

	/* OVERLAY SHUT, EFFECTS STILL ON (latched, or an echo ringing out).
	 * The Track row is stems again, so the effects move to the two side
	 * LEDs playback leaves dark: S2 the two that change the TONE (filter,
	 * distortion), S3 the two that change the TIME (echo, stutter) -- each
	 * the brighter of its pair, with the same per-effect behaviour as
	 * above. Only while playing: stopped, the side row is the battery. */
	if (in->playing && in->song_selected) {
		const uint8_t f = fx_light(in, 0u, ST_LED_FX_SIDE_FLOOR, ST_LED_FX_SIDE_MAX);
		const uint8_t d = fx_light(in, 2u, ST_LED_FX_SIDE_FLOOR, ST_LED_FX_SIDE_MAX);
		const uint8_t e = fx_light(in, 1u, ST_LED_FX_SIDE_FLOOR, ST_LED_FX_SIDE_MAX);
		const uint8_t t = fx_light(in, 3u, ST_LED_FX_SIDE_FLOOR, ST_LED_FX_SIDE_MAX);

		lift(out, ST_LED_S2, f > d ? f : d);
		/* st73: WHILE THE STUTTER IS REPEATING ITS FLASH IS THE LIGHT.
		 * S3 was the brighter of the echo and the stutter, so with
		 * both on the echo's repeats filled the dark half of every
		 * stutter flash and the retriggers could not be seen. */
		if ((in->fx_live & 0x8u) != 0u && in->fx_stutter_state == ST_LED_STUT_REPEAT) {
			lift(out, ST_LED_S3, t);
		} else {
			lift(out, ST_LED_S3, e > t ? e : t);
		}
	}
}

/* Does an effect have a light on S2 or S3 right now (overlay shut)? */
static bool fx_on_side(const st_led_inputs_t *in)
{
	return !in->fx_open && in->playing && in->song_selected &&
	       ((in->fx_momentary | in->fx_latched | in->fx_live) & 0xFu) != 0u;
}

/*
 * REVERSE. `reverse_mask` is the audio engine's own account of which heads
 * are running backwards (main.c publishes it from the heads, per block) --
 * not the gesture, and not anything the control thread assumes.
 *
 * On the stem's own Track LED. (st70..st73 moved it to the side row while the
 * overlay was open, because the Track row was the four effects then and
 * nothing else; st74: the Track row is the stems with the overlay open too.)
 * The one LED it does not draw on is one an ENGAGED EFFECT currently owns:
 * that light is following its effect, and a steady glow with a notch in it
 * laid over a stutter's flash would be neither.
 *
 * Its signature is a steady light that BLINKS OFF on every beat -- the
 * inverse of the beat pulse beside it, and of nothing else on the device. A
 * meter flickers with the audio, an effect follows its sound, the chase is
 * full brightness for a whole beat; only a reversed stem is lit between the
 * beats and dark on them. With no trustworthy tempo it is simply steady.
 */
static void layer_reverse(const st_led_inputs_t *in, st_led_frame_t *out)
{
	const bool notch = in->beat.valid && in->beat.in_pulse;
	uint8_t i;

	if (!in->playing || !in->song_selected) {
		return;
	}
	for (i = 0; i < 4u; i++) {
		if (((in->reverse_mask >> i) & 1u) == 0u) {
			continue;
		}
		if (in->fx_open && fx_shows(in, i)) {
			continue;                /* that LED is an effect's just now */
		}
		if (notch) {
			out->level[ST_LED_TRACK_FIRST + i] = 0u;
		} else {
			lift(out, (uint8_t)(ST_LED_TRACK_FIRST + i), ST_LED_REVERSE);
		}
	}
}

/*
 * THE HAND ON THE TAPE (st72). The side row is REPLACED, not added to, while
 * a session is open: it has to read as a direction at a glance, and a beat
 * pulse on S4 or a loop marker on S1 lit beside it would read as "forward"
 * or "backward" when the tape is neither. They are back the instant the hand
 * lets go. The Track row is left alone.
 */
static void layer_scratch(const st_led_inputs_t *in, st_led_frame_t *out)
{
	uint8_t s[ST_LED_SIDE_COUNT] = { 0u, 0u, 0u, 0u };
	uint8_t i;

	if (!in->scr_on || !in->playing || !in->song_selected) {
		return;
	}
	if (fx_on_side(in)) {
		/* st73: THE EFFECTS KEEP S2 AND S3 (st_led_mvp.h). The hand is
		 * the two outer LEDs: the end the tape is going towards at
		 * full, the other end lit low for a scrub; both low at rest. */
		uint8_t back = 0u, fwd = 0u;

		if (in->scr_dir > 0) {
			fwd = ST_LED_SCR_MOVE;
			back = in->scr_scrub ? ST_LED_SCR_REST : 0u;
		} else if (in->scr_dir < 0) {
			back = ST_LED_SCR_MOVE;
			fwd = in->scr_scrub ? ST_LED_SCR_REST : 0u;
		} else {
			back = ST_LED_SCR_REST;
			fwd = ST_LED_SCR_REST;
		}
		out->level[ST_LED_S1] = back;
		out->level[ST_LED_S4] = fwd;
		return;
	}
	if (in->scr_dir > 0) {
		s[2] = ST_LED_SCR_MOVE;
		if (in->scr_scrub) {
			s[3] = ST_LED_SCR_MOVE;
		}
	} else if (in->scr_dir < 0) {
		s[1] = ST_LED_SCR_MOVE;
		if (in->scr_scrub) {
			s[0] = ST_LED_SCR_MOVE;
		}
	} else {
		s[1] = ST_LED_SCR_REST;
		s[2] = ST_LED_SCR_REST;
	}
	for (i = 0; i < ST_LED_SIDE_COUNT; i++) {
		out->level[ST_LED_SIDE_FIRST + i] = s[i];
	}
}

/*
 * A HAND ON ONE STEM (st77). See st_led_mvp.h: the stem's Track LED held
 * steady, and the side row saying which way, as master scratch says it.
 */
static void layer_stem_scratch(const st_led_inputs_t *in, st_led_frame_t *out)
{
	const uint8_t k = (uint8_t)(in->sscr_stem & 3u);
	/* the effects keep S2 and S3; the hand is then the two outer LEDs */
	const bool outer = fx_on_side(in);

	if (!in->sscr_on || in->scr_on || !in->playing || !in->song_selected) {
		return;
	}
	if (outer) {
		out->level[ST_LED_S1] = (in->sscr_dir < 0) ? ST_LED_SCR_MOVE
					: (in->sscr_dir > 0) ? 0u : ST_LED_SCR_REST;
		out->level[ST_LED_S4] = (in->sscr_dir > 0) ? ST_LED_SCR_MOVE
					: (in->sscr_dir < 0) ? 0u : ST_LED_SCR_REST;
	} else {
		out->level[ST_LED_SIDE_FIRST + 0u] = 0u;
		out->level[ST_LED_SIDE_FIRST + 1u] = (in->sscr_dir < 0) ? ST_LED_SCR_MOVE
						     : (in->sscr_dir > 0) ? 0u : ST_LED_SCR_REST;
		out->level[ST_LED_SIDE_FIRST + 2u] = (in->sscr_dir > 0) ? ST_LED_SCR_MOVE
						     : (in->sscr_dir < 0) ? 0u : ST_LED_SCR_REST;
		out->level[ST_LED_SIDE_FIRST + 3u] = 0u;
	}
	if (in->fx_open && fx_shows(in, k)) {
		return;                 /* that LED is an effect's just now */
	}
	out->level[ST_LED_TRACK_FIRST + k] = (in->sscr_dir != 0) ? ST_LED_SCR_MOVE
								 : ST_LED_SCR_REST;
}

/*
 * THE FX ACKNOWLEDGEMENT (st73; st74). Two flashes, framed by dark so that
 * they are two flashes on any background -- the loop chase's LED included.
 *
 *   ALL EIGHT LEDs   the target is the MASTER: FX mode has just opened there,
 *                    or the target has just gone back to it (st74).
 *   ONE Track LED    that stem is the target now.
 *
 * The topmost layer, because it is an answer to a gesture and lasts a
 * quarter of a second: it replaces the LEDs it uses for ST_LED_ACK_TOTAL_MS
 * and touches nothing else, and at TOTAL it is simply no longer drawn, so the
 * layers underneath are back on the very next frame with nothing to restore.
 */
static void layer_fx_ack(const st_led_inputs_t *in, st_led_frame_t *out)
{
	const uint32_t t = in->fx_ack_ms;
	const uint32_t a0 = ST_LED_ACK_GUARD_MS;
	const uint32_t a1 = a0 + ST_LED_ACK_ON_MS;
	const uint32_t b0 = a1 + ST_LED_ACK_GAP_MS;
	const uint32_t b1 = b0 + ST_LED_ACK_ON_MS;
	uint8_t lit, i;

	if (!in->fx_ack_on || t >= ST_LED_ACK_TOTAL_MS) {
		return;
	}
	lit = ((t >= a0 && t < a1) || (t >= b0 && t < b1)) ? ST_LED_MAX : 0u;
	if (in->fx_ack_all) {
		for (i = 0; i < ST_LED_COUNT; i++) {
			out->level[i] = lit;
		}
		return;
	}
	out->level[ST_LED_TRACK_FIRST + (in->fx_ack_stem & 3u)] = lit;
}

/*
 * SONG NAVIGATION (st78). See st_led_mvp.h for the five patterns.
 *
 * Above the FX acknowledgement in the frame, and it cannot meet it: an FX
 * acknowledgement needs the overlay open or FUNCTION + a Track, and with
 * the overlay open FUNCTION + Volume is the overlay's, not navigation's.
 * Only the four Track LEDs are written.
 */
static void nav_track_row(st_led_frame_t *out, uint8_t t1, uint8_t t2, uint8_t t3, uint8_t t4)
{
	out->level[ST_LED_TRACK_FIRST + 0u] = t1;
	out->level[ST_LED_TRACK_FIRST + 1u] = t2;
	out->level[ST_LED_TRACK_FIRST + 2u] = t3;
	out->level[ST_LED_TRACK_FIRST + 3u] = t4;
}

static void layer_nav(const st_led_inputs_t *in, st_led_frame_t *out)
{
	const uint32_t t = in->nav_ms;
	const uint8_t on = ST_LED_MAX;

	switch (in->nav_kind) {
	case ST_LED_NAV_NEXT:
	case ST_LED_NAV_PREV:
		if (t < ST_LED_NAV_CHASE_MS) {
			const uint32_t step = t / ST_LED_NAV_STEP_MS;          /* 0..3 */
			const uint32_t led = (in->nav_kind == ST_LED_NAV_NEXT) ? step : 3u - step;

			nav_track_row(out, 0u, 0u, 0u, 0u);
			out->level[ST_LED_TRACK_FIRST + led] = on;
			return;
		}
		break;
	case ST_LED_NAV_RESTART:
		if (t < ST_LED_NAV_RESTART_MS) {
			const uint32_t lit = 4u - t / ST_LED_NAV_BAR_MS;       /* 4,3,2,1 */

			nav_track_row(out, on, (lit >= 2u) ? on : 0u, (lit >= 3u) ? on : 0u,
				      (lit >= 4u) ? on : 0u);
			return;
		}
		break;
	case ST_LED_NAV_EMPTY:
		if (t < ST_LED_NAV_EMPTY_MS) {
			const uint8_t lv = ((t / ST_LED_NAV_BLINK_MS) % 2u == 0u) ? on : 0u;

			nav_track_row(out, lv, 0u, 0u, lv);
			return;
		}
		break;
	case ST_LED_NAV_MASH_ARM:
	case ST_LED_NAV_MASH_CANCEL:
		if (t < ST_LED_NAV_MASH_MS) {
			const bool first = t < ST_LED_NAV_MASH_MS / 2u;
			const bool outer = (in->nav_kind == ST_LED_NAV_MASH_ARM) ? first : !first;

			nav_track_row(out, outer ? on : 0u, outer ? 0u : on, outer ? 0u : on,
				      outer ? on : 0u);
			return;
		}
		break;
	case ST_LED_NAV_FAILED:
		if (t < ST_LED_NAV_FAILED_MS) {
			const uint8_t lv = ((t / ST_LED_NAV_FAIL_MS) % 2u == 0u) ? on : 0u;

			nav_track_row(out, lv, lv, lv, lv);
			return;
		}
		break;
	default:
		break;
	}
	/* The confirmation has run (or there was none) and the song is still
	 * on its way. */
	if (in->nav_loading) {
		nav_track_row(out, 0u, ST_LED_NAV_LOADING, ST_LED_NAV_LOADING, 0u);
	}
}

/*
 * A STEM-BASED TRANSITION IN PROGRESS (st83). See st_led_mvp.h: a brief
 * inversion of the Track LED of each stem that is on the incoming song or
 * part way to it. Under the FX acknowledgement and the navigation
 * confirmations, which are answers to gestures; over everything else, which
 * it leaves alone outside its 60 ms.
 */
static void layer_mash(const st_led_inputs_t *in, st_led_frame_t *out)
{
	uint8_t i;

	if (!in->mash_on || !in->playing || !in->song_selected) {
		return;
	}
	for (i = 0; i < ST_LED_TRACK_COUNT; i++) {
		const bool moving = ((in->mash_moving_mask >> i) & 1u) != 0u;
		const bool incoming = ((in->mash_in_mask >> i) & 1u) != 0u;
		const uint32_t period = moving ? ST_LED_MASH_FAST_MS : ST_LED_MASH_SLOW_MS;
		uint8_t *const lv = &out->level[ST_LED_TRACK_FIRST + i];

		if ((!moving && !incoming) || in->mash_ms % period >= ST_LED_MASH_BLIP_MS) {
			continue;
		}
		*lv = (*lv > ST_LED_MASH_DARK_OVER) ? 0u : ST_LED_MASH_BLIP;
	}
}

static void decide_playing(const st_led_inputs_t *in, st_led_frame_t *out)
{
	uint8_t i;
	uint8_t env;
	/*
	 * THE LOOP CHASE. While a loop is running -- momentary or latched --
	 * the Track row stops being a beat pulse and becomes a position
	 * display: exactly one LED at full brightness, advancing
	 * T1 -> T2 -> T3 -> T4 in tempo, T1 on the downbeat.
	 *
	 * It is HELD rather than pulsed, which is the whole difference: a
	 * pulse says "a beat happened", a held light says "you are here". A
	 * looping player needs the second, and needs it visible between beats.
	 *
	 * NO SECOND CLOCK, and no new timing state anywhere. beat_index comes
	 * from the same single st_beat_pulse() call every other light here is
	 * derived from, computed on the authoritative song_frame -- which,
	 * while a loop is running, IS the loop playback frame -- against the
	 * selected STIX record's own bpm_q8 and downbeat_frame. beat_index and
	 * valid are set independently of in_pulse (st_beat_phase.c), which is
	 * why holding through the gaps needs nothing added to that module.
	 *
	 * WITHOUT A LOOP NOTHING HERE APPLIES. The pulse-and-accent display
	 * below is physically verified and is left exactly as it is.
	 */
	const bool loop_chase = (in->loop_state != ST_LED_LOOP_NONE) &&
				 in->beat.valid;

	all_dark(out);

	/* THE LOOP MARKER, on S1 and nowhere else. A LATCHED loop is solid, so
	 * it is visible even between beats -- which is the point: a latched
	 * loop is still running when the player's hands are off the device. A
	 * MOMENTARY loop only ever shows inside the pulse, below, so it reads
	 * as "live" rather than "held".
	 *
	 * PHYSICALLY VERIFIED on a real SP-1 and NOT to be redesigned: an
	 * earlier revision of this checkpoint replaced this with a Track-row
	 * quarter chase. That is reverted -- the shipped indication works. */
	if (in->loop_state == ST_LED_LOOP_LATCHED) {
		out->level[ST_LED_S1] = ST_LED_MAX;
	}

	/* Set BEFORE the between-pulses return, because the chase is the one
	 * thing on this row that stays lit between beats. */
	if (loop_chase) {
		for (i = 0; i < ST_LED_TRACK_COUNT; i++) {
			out->level[i] = (i == in->beat.beat_index)
					? ST_LED_MAX : 0u;
		}
	}

	/*
	 * ---- THE AUDIO-REACTIVE TRACK ROW -------------------------------
	 * Set BEFORE the beat is even consulted, and NOT inside any pulse
	 * window, because the audio does not stop between beats. Each light
	 * is its own stem's level, straight through.
	 *
	 * This runs whether or not the tempo is trustworthy: a song with no
	 * usable BPM still has audio, and the lights should still show it.
	 * That is the practical difference from the beat display, which had
	 * nothing to draw without a tempo.
	 */
	if (!loop_chase) {
		for (i = 0; i < ST_LED_TRACK_COUNT; i++) {
			out->level[i] = in->stem_activity[i];
		}
	}

	if (!in->beat.valid || !in->beat.in_pulse) {
		return;   /* no beat to show on the side row; the Track row
			    * above has already been drawn from the audio */
	}
	env = in->beat.envelope;

	if (in->loop_state == ST_LED_LOOP_MOMENTARY) {
		/* The SAME envelope value S4 carries -- one shared beat, not a
		 * second animation with its own timing. */
		out->level[ST_LED_S1] = env;
	}

	/* S4 carries the beat, and is now the ONLY light that does. S1..S3
	 * stay dark during playback -- playback outranks the charging gauge. */
	out->level[ST_LED_S4] = env;
}

void st_led_mvp_decide(const st_led_inputs_t *in, st_led_frame_t *out)
{
	uint8_t i;

	/* 1. POWER-OFF outranks everything. */
	if (in->sequence == ST_LED_SEQ_SHUTDOWN) {
		decide_shutdown(in, out);
		return;
	}

	/* 2. POWER-ON. */
	if (in->sequence == ST_LED_SEQ_BOOT) {
		decide_boot(in, out);
		return;
	}

	/* 3. TRANSFER: all four Track LEDs blink together. The side row is NOT
	 *    part of the transfer display -- it keeps showing the battery
	 *    gauge, because ADC sampling is deliberately paused during a
	 *    transfer and the gauge is sticky, so what is shown is the last
	 *    trustworthy reading rather than a stale guess. A charging step
	 *    keeps blinking through the transfer for the same reason.
	 *
	 *    (This is a correction: the side row used to go dark here, on the
	 *    reasoning that a charge gauge might be misread as transfer
	 *    progress. The product rule is that a powered-on, not-playing SP-1
	 *    always shows its battery level, and a transfer is exactly such a
	 *    state -- the four blinking Track LEDs are the transfer indication
	 *    and are not ambiguous with a static side-row gauge.) */
	if (in->transfer_active) {
		all_dark(out);
		for (i = 0; i < ST_LED_TRACK_COUNT; i++) {
			out->level[i] = in->transfer_blink_on ? ST_LED_MAX : 0u;
		}
		gauge_on_side(in, out,
			      /*blink_step=*/(in->batt_state == ST_LED_BATT_CHARGING));
		return;
	}

	/* THE SIDE ROW HAS EXACTLY TWO STATES, and transport alone picks which:
	 *
	 *    playing      -> S1..S3 dark, S4 carries the beat envelope.
	 *    not playing  -> the four-step battery gauge, continuously.
	 *
	 * There is no third "idle, therefore dark" case. A powered-on SP-1 that
	 * is not playing shows its charge level -- with no song selected, with a
	 * song selected but stopped, on battery, on USB, charging, full, or with
	 * a Track button held. The ONLY thing that darkens the side row while
	 * stopped is a reading the gauge itself refuses to trust, which
	 * gauge_on_side() handles by leaving it dark rather than inventing a
	 * level.
	 *
	 * Decided BEFORE solo so that solo overrides the track row only, which
	 * is what lets S4 keep pulsing (playing) or the gauge stay lit
	 * (stopped) while a stem is soloed. */
	if (in->playing && in->song_selected) {
		decide_playing(in, out);
	} else {
		all_dark(out);
		/* Blink ONLY while actually charging. CHARGE_COMPLETE renders
		 * all four solid (gauge_on_side() forces the level to full);
		 * blinking its top step would read as "still charging", and
		 * CHARGER_ABSENT/LOW render their measured level continuously. */
		gauge_on_side(in, out,
			      /*blink_step=*/(in->batt_state == ST_LED_BATT_CHARGING));
	}

	/* 3b. THE FX LAYER, OVER the transport's frame rather than instead of
	 *     it (st70; see "THE LAYERS" above). */
	layer_fx(in, out, in->playing && in->song_selected &&
			  in->loop_state != ST_LED_LOOP_NONE && in->beat.valid);

	/* 3c. REVERSE, on the stem's Track LED -- unless an engaged effect
	 *     owns that LED (overlay open). */
	layer_reverse(in, out);

	/* 3d. A HAND ON THE TAPE (st72): the side row says which way. */
	layer_scratch(in, out);

	/* 3e. A HAND ON ONE STEM (st77): its Track LED says which stem, the
	 *     side row which way. */
	layer_stem_scratch(in, out);

	/* 4. IMMEDIATE SOLO overrides the track row, at any transport state.
	 *    Any nonzero mask means at least one Track is physically down.
	 *    NOT WHILE THE OVERLAY IS OPEN: those buttons are effects there,
	 *    and the overlay's claim keeps them out of solo_mask anyway --
	 *    this says so here rather than relying on it. */
	if (!in->fx_open && (in->solo_mask & ST_LED_TRACK_MASK_ALL) != 0u) {
		decide_solo_tracks(in, out);
	}

	/* 4b. A STEM-BASED TRANSITION IN PROGRESS (st83): a blip on the Track
	 *     LED of each stem that is on, or on its way to, the incoming song. */
	layer_mash(in, out);

	/* 5. THE FX ACKNOWLEDGEMENT (st73/st74): all eight LEDs or one Track
	 *    LED, 280 ms. */
	layer_fx_ack(in, out);

	/* 6. SONG NAVIGATION (st78): the Track row, 180-250 ms, then gone. */
	layer_nav(in, out);
}
