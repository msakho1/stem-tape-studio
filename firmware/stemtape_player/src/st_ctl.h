/*
 * st_ctl.h — THE Stem Tape control dispatcher.
 *
 * PURE: no Zephyr, no ADC, no clock, no allocation. main.c samples the rails
 * once per control pass, hands the raw values here, and acts on what comes
 * back. This module owns the whole arbitration:
 *
 *   one ladder sample
 *     -> st_ladder: one stable physical classification
 *       -> a Track mask, or a PLAY event
 *         -> the PLAY/FUNCTION/VOLUME gesture state machine
 *           -> st_loop: transport, window, latch
 *             -> ONE published output the mixer and the LEDs both consume
 *
 * ======================================================================
 * WHY THIS FILE EXISTS
 * ======================================================================
 * st15 had no such path. The same raw ladder value was interpreted twice --
 * by the inherited decode_tracks() and by a separate chord decoder -- and
 * PLAY had two owners with two thresholds: the inherited Tape Looper's
 * 400 ms hold-to-restart and the loop's own 450 ms. On real hardware the
 * loop did eventually run, so the collision was not fatal; what it produced
 * was a restart firing first, the transport dropping while it re-seeked and
 * re-primed the read-ahead ring, and the loop unable to enter until playback
 * came back. That is the three-to-four seconds the player felt.
 *
 * FUNCTION was worse than delayed -- it was unreachable. main.c's FUNCTION
 * branch ends every path in `continue`, and the loop was ticked below it, so
 * `function_down` was a structural constant false and no latch could ever
 * happen. That is why this module is called from ABOVE that branch, and why
 * it reports back which presses it consumed.
 *
 * WHENEVER A STEM TAPE SONG IS SELECTED this module is the sole owner of the
 * Track buttons and of PLAY, including the ordinary play/stop tap. With no
 * stem song it publishes nothing and the inherited engine is untouched --
 * that behaviour is a different instrument's and is not ours to redefine.
 *
 * ======================================================================
 * TIMING
 * ======================================================================
 * main.c's control loop runs on an ~8 ms cadence. Response budgets:
 *
 *   Track / chord     3 settled reads       ~24 ms
 *   Track release     2 confirmed idle reads ~16 ms
 *   PLAY tap          3 settled reads        ~24 ms after release
 *   Loop entry        ST_LOOP_HOLD_MS + settle, ~474 ms worst case
 *
 * The loop-entry figure is the threshold plus the PLAY debounce; nothing
 * else is added, and there is no second owner to lose a race to.
 */

#ifndef ST_CTL_H_
#define ST_CTL_H_

#include <stdbool.h>
#include <stdint.h>

#include "st_ladder.h"
#include "st_loop.h"

/* How many consecutive agreeing reads commit a VOLUME button. The same
 * discipline the ladder uses, for the same reason. */
#define ST_CTL_VOL_SETTLE 3u

/*
 * THE REVERSE GESTURE: FUNCTION + double-tap a TRACK button, and the SAME
 * gesture again to leave. docs/stem-tape-per-track-reverse-spec.md is the
 * contract; this is the window the two taps must fall inside.
 *
 * 450 ms, the SAME window the inherited engine already uses for its own
 * double-tap ("tap to match, double-tap to come home" -- main.c's rocker
 * gesture, and its own comment names the figure). Reusing it is the point:
 * a player who has learned one double-tap rhythm on this instrument should
 * not have to learn a second one, and a second constant is a second thing
 * that can drift.
 */
#define ST_CTL_REVERSE_DBLTAP_MS 450u

/*
 * st72: IN FX MODE, a FUNCTION-held Track press that lasts this long is a
 * HOLD, not a tap: it names that stem as the FX target (fn_hold) and is
 * neither a latch nor half of a reverse. Longer than the double-tap window
 * on purpose, so no press can be both -- two taps that make a reverse are
 * each over inside 450 ms of the other, and this is not over for 600.
 *
 * st74: the hold is reported WHEN THE PRESS REACHES THIS AGE, with the
 * button still down, and once per hold; its release is then nothing.
 */
#define ST_CTL_FN_HOLD_MS 600u

/* Why a PLAY hold did not produce a loop. Reported so the firmware can say
 * so over CDC instead of silently doing nothing. */
typedef enum {
	ST_CTL_REFUSE_NONE = 0,
	ST_CTL_REFUSE_NO_TEMPO,   /* frames_per_beat == 0 for this song */
	ST_CTL_REFUSE_NO_ROOM,    /* the capture point is at/past the song end */
} st_ctl_refuse_t;

typedef struct {
	/* ONE ladder sample per pass. -1 means the ADC read failed; that is a
	 * HOLD, never a release. */
	int      ladder_raw;

	/* TRACK BITS ANOTHER OWNER HAS ALREADY CLAIMED, bits 0..3, subtracted
	 * from the published mask AFTER this rail is decoded.
	 *
	 * The FX overlay claims Track buttons while it is open -- they are
	 * effects there, not solos. main.c used to express that by zeroing
	 * ladder_raw, which cannot work: PLAY SHARES THIS RAIL. Erasing the
	 * reading erased PLAY too, so holding any effect made the loop gesture
	 * invisible and looping inside FX mode was impossible.
	 *
	 * Passing the claim as a MASK keeps the two separable: the claimed
	 * Track bits are dropped, PLAY is decoded from the same untouched
	 * reading as always, and the loop works with an effect held. */
	uint8_t  track_consumed_mask;

	/* st70. A FUNCTION + single Track tap resolves (see fn_tap below) the
	 * moment FUNCTION is released, instead of waiting out the double-tap
	 * window. Set while the FX overlay is open, where that tap is a latch
	 * and a player lifting FUNCTION means "now". Clear, a first tap stays
	 * pending across a FUNCTION release exactly as it always has. */
	bool     fn_tap_resolves_on_release;

	/* VOLUME, decoded to a direction from st_vol_decode() (see
	 * src/st_vol_ladder.h): -1 = Volume -, 0 = none, +1 = Volume +.
	 * The two-button chord is VOL_BOTH and maps to 0 here -- it belongs
	 * to the FX overlay and must never move a loop division. Debounced
	 * HERE. */
	int8_t   vol_dir;
	/* A Volume TAP the FX overlay withheld through its chord window while the
	 * loop owned Volume (st_vol_route.h): -1 / +1, one pass, else 0. Treated
	 * as a press edge, so a quick tap resizes the loop as a held press does. */
	int8_t   vol_tap_dir;

	/* The FUNCTION GPIO, live. A separate pin, so holding it does not move
	 * the ladder voltage. */
	bool     function_down;

	bool     stem_song;        /* a Stem Tape song is selected */
	bool     playing;          /* transport actually running */

	/* THE AUDIO THREAD'S OWN published playhead, not a control-thread
	 * estimate. This is the frame the player is hearing right now, and it
	 * is what a PLAY-down edge captures. */
	uint32_t song_frame;
	uint32_t song_frames;
	uint32_t frames_per_beat;

	uint32_t now_ms;
} st_ctl_in_t;

typedef struct {
	/* ---- what the mixer and the LEDs BOTH consume -------------------- */
	uint8_t  track_mask;       /* bits 0..3; 0 == nothing held */

	/* ---- transport ---------------------------------------------------- */
	bool     play_tap;         /* a completed short press: toggle play/stop */

	/* ---- loop, as one-shot actions ------------------------------------ */
	bool     loop_arm;         /* candidate captured: pin both sectors NOW */
	bool     loop_enter;       /* SEEK to loop_start, then start wrapping   */
	bool     loop_resize;
	bool     loop_latch;
	bool     loop_exit;        /* stop wrapping, SEEK to loop_resume        */

	/* ---- loop, as levels ---------------------------------------------- */
	bool     loop_active;
	bool     loop_latched;
	uint32_t loop_start;       /* inclusive */
	uint32_t loop_end;         /* EXCLUSIVE -- half-open, everywhere */
	uint32_t loop_resume;      /* first normal frame after an exit */

	/* ---- what main.c must have resident before the loop runs ---------- */
	bool     pin_valid;
	uint32_t pin_entry_frame;  /* the seek-back target: loop/candidate start */
	uint32_t pin_exit_frame;   /* end_frame: where every exit seek lands     */

	/* ---- per-track reverse, as a one-shot action ----------------------
	 * FUNCTION + double-tap track `reverse_track` was completed on this
	 * pass. It is a TOGGLE, not a direction: the same gesture on the same
	 * track turns reverse off again, and the audio thread owns which
	 * tracks are currently reversed. Nothing here says which way a head is
	 * going, because nothing here knows -- and a second copy of that fact
	 * is exactly how a UI and an engine come to disagree. */
	bool     reverse_toggle;
	uint8_t  reverse_track;    /* 0..3, meaningful only when reverse_toggle */

	/* ---- st70: FUNCTION + ONE Track tap, as a one-shot ----------------
	 * The same detector that recognises the double tap reports the case
	 * where the second tap never came: a FUNCTION-held tap of track
	 * `fn_tap_track` whose double-tap window ran out (or, with
	 * fn_tap_resolves_on_release, whose FUNCTION was let go).
	 *
	 * ONE DETECTOR, TWO OUTCOMES, never both. FUNCTION + Track is the FX
	 * overlay's latch and FUNCTION + double-tap Track is reverse; before
	 * st70 each was decided by its own code looking at its own copy of the
	 * rail, and the overlay hid its buttons from this one. Deciding both
	 * here is what makes "a double tap reverses, a single tap latches"
	 * true by construction rather than by two timers agreeing. */
	bool     fn_tap;
	uint8_t  fn_tap_track;     /* 0..3, meaningful only when fn_tap */

	/* ---- st72: FUNCTION + ONE Track HELD, as a one-shot ---------------
	 * Reported on the pass a FUNCTION-held press of track `fn_hold_track`
	 * becomes ST_CTL_FN_HOLD_MS old -- THE BUTTON IS STILL DOWN (st74;
	 * st72/st73 reported it on the release) -- once per hold, and only in
	 * FX mode (fn_tap_resolves_on_release). The same detector again, and a
	 * third outcome the other two exclude: such a press is not a tap, so
	 * it is never a latch and never half of a reverse. The FX overlay
	 * makes that stem its target.
	 *
	 * WHY IT EXISTS. The target used to be walked with FUNCTION + rocker
	 * (st70) -- the one route that still worked while a loop owned
	 * FUNCTION + Volume. FUNCTION + rocker is now the hand on the tape
	 * (st_scratch.h), in FX mode exactly as outside it, and the target
	 * needed a route that a loop does not own and that takes nothing away
	 * from the rocker, from Volume or from a tap. */
	bool     fn_hold;
	uint8_t  fn_hold_track;    /* 0..3, meaningful only when fn_hold */

	/* ---- what main.c must NOT also act on ----------------------------- */
	bool     function_consumed;/* this FUNCTION press belongs to the loop */
	bool     vol_consumed;     /* this VOLUME press belongs to the loop   */
	bool     vol_owned;        /* the loop owns Volume right now: a loop is
				    * running and its modifier is held        */

	/* ---- diagnosis, never a silent no-op ------------------------------ */
	st_ctl_refuse_t refused;   /* set once, on the pass the hold expired */
} st_ctl_out_t;

typedef struct {
	st_ladder_t ladder;
	st_loop_t   loop;

	bool     play_prev;
	uint32_t play_down_ms;
	bool     play_hold_spent;  /* this press already crossed the threshold */
	/*
	 * THIS PLAY PRESS IS PART OF A FUNCTION CHORD, latched for the whole
	 * of the press and cleared only on its release.
	 *
	 * A PLAY press qualified by FUNCTION belongs to one of the chorded
	 * gestures -- slow playback, snap home, the loop-length mode toggle,
	 * brightness, the loop latch -- and to NONE of them does "and also
	 * toggle the transport" belong. Without this latch the release still
	 * produced an ordinary play_tap, so every chord paused the song and
	 * the player had to press PLAY again to hear the result.
	 *
	 * Latched rather than sampled at the release edge, because the two are
	 * different questions. FUNCTION is very often let go BEFORE PLAY (it
	 * is the more awkward finger), and a release-time test would then see
	 * function_down false and fire the tap anyway -- the bug would survive
	 * for exactly the players who release in that order.
	 */
	bool     play_fn_chord;

	int8_t   vol_cand;
	uint8_t  vol_cand_n;
	int8_t   vol_settled;

	bool     fn_consumed;      /* latched for the rest of this FN press */

	/*
	 * THE REVERSE DOUBLE-TAP, in four fields.
	 *
	 * `trk_prev` is last pass's published mask, so a press is a rising bit
	 * and a release a falling one. `rev_tap_trk` is which track the first
	 * qualifying tap was on and `rev_tap_ms` when it completed;
	 * `rev_fn_held` records that FUNCTION was down for the WHOLE of the
	 * press rather than merely at one edge of it.
	 *
	 * That last one is the reason this is not a two-line edge test.
	 * FUNCTION is a separate GPIO and the more awkward finger, so it is
	 * routinely pressed slightly late and released slightly early. Sampling
	 * it at the down edge alone would make a bare tap into a modified one
	 * whenever the player was still reaching for FUNCTION; sampling at the
	 * up edge alone would lose the gesture whenever they let go first. The
	 * press must be modified END TO END, which is a latch, and it is the
	 * same argument play_fn_chord above already makes for PLAY.
	 */
	uint8_t  trk_prev;
	int8_t   rev_tap_trk;      /* -1 = no first tap pending */
	uint32_t rev_tap_ms;
	bool     rev_fn_held;
	uint32_t fn_trk_down_ms;   /* st72: when the Track press now down began */
	bool     fn_hold_done;     /* st74: this hold has been reported; cleared
				    * only when every Track button is up */
	bool     fn_hold_was;      /* ...as it stood entering this pass, for the
				    * release that clears it */
	uint8_t  fn_trk;           /* st70: Track bits pressed under FUNCTION -- never a solo */

	bool     seeded;
} st_ctl_t;

/*
 * Cold boot. Resets the ladder, the loop (which is where the one-bar default
 * lives) and every gesture edge. Call once at startup and never again -- a
 * mid-session reset would silently discard the player's chosen division.
 */
void st_ctl_reset(st_ctl_t *c);

/*
 * ONE control pass. Total and deterministic: same state plus same inputs
 * gives the same output, with no hidden time source -- `now_ms` is the only
 * clock and it is supplied.
 *
 * `out` is fully written on every call; the caller never needs to clear it.
 * With `stem_song` false everything is published as inactive and the caller
 * must fall through to the inherited engine.
 */
void st_ctl_service(st_ctl_t *c, const st_ctl_in_t *in, st_ctl_out_t *out);

#endif /* ST_CTL_H_ */
