/*
 * st_fx_ctl.h — the FX control overlay: chord entry, scope, target, momentary
 * and latch. Pure: no Zephyr, no allocation, no clock of its own, no audio.
 *
 * main.c calls st_fx_ctl_service() once per control pass with the raw button
 * states and a millisecond stamp, and gets back a complete picture: whether
 * the overlay is open, which scope, which stem the one rack sits on, which
 * effects are sounding, and which of the raw button events the overlay has
 * CONSUMED so no normal-mode handler may also process them.
 *
 * ======================================================================
 * ONE RACK. NOT FIVE.
 * ======================================================================
 * There is exactly one DSP rack. STEM scope inserts it on one selected stem;
 * GLOBAL scope inserts it over the complete audible mix (the MASTER, which is
 * where FX mode opens, st74). Walking the target
 * MOVES that rack -- the stem it leaves returns to dry, and no second rack is
 * created. Latch state belongs to the rack and follows it.
 *
 * ======================================================================
 * THE FOUR FIXED EFFECTS
 * ======================================================================
 * Physical button order is NOT the DSP order, and both matter:
 *
 *   button   effect          DSP position
 *   T1       Filter          2nd
 *   T2       Delay/Echo      4th   <-- last, so it repeats the finished sound
 *   T3       Distortion      3rd
 *   T4       Stutter         1st   <-- first: it is a source, and the other
 *                                      three work on what it repeats
 *
 * Every mask in this header is in BUTTON order. st_fx_signal_order[] maps a
 * DSP slot to the button-order index, and it is the only place the two
 * orderings are allowed to meet.
 */

#ifndef ST_FX_CTL_H_
#define ST_FX_CTL_H_

#include <stdbool.h>
#include <stdint.h>

/* ---- effects, in PHYSICAL BUTTON order ------------------------------- */
#define ST_FX_FILTER 0u   /* T1 */
#define ST_FX_ECHO   1u   /* T2 */
#define ST_FX_DIRT   2u   /* T3 */
#define ST_FX_STUTTER 3u  /* T4 */
#define ST_FX_COUNT  4u

#define ST_FX_BIT(e) ((uint8_t)(1u << (e)))

/*
 * DSP ORDER: Stutter -> Filter -> Distortion -> Delay/Echo.
 * Entry i is the button-order index of the i-th effect in the signal chain.
 * The Stutter repeats a captured fragment of the source, the Filter shapes
 * that, Distortion works on the filtered sound, and the Echo repeats the
 * completed result. (st68's third slot held an amplitude gate, which chops
 * whatever reaches it; a stutter has to capture the source before anything
 * colours the capture, and a filter swept over a held stutter is the point
 * of having both.)
 */
extern const uint8_t st_fx_signal_order[ST_FX_COUNT];

/* ---- scope ------------------------------------------------------------ */
typedef enum {
	ST_FX_SCOPE_STEM = 0,
	ST_FX_SCOPE_GLOBAL,
} st_fx_scope_t;

#define ST_FX_STEM_COUNT 4u   /* Vocal, Drums, Bass, Instrument */

/* ---- timing, from the resolved contract ------------------------------- */
/* Both Volume buttons must go down within this of each other. Resolved to 120
 * (docs/firmware-contract-v1.json timing.fxOverlaySecondPressMs) rather than
 * the running arbiter's 400: this window is dead latency on EVERY ordinary
 * volume press, because a single press must be withheld until the chord can be
 * ruled out. */
#define ST_FX_CHORD_ARRIVAL_MS 120u
/* Both released inside this (from the later down) toggles the overlay. */
#define ST_FX_CHORD_RELEASE_MS 600u
/* At or past this the chord is the stock pairing gesture, never an FX toggle. */
#define ST_FX_CHORD_PAIRING_MS 2000u

/* ---- the one parameter each effect has (st69) -------------------------- */
/*
 * 21 positions, 0..20: the committed contract's macro in its own step of
 * 0.05 (fx-contract-extraction.md section 6), so no position is a rounding
 * of another. What each position MEANS is st_fx.h's business; this header
 * only stores it and decides which gesture moves it.
 *
 * THE GESTURE: with the overlay open, HOLD an effect's Track button and press
 * a Volume button. A tap is one step; a press held past
 * ST_FX_PARAM_HOLD_MS repeats every ST_FX_PARAM_REPEAT_MS -- the contract's
 * own 450 and 120. Every effect whose button is held moves together.
 *
 * It takes nothing away from an existing gesture. Volume with no effect held
 * is still master volume; FUNCTION + Volume is still the target walk (or the
 * loop's resize while a loop is running); PLAY + Volume is still the loop's.
 * The only combination that changed meaning is "an effect button held, a
 * Volume button pressed, FUNCTION up", which used to step master volume while
 * a finger was on an effect.
 */
#define ST_FX_MACRO_MAX 20u
#define ST_FX_PARAM_HOLD_MS   450u
#define ST_FX_PARAM_REPEAT_MS 120u
/* Defaults, button order: Filter 0.50, Echo 0.50, Distortion 0.35 (the
 * committed fx12.ts defaults) and Stutter 0.35, which is the 1/16-note
 * position of its own table. */
#define ST_FX_MACRO_DEFAULT_FILTER  10u
#define ST_FX_MACRO_DEFAULT_ECHO    10u
#define ST_FX_MACRO_DEFAULT_DIRT     7u
#define ST_FX_MACRO_DEFAULT_STUTTER     7u

/* ---- input ------------------------------------------------------------ */
typedef struct {
	bool     vol_minus_down;
	bool     vol_plus_down;
	bool     function_down;
	uint8_t  track_down;    /* bit k set = Track (k+1) physically down */
	/* st69. PLAY IS DOWN ON THE TRACK RAIL. PLAY and Track 1..4 share one
	 * resistor ladder and PLAY sits at the top of it, so while PLAY is held
	 * the four Track buttons cannot be read at all: track_down is 0 whether
	 * or not a finger is still on an effect. The overlay must not read that
	 * as a release -- see bank_service(). */
	bool     track_hidden;
	/* st69. A LOOP MODIFIER IS HELD (st_ctl's vol_owned: a loop is running
	 * and PLAY or FUNCTION is down). Volume presses are the loop's resize
	 * for as long as this is true, and the overlay stands aside. */
	bool     loop_owns_volume;
	/* st70. THE DISPATCHER'S VERDICT ON A FUNCTION + TRACK TAP: bit k set on
	 * the one pass a single FUNCTION-held tap of Track (k+1) resolved (no
	 * second tap came), else 0. This is the latch gesture. The overlay no
	 * longer decides it from the button edge, because the same press may be
	 * the first half of FUNCTION + double-tap, which is reverse -- and only
	 * one detector can know which (st_ctl.h, fn_tap). */
	uint8_t  fn_tap_mask;
	/* st72. THE DISPATCHER'S VERDICT ON A FUNCTION + TRACK HOLD: bit k set
	 * on the one pass a FUNCTION-held press of Track (k+1) reached
	 * ST_CTL_FN_HOLD_MS, still down (st74; st_ctl.h, fn_hold). That stem
	 * becomes the FX target -- or, if it already is, the target goes back
	 * to the master. The route to target selection that is still there
	 * while a loop owns FUNCTION + Volume.
	 *
	 * It replaces st70's FUNCTION + rocker walk: FUNCTION + rocker is the
	 * hand on the tape now (st_scratch.h), and the overlay no longer reads
	 * the rocker at all. */
	uint8_t  fn_hold_mask;
	uint32_t now_ms;
} st_fx_in_t;

/* ---- output ----------------------------------------------------------- */
typedef struct {
	bool          fx_open;
	st_fx_scope_t scope;
	uint8_t       target_stem;      /* 0..3; meaningless in GLOBAL scope */

	uint8_t       momentary_mask;   /* button order */
	uint8_t       latch_mask;       /* button order */
	uint8_t       active_mask;      /* momentary | latch */

	/* One-shot edges, true for exactly one service pass. */
	bool          opened;
	bool          closed;
	bool          target_changed;
	/* st73/st74: THE TARGET WAS STATED ON THIS PASS -- the lights
	 * acknowledge it (st_led_mvp.h). One pass. Raised
	 *   - when FX mode opens (st74): the target it opened on;
	 *   - when a FUNCTION + Track HOLD commits, which is at its threshold
	 *     with the button still down (st74; st73 raised it on the release);
	 *   - when a FUNCTION + Volume press walks the target (st74).
	 * Never by a latch tap or a reverse. What is acknowledged is `scope`
	 * and `target_stem` as this same pass publishes them: the master
	 * (GLOBAL) or one stem. */
	bool          target_ack;
	/* st75: FX MODE WAS CLOSED ON THIS PASS -- the lights answer that the
	 * way they answer its opening, on all eight LEDs, whatever the target
	 * was (st_led_mvp.h). One pass. It is not a target statement, and
	 * target_ack is not raised with it: nothing about the target, the
	 * latches or the scope changes when the overlay shuts. */
	bool          exit_ack;

	/* CONSUMPTION. When true, the named input has been claimed by the
	 * overlay and no normal-mode handler may act on it this pass. */
	bool          vol_minus_consumed;
	bool          vol_plus_consumed;
	bool          function_consumed;
	uint8_t       track_consumed;   /* bit k = Track (k+1) claimed: it must
					 * not solo. (It is still visible to the
					 * dispatcher's FUNCTION gestures.) */
	/* Ordinary volume actions the overlay has decided NOT to claim. Each is
	 * true for exactly one pass, on the frame the chord window ruled the
	 * chord out. main.c dispatches the normal volume step on these. */
	bool          vol_minus_fire;
	bool          vol_plus_fire;

	/* st69. EACH EFFECT'S ONE PARAMETER, 0..ST_FX_MACRO_MAX, button order.
	 * Always valid, whether or not the overlay is open. */
	uint8_t       macro[ST_FX_COUNT];
	/* bit e = effect e's parameter moved THIS pass (one-shot). */
	uint8_t       macro_stepped;
	/* A Volume press is adjusting a parameter: it is not master volume, not
	 * a loop resize and not a target walk, for as long as it stays down. */
	bool          param_owned;

	/* Diagnostics only -- never an LED, never an action. */
	bool          pairing;
	bool          ambiguous;
} st_fx_out_t;

/* ---- state ------------------------------------------------------------ */
typedef enum {
	ST_FX_CHORD_IDLE = 0,
	ST_FX_CHORD_ONE_DOWN,     /* one Volume down, arrival window running */
	ST_FX_CHORD_SINGLE,       /* window expired with one down: it is a single */
	ST_FX_CHORD_ARMED,        /* both down inside the window */
	ST_FX_CHORD_WAIT_RELEASE, /* resolved; both must lift before another */
} st_fx_chord_state_t;

typedef struct {
	/* overlay */
	bool          open;
	st_fx_scope_t scope;
	uint8_t       target_stem;
	uint8_t       momentary;
	uint8_t       latch;

	/* chord */
	st_fx_chord_state_t chord;
	uint32_t      first_down_ms;
	uint32_t      second_down_ms;
	bool          first_was_minus;
	bool          chord_fn;        /* FUNCTION at CHORD BEGIN, latched */

	/* edges */
	bool          prev_minus;
	bool          prev_plus;
	bool          prev_function;
	uint8_t       prev_track;      /* the EFFECTIVE mask: held through PLAY */
	uint8_t       fn_press;        /* presses that began under FUNCTION: not
					* momentary effects (st70) */

	/* st69: parameters */
	uint8_t       macro[ST_FX_COUNT];
	bool          param_hold;      /* this Volume press is a parameter's */
	int8_t        param_dir;       /* +1 / -1 while it repeats */
	uint32_t      param_down_ms;   /* when the press began */
	uint32_t      param_last_ms;   /* when it last stepped */
} st_fx_ctl_t;

void st_fx_ctl_reset(st_fx_ctl_t *s);

/*
 * One control pass. `out` is fully written every call -- no field carries a
 * value from a previous pass.
 */
void st_fx_ctl_service(st_fx_ctl_t *s, const st_fx_in_t *in, st_fx_out_t *out);

#endif /* ST_FX_CTL_H_ */
