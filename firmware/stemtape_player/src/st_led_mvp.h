/*
 * st_led_mvp.h — THE single semantic owner of all eight Stem Tape LEDs.
 *
 * PURE: no Zephyr, no GPIO, no timers, no clock of its own. main.c reads the
 * real runtime state, fills st_led_inputs_t, calls st_led_mvp_decide(), and
 * renders the resulting eight brightness levels through the existing
 * TIMER3/GPIO soft-PWM driver.
 *
 * PHYSICAL MAP. Index 0..3 are the Track LEDs T1..T4 above the four Track
 * buttons; index 4..7 are the side LEDs S1..S4, ordered from nearest PLAY
 * (S1, index 4) to nearest FUNCTION (S4, index 7). This matches
 * docs/stem-tape-led-feedback-v1.md section 1 and main.c's pinned arrays:
 *
 *   0..3 -> track_leds[0..3] = P0.29, P0.26, P1.15, P1.14
 *   4..7 -> leds[0..3]       = P1.13, P0.00, P1.12, P0.01
 *
 * DIRECTION CAVEAT, carried from the protocol doc rather than dropped: that
 * document states the PLAY-end/FUNCTION-end direction of the side row is NOT
 * hardware-confirmed. If the physical device shows S4's tempo pulse at the
 * PLAY end instead, the side row is reversed and the fix is to reverse the
 * side mapping in main.c's led_apply_frame(); nothing in this module depends
 * on the direction beyond the S1..S4 index order.
 *
 * BRIGHTNESS, NOT A THREE-STATE VOCABULARY. Every LED carries a 0..255
 * level. The renderer gives each pin its own sigma-delta duty, so a level is
 * a real brightness rather than a name for one of three duties. That is what
 * the beat envelope, the fade-out and the activity scaling need.
 */

#ifndef ST_LED_MVP_H_
#define ST_LED_MVP_H_

#include <stdbool.h>
#include <stdint.h>

#include "st_beat_phase.h"

#define ST_LED_TRACK_COUNT 4u
#define ST_LED_SIDE_COUNT  4u
#define ST_LED_COUNT       (ST_LED_TRACK_COUNT + ST_LED_SIDE_COUNT)

#define ST_LED_TRACK_FIRST 0u
#define ST_LED_SIDE_FIRST  4u
#define ST_LED_S1          (ST_LED_SIDE_FIRST + 0u)   /* nearest PLAY */
#define ST_LED_S2          (ST_LED_SIDE_FIRST + 1u)
#define ST_LED_S3          (ST_LED_SIDE_FIRST + 2u)
#define ST_LED_S4          (ST_LED_SIDE_FIRST + 3u)   /* nearest FUNCTION */

#define ST_LED_MAX 255u

/* ---- the FX and reverse layers (st70; levels and sharing redone in st71) - */
/* The brightest an effect's light gets on a Track LED: below ST_LED_MAX, so
 * the loop chase's LED is still the brightest thing on a row it shares. */
#ifdef ST_LED_FX_MAX_OVERRIDE        /* mutation testing only */
#define ST_LED_FX_MAX        ST_LED_FX_MAX_OVERRIDE
#else
#define ST_LED_FX_MAX        150u
#endif
/* st73: ... and with NO loop chase on the row there is nothing to stay
 * under, so an effect's light has the whole range. The device reported the
 * effect lights as not reactive enough: 56..150 is under three to one, and
 * an eye reads brightness by ratio. */
#define ST_LED_FX_TRACK_MAX  255u
/* An engaged effect whose signal is silent: on, visibly. (st70 used 36, and
 * on the device "engaged" was not told from "off".) */
#define ST_LED_FX_FLOOR      56u
/* st74: THE FILTER'S CEILING WHEN IT IS FULLY CLOSED, as a percentage of the
 * way from the floor to the cap. Wide open it has the whole range; each of
 * the twenty positions toward closed takes a twentieth of the difference off
 * the top, so where the cutoff is can be seen without waiting for the level
 * to say so. */
#define ST_LED_FX_FILTER_SHUT 40u
/* The rack's published level: 0 (silence) .. 16 (as loud as that effect's
 * signal has recently been), 1.5 dB a step -- st_fx.h, ST_FX_VIS_REL_MAX. */
#define ST_LED_FX_LEVEL_SPAN 16u
/*
 * st71: AN EFFECT ON THE LOOP CHASE'S OWN LED. Composition by max() meant
 * that LED was simply full brightness for the whole beat the chase sat on it
 * -- and with a quarter- or eighth-bar loop the chase never leaves one LED,
 * so that effect's light was masked for as long as the loop ran. There the
 * effect is drawn as a DIP instead: the chase LED comes down from full by up
 * to this much as the effect's light goes up. It never falls below
 * ST_LED_MAX - ST_LED_FX_DIP = 160, which is above ST_LED_FX_MAX: the chase
 * LED is the brightest LED on the row at every instant, with or without an
 * effect on it, and the effect's flashes are visible on it as dips.
 */
#define ST_LED_FX_DIP        95u
/* Overlay shut: S2 / S3 carry the effects still sounding. Nothing shares
 * those LEDs, so they use the whole range and a higher floor. */
#define ST_LED_FX_SIDE_MAX   255u
#define ST_LED_FX_SIDE_FLOOR 72u
/* A reversed stem between beats. */
#define ST_LED_REVERSE       150u
/*
 * ---- the FX acknowledgement (st73; st74) ----------------------------------
 * The FX target is not displayed; it is SAID, when it is set, with two
 * flashes at full brightness:
 *
 *   on ALL EIGHT LEDs   the target is the MASTER -- FX mode has just opened
 *                       (it opens there), or a FUNCTION + Track hold on the
 *                       stem that was the target has sent it home (st74);
 *   on ONE Track LED    that stem is the target -- a FUNCTION + Track hold
 *                       has just committed it, WITH THE BUTTON STILL DOWN
 *                       (st74; st73 answered on the release).
 *
 * The dark guard either side is what makes them two flashes whatever is
 * underneath -- on the loop chase's own LED, which is already at full, the
 * flashes would otherwise be the chase with one notch in it.
 *
 *     ms   0    40        110      170        240    280
 *          |dark| FLASH    | dark   | FLASH    | dark |  then the layers
 *
 * Tuning constants. The whole thing is 280 ms and then it is gone.
 */
#define ST_LED_ACK_GUARD_MS  40u
#define ST_LED_ACK_ON_MS     70u
#define ST_LED_ACK_GAP_MS    60u
#define ST_LED_ACK_TOTAL_MS  (2u * ST_LED_ACK_GUARD_MS + 2u * ST_LED_ACK_ON_MS + \
			      ST_LED_ACK_GAP_MS)
/* ---- song navigation (st78) ----------------------------------------------
 *
 * A confirmation on the TRACK ROW ONLY (T1..T4). The side row is never
 * touched: it keeps the beat or the battery gauge underneath.
 *
 *   NEXT      one light running T1 -> T2 -> T3 -> T4, ST_LED_NAV_STEP_MS each.
 *   PREVIOUS  one light running T4 -> T3 -> T2 -> T1, the same pace.
 *   RESTART   all four on, then the bar collapses toward T1:
 *             T1234 | T123 | T12 | T1, ST_LED_NAV_BAR_MS each.
 *   EMPTY     the two outer lights (T1 + T4) twice: there is nothing between.
 *   FAILED    all four, three quick flashes.
 *   LOADING   T2 + T3 at ST_LED_NAV_LOADING, steady, for as long as a song
 *             change is still in progress AFTER its confirmation has run.
 *
 * Each replaces the Track row for its own duration and is then simply not
 * drawn, so whatever was underneath is back on the next frame.
 */
#define ST_LED_NAV_STEP_MS     45u    /* next / previous: per LED */
#define ST_LED_NAV_CHASE_MS    (4u * ST_LED_NAV_STEP_MS)              /* 180 */
#define ST_LED_NAV_BAR_MS      50u    /* restart: per stage */
#define ST_LED_NAV_RESTART_MS  (4u * ST_LED_NAV_BAR_MS)               /* 200 */
#define ST_LED_NAV_BLINK_MS    80u    /* empty: on and off time */
#define ST_LED_NAV_EMPTY_MS    (3u * ST_LED_NAV_BLINK_MS)             /* 240 */
#define ST_LED_NAV_FAIL_MS     50u    /* failed: on and off time */
#define ST_LED_NAV_FAILED_MS   (5u * ST_LED_NAV_FAIL_MS)              /* 250 */
#define ST_LED_NAV_LOADING     110u   /* loading: T2 + T3 level */

#define ST_LED_NAV_NONE        0u
#define ST_LED_NAV_NEXT        1u
#define ST_LED_NAV_PREV        2u
#define ST_LED_NAV_RESTART     3u
#define ST_LED_NAV_EMPTY       4u
#define ST_LED_NAV_FAILED      5u
/* st83, a stem-based transition (st_mash.h). The same row, the same layer:
 *   ARM      T1 + T4, then T2 + T3 -- two songs closing on each other.
 *   CANCEL   T2 + T3, then T1 + T4 -- and parting again.
 * A transition that completes shows NEXT, because that is what happened; one
 * that is refused shows FAILED. */
#define ST_LED_NAV_MASH_ARM    6u
#define ST_LED_NAV_MASH_CANCEL 7u
#define ST_LED_NAV_MASH_MS     240u   /* both halves */

/* ---- a transition in progress (st83) ------------------------------------
 * While a transition is armed, a stem that is playing the INCOMING song
 * says so on its own Track LED with a brief blip once a second, and a stem
 * that is part way across -- its filter moving, or silent at the middle --
 * with the same blip four times as often. The blip INVERTS the LED for 60 ms
 * (a lit LED goes dark, a dark one lights), so it reads on a stem that is
 * sounding and on one that is not, and for the other 94% of the time the LED
 * is whatever every other layer made it. */
#define ST_LED_MASH_SLOW_MS    960u
#define ST_LED_MASH_FAST_MS    240u
#define ST_LED_MASH_BLIP_MS    60u
#define ST_LED_MASH_BLIP       170u   /* what a dark LED blips to */
#define ST_LED_MASH_DARK_OVER  96u    /* an LED above this blips dark instead */

/* ---- the scratch layer (st72) -------------------------------------------- */
/* The tape moving under the hand: the side LED(s) on the side it is going. */
#define ST_LED_SCR_MOVE      255u
/* The tape held still: the two middle side LEDs, lower. */
#define ST_LED_SCR_REST      110u
/* fx_stutter_state: st_fx.h's st_fx_stut_state_t, restated so this header
 * stays free of the rack (the LED gate asserts they agree). */
/* How long the parameter bar stays after the press that moved it (main.c). */
#define ST_LED_PARAM_LINGER_MS 700u
#define ST_LED_STUT_IDLE     0u
#define ST_LED_STUT_FIRST    1u
#define ST_LED_STUT_REPEAT   2u

/* All four Track bits of a solo mask. Deliberately the same bit order as
 * st_ladder.h's ST_LADDER_T1..T4 -- bit k is Track (k+1) -- because the
 * value that arrives here IS that decoder's mask, unmodified. */
#define ST_LED_TRACK_MASK_ALL 0xFu

/* ---- centralized timing, all milliseconds ------------------------------
 * The boot and shutdown sequences are driven from firmware time, never from
 * a sleep loop: main.c passes the elapsed ms and this module decides what
 * that instant looks like. Nothing here blocks audio or control. */
#define ST_LED_TRACK_BLINK_MS   100u   /* track blink, boot and shutdown */
#define ST_LED_SIDE_HOLD_MS     100u   /* side row full before it fades */
#define ST_LED_SIDE_FADE_MS     300u   /* side row fade to dark */
#define ST_LED_BATT_PREVIEW_MS  750u   /* boot's own gauge tail; the stopped
					* state then draws the SAME gauge
					* continuously, so this is only how long
					* the BOOT SEQUENCE runs on for, never a
					* timeout after which the row darkens */

#define ST_LED_BOOT_FADE_END_MS  (ST_LED_SIDE_HOLD_MS + ST_LED_SIDE_FADE_MS)
#define ST_LED_BOOT_TOTAL_MS     (ST_LED_BOOT_FADE_END_MS + ST_LED_BATT_PREVIEW_MS)
#define ST_LED_SHUTDOWN_TOTAL_MS (ST_LED_SIDE_HOLD_MS + ST_LED_SIDE_FADE_MS)

/* Charging blink phase period is supplied by the caller as a boolean. */

/* ---- battery ------------------------------------------------------------
 * Ported from the approved local gauge. Two safety rules matter: an
 * unavailable or failed reading is NEVER "low", and a level that was never
 * seeded is NEVER rendered as a charge. The threshold constants come from
 * the pinned Tape Looper source, which labels them PLACEHOLDERS until
 * calibrated; that provisional status is inherited unchanged. */
#define ST_LED_BATT_THR_1  2020u
#define ST_LED_BATT_THR_2  2140u
#define ST_LED_BATT_THR_3  2260u
#define ST_LED_BATT_HYSTERESIS_COUNTS 18u
#define ST_LED_BATT_EMA_SHIFT          3u
#define ST_LED_BATT_LEVEL_COUNT        4u
#define ST_LED_BATT_LOW_LEVEL          1u

typedef enum {
	ST_LED_BATT_UNAVAILABLE = 0,
	ST_LED_BATT_FAULT,
	ST_LED_BATT_CHARGER_ABSENT,
	ST_LED_BATT_CHARGING,
	ST_LED_BATT_CHARGE_COMPLETE,
	ST_LED_BATT_LOW,
} st_led_batt_state_t;

typedef struct {
	int32_t ema;
	uint8_t level;        /* sticky 1..4; 0 == never seeded */
	bool    ever_valid;
	bool    last_read_ok;
} st_led_batt_gauge_t;

void st_led_batt_reset(st_led_batt_gauge_t *g);
void st_led_batt_update(st_led_batt_gauge_t *g, bool valid, int32_t raw_adc);
st_led_batt_state_t st_led_batt_classify(const st_led_batt_gauge_t *g,
					  bool charger_present, bool charging_now);

/* ---- one-shot sequences ------------------------------------------------- */
typedef enum {
	ST_LED_SEQ_NONE = 0,
	ST_LED_SEQ_BOOT,       /* power-on, including the battery preview */
	ST_LED_SEQ_SHUTDOWN,   /* power-off, before SYSTEM_OFF */
} st_led_seq_t;

/* ---- global loop display state (see st_led_inputs_t::loop_state) -------- */
typedef enum {
	ST_LED_LOOP_NONE = 0,
	ST_LED_LOOP_MOMENTARY,   /* PLAY still held */
	ST_LED_LOOP_LATCHED,     /* survives the release */
} st_led_loop_t;

/* ---- inputs -------------------------------------------------------------
 * Every field is real runtime state. Nothing here is a mode flag the LED
 * layer chose for its own convenience. */
typedef struct {
	st_led_seq_t sequence;      /* NONE unless a boot/shutdown animation runs */
	uint32_t     sequence_ms;   /* ms elapsed since that sequence started */

	bool song_selected;
	bool playing;

	bool transfer_active;
	bool transfer_blink_on;

	/* IMMEDIATE MOMENTARY SOLO, AS A CHORD MASK. Bit k set == Track (k+1)
	 * physically held right now -- set from the instant the button goes
	 * down, cleared the instant it is released. No threshold, no latch, no
	 * persistent state.
	 *
	 * THE SAME MASK THE MIXER USES. main.c drives trk[k].solo from these
	 * exact bits, so what is lit and what is heard cannot disagree: they
	 * are one value, not two that have to be kept in step. 0 == nothing
	 * held == normal playback display. */
	uint8_t solo_mask;          /* bits 0..3; see st_ladder.h */

	/* Beat phase, envelope and bar position, all from one st_beat_pulse()
	 * call on the authoritative song_frame. */
	st_beat_pulse_t beat;

	/* GLOBAL LOOP. Shown on S1 only, and only while playing, so the beat
	 * indication the player actually performs to is never disturbed: the
	 * Track row keeps its pulse and chase, and S4 keeps the tempo, exactly
	 * as they are without a loop.
	 *
	 *   NONE       S1 dark      (ordinary playback)
	 *   MOMENTARY  S1 pulses    with the same beat envelope -- "this is
	 *                           live and will end when you let go"
	 *   LATCHED    S1 SOLID     -- "this is holding on its own now"
	 *
	 * Pulsing vs solid is the distinction, which reads at a glance and
	 * costs no extra animation, no extra timer and no second clock. */
	st_led_loop_t loop_state;

	/* ---- THE FX LAYER (st70: a layer, not a tier; st74: a layer that
	 * blanks nothing) ----------------------------------------------------
	 * Drawn OVER the transport's frame, never instead of it. Opening the
	 * overlay changes no light: the Track row is still the four stem
	 * meters (or the loop chase) and the side row is still the beat and the
	 * loop marker. st_led_mvp.c, "THE LAYERS", has the whole composition.
	 *
	 *   OVERLAY OPEN
	 *     TRACK row  each effect has a LED, in BUTTON order (T1 Filter,
	 *                T2 Echo, T3 Distortion, T4 Stutter). WHILE AN EFFECT
	 *                IS ENGAGED OR STILL RINGING that LED is the effect's
	 *                and shows what it is doing to the sound (fx_light() in
	 *                the .c); the rest of the time, and on the other three,
	 *                it is the stem's meter / the chase.
	 *     SIDE row   the song's: beat on S4, loop marker on S1. A four-LED
	 *                bar while a parameter is being moved.
	 *   OVERLAY SHUT, an effect still on
	 *     S2 / S3    tone effects / time effects, same behaviour.
	 *
	 * Everything below the mask fields is MEASURED FROM THE RACK by the
	 * audio thread (st_fx_visual(), st_fx.h) and published per block --
	 * this module still owns no clock and reads no audio. */
	bool    fx_open;
	uint8_t fx_momentary;   /* bit per effect, button order */
	uint8_t fx_latched;     /* bit per effect, button order */
	uint8_t fx_live;        /* bit per effect: the rack has work to do for
				 * it -- includes an echo ringing after release */
	uint8_t fx_level_filter;  /* 0..16, relative (st_fx.h): the filtered signal */
	uint8_t fx_level_echo;    /* the repeats coming off the delay line */
	uint8_t fx_level_dirt;    /* the accents going into the distortion */
	uint8_t fx_filter_pos;    /* st74: the filter's parameter, 0 (open) .. 20
				   * (closed): the ceiling of its light */
	uint8_t fx_stutter_state; /* ST_LED_STUT_* */
	uint8_t fx_stutter_phase; /* 0..15 through the fragment being repeated */
	bool    fx_param_show;    /* a parameter is being moved right now */
	uint8_t fx_param_value;   /* 0..20 */

	/* ---- THE ACKNOWLEDGEMENT (st73; st74) --------------------------------
	 * The FX target was stated `fx_ack_ms` milliseconds ago (main.c's
	 * clock; this module still has none): FX mode opened, or a FUNCTION +
	 * Track hold or a FUNCTION + Volume walk set it. `fx_ack_all` says it
	 * is the MASTER -- all eight LEDs -- otherwise it is stem `fx_ack_stem`
	 * and that one Track LED. Drawn over everything else for
	 * ST_LED_ACK_TOTAL_MS, then not at all. main.c raises it once per
	 * statement and never for a latch or a reverse. */
	bool     fx_ack_on;
	bool     fx_ack_all;      /* st74 */
	uint8_t  fx_ack_stem;     /* 0..3; meaningful when !fx_ack_all */
	uint32_t fx_ack_ms;

	/* ---- MASTER SCRATCH (st72) -----------------------------------------
	 * A hand is on the tape (FUNCTION + rocker, st_scratch.h). What is
	 * shown is what the AUDIO ENGINE says the tape is doing -- published
	 * per block from its own signed velocity -- not what the rocker is
	 * asking for, so the lights follow the tape through a turn.
	 *
	 * The SIDE row, all four LEDs, for as long as the hand is on:
	 *
	 *     held still          . # # .     (ST_LED_SCR_REST)
	 *     forward             . . # .
	 *     forward, scrub      . . # #
	 *     backward            . # . .
	 *     backward, scrub     # # . .
	 *
	 * st73: WITH AN EFFECT'S LIGHT ON S2 OR S3 (overlay shut, an effect
	 * latched or ringing) the hand takes only the two OUTER LEDs and the
	 * effects keep the middle two -- st72 replaced the whole row, so a
	 * latched effect's light vanished for as long as the tape was being
	 * scratched, which is exactly when it is most worth watching:
	 *
	 *     held still          r fx fx r    (r = ST_LED_SCR_REST)
	 *     forward             . fx fx #
	 *     forward, scrub      r fx fx #
	 *     backward            # fx fx .
	 *     backward, scrub     # fx fx r
	 *
	 * Static patterns: this layer owns no clock either. The TRACK row is
	 * not touched -- the meters, the effects and the loop chase carry on,
	 * and because the chase is beat_index of the one authoritative
	 * song_frame, it runs backwards when the tape does and stands still
	 * when the tape does, with nothing here making it. */
	bool    scr_on;
	int8_t  scr_dir;        /* -1 backward, 0 held still, +1 forward */
	bool    scr_scrub;
	/* ---- INDEPENDENT STEM SCRATCH (st77) --------------------------------
	 * A hand is on ONE stem (FUNCTION + that stem's fader, st_stem_scr.h).
	 * Again what the AUDIO ENGINE says that stem is doing.
	 *
	 *   WHICH STEM   its Track LED, held steady for as long as the hand is
	 *                on: full while the stem is being moved, ST_LED_SCR_REST
	 *                while it is held still. It is the one Track LED that
	 *                is not following the music. (With the overlay open, an
	 *                engaged effect keeps that LED, as it does over reverse.)
	 *   WHICH WAY    the side row, exactly as master scratch draws a tape
	 *                that is not being scrubbed.
	 *
	 * The other three Track LEDs, the loop chase and the effects are not
	 * touched. Master scratch outranks it in the audio engine, so both are
	 * never on together; if they were, master scratch's is the one drawn.
	 * No clock: static patterns, gone on the frame the hand is off. */
	bool    sscr_on;
	uint8_t sscr_stem;      /* 0..3 */
	int8_t  sscr_dir;       /* -1 backward, 0 held still, +1 forward */
	/* ---- REVERSE (st70) ------------------------------------------------
	 * Bit k = the audio engine is playing stem k backwards. From the
	 * engine's own heads, not from the gesture. Shown on that stem's Track
	 * LED (st74: with the overlay open too, unless an engaged effect has
	 * that LED) as a light that blinks OFF on each beat. */
	uint8_t reverse_mask;

	/* ---- THE TRACK ROW ITSELF, one stem each ---------------------------
	 * Per-stem audio activity, 0..255, and during playback this IS the
	 * Track LED level -- not a scale factor on something else. Index k is
	 * the stem behind Track (k+1); they are four independent values and
	 * nothing here ever mixes them.
	 *
	 * ALREADY ENVELOPED AND ALREADY CURVED. st_stem_meter.h owns the
	 * attack, the release, the noise floor, the sensitivity and the
	 * logarithmic brightness map, and hands the finished level here. This
	 * module re-shapes none of it, so there is exactly one place to tune
	 * how the lights feel and no second curve to keep in step.
	 *
	 * 0 means the stem is genuinely silent -- below the meter's noise
	 * floor -- and the light is off. There is deliberately no tempo input
	 * anywhere in this path: a stem silent for a bar reads dark for that
	 * bar, and a stem sustaining across four beats stays lit across all
	 * four. */
	uint8_t stem_activity[ST_LED_TRACK_COUNT];

	/* ---- SONG NAVIGATION (st78) -----------------------------------------
	 * `nav_kind` (ST_LED_NAV_*) was confirmed `nav_ms` milliseconds ago on
	 * main.c's clock. `nav_loading` is true while a song change has been
	 * asked for and the new song is not yet selected. Track row only. */
	uint8_t  nav_kind;
	uint32_t nav_ms;
	bool     nav_loading;

	/* ---- A STEM-BASED TRANSITION (st83) --------------------------------
	 * `mash_on` while one is armed. `mash_in_mask` bit k: stem k is playing
	 * the incoming song. `mash_moving_mask` bit k: stem k is not fully open
	 * (crossing, or waiting at the middle). `mash_ms` is any free-running
	 * millisecond clock; only its phase is used. Track row only. */
	bool     mash_on;
	uint8_t  mash_in_mask;
	uint8_t  mash_moving_mask;
	uint32_t mash_ms;

	st_led_batt_state_t batt_state;
	uint8_t             batt_level;     /* 1..4; 0 == never seeded */
	bool                batt_blink_on;
} st_led_inputs_t;

typedef struct {
	uint8_t level[ST_LED_COUNT];   /* 0..255 per LED */
} st_led_frame_t;

/*
 * THE decision. Pure, total and deterministic: same inputs, same eight
 * levels, no internal state and no clock. Every LED is assigned on every
 * call, so none can retain a value from a previous frame.
 *
 * PRIORITY, highest first -- the order the product owner set:
 *   1. shutdown animation
 *   2. boot animation (whose last phase is the battery gauge, which then
 *      simply continues into the stopped state below -- the handover is
 *      seamless because both draw the identical gauge)
 *   3. transfer: TRACK row blinks; the side row keeps the gauge
 *   4. immediate Track-button solo: TRACK row only, never the side row
 *   5. playing: beat pulse + bar chase on the track row, S4 tempo pulse
 *   6. any powered-on, not-playing state: the persistent battery gauge
 *   7. an untrusted battery reading: side row dark, never a fabricated level
 *
 * THE SIDE ROW IS NEVER DARK MERELY BECAUSE THE DEVICE IS IDLE. A powered-on
 * SP-1 that is not playing shows its charge level continuously -- with no
 * song selected, with a song selected but stopped, on battery, on USB,
 * charging, full, mid-transfer, or with a Track button held. The only thing
 * that darkens it while stopped is item 7.
 */
void st_led_mvp_decide(const st_led_inputs_t *in, st_led_frame_t *out);

#endif /* ST_LED_MVP_H_ */
