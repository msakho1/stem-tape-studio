/*
 * st_ctl_pass.h — ONE CONTROL PASS, from the two rail readings to the
 * decisions (st70).
 *
 * PURE: no Zephyr, no clock of its own, no ADC. main.c's control loop and the
 * host composition gates include this same file.
 *
 * ======================================================================
 * WHY THIS IS A FILE
 * ======================================================================
 * Until st70 these forty lines lived in main.c's control loop, and every gate
 * that wanted to test how the FX overlay, the loop, reverse and Volume
 * compose had to TRANSCRIBE them: the order of the calls, which output of one
 * module feeds which input of the next. A transcription can be right about
 * every module and still wrong about the firmware -- and it was the
 * transcriptions' own assumptions (a Track the overlay claims is hidden from
 * the dispatcher, full stop) that kept reverse unreachable in FX mode with
 * every gate green.
 *
 * So the routing is here, and the gates run it. What they still model is
 * only what is physically outside the program: the two ADC readings, the
 * FUNCTION pin, and time.
 *
 * ======================================================================
 * THE ORDER, AND WHO FEEDS WHOM
 * ======================================================================
 *   1. st_vol_route_overlay_in   debounce the Volume/rocker rail; note a
 *                                loop's claim on Volume
 *   1b. st_scr_ctl_service       (st72) FUNCTION + rocker: a hand on the
 *                                tape
 *   2. st_fx_ctl_service         the overlay: chord, target, parameter,
 *                                momentary, latch
 *   3. st_vol_route_loop_tap     a withheld Volume tap the loop owns
 *   4. consumption               a Volume press the overlay took, and a
 *                                rocker reading the tape took, are gone
 *                                from everyone after it
 *   5. st_ctl_service            the dispatcher: Track mask (solo), PLAY,
 *                                the loop, reverse, the FUNCTION tap
 *
 * Three things cross from one pass to the next, because the overlay runs
 * before the dispatcher: the loop's ownership of Volume (vol_owned), and the
 * dispatcher's verdicts on a FUNCTION + Track tap (fn_tap), which is the
 * overlay's latch, and on a FUNCTION + Track hold (fn_hold, st72), which is
 * its target. All are read from the previous pass's dispatcher output before
 * it is overwritten.
 *
 * What main.c still does itself, after this returns: applies the dispatcher's
 * output (stem_ctl_apply), publishes the overlay's to the audio thread, and
 * -- past its FUNCTION branch -- master volume and the pitch rocker, from the
 * reading this function hands back.
 */

#ifndef ST_CTL_PASS_H_
#define ST_CTL_PASS_H_

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "st_ctl.h"
#include "st_fx_ctl.h"
#include "st_ladder.h"
#include "st_scratch.h"
#include "st_vol_ladder.h"
#include "st_vol_route.h"

/* The state a pass works on. Pointers, because main.c's instances predate
 * this file and other code there reads them by name. */
typedef struct {
	st_ladder_t    *fx_ladder;   /* the overlay's OWN decode of the Track rail */
	st_vol_route_t *vol;
	st_fx_ctl_t    *fx;
	st_fx_out_t    *fxo;
	st_ctl_t       *ctl;
	st_ctl_out_t   *co;
	st_scr_ctl_t   *scr;         /* st72: master scratch's gesture */
	st_scr_out_t   *so;
} st_ctl_pass_t;

/* What is physically true this pass. */
typedef struct {
	int          trk_raw;        /* AIN0: PLAY + Track ladder; -1 = read failed */
	enum vol_btn vraw;           /* AIN1 decoded: Volume / rocker, undebounced */
	bool         function_down;  /* the FUNCTION pin */
	uint32_t     now_ms;
	bool         stem_song;
	bool         playing;
	uint32_t     song_frame;     /* the audio thread's published playhead */
	uint32_t     song_frames;
	uint32_t     frames_per_beat;
} st_ctl_pass_in_t;

/*
 * THE OVERLAY'S LADDER, fed the true reading at the very top of the control
 * loop -- before anything can skip the pass. It cannot share the dispatcher's
 * (see main.c where it is declared: the dispatcher's mask has the overlay's
 * own claims removed, which fed a release/re-press oscillation).
 */
static inline void st_ctl_pass_ladder(const st_ctl_pass_t *p, int trk_raw)
{
	st_ladder_update(p->fx_ladder, trk_raw);
}

/*
 * ONE PASS. Fills *p->fxo and *p->co. Returns the Volume-rail reading that is
 * left for main.c's master-volume and pitch code: the raw one, or VOL_NONE if
 * the overlay took the press.
 */
static inline enum vol_btn st_ctl_pass_route(const st_ctl_pass_t *p,
					      const st_ctl_pass_in_t *in)
{
	enum vol_btn st_vraw = in->vraw;
	/* From the PREVIOUS pass's dispatcher output, before step 5 replaces it. */
	const bool loop_owns = p->co->vol_owned;
	const uint8_t fn_tap = p->co->fn_tap
			       ? (uint8_t)(1u << (p->co->fn_tap_track & 3u)) : 0u;
	/* st72: and its verdict on a FUNCTION + Track HOLD, the FX target. */
	const uint8_t fn_hold = p->co->fn_hold
				? (uint8_t)(1u << (p->co->fn_hold_track & 3u)) : 0u;
	st_fx_in_t fi;
	st_ctl_in_t ci;
	int tap;

	/* 1. The overlay is fed the DEBOUNCED reading every other consumer of
	 *    this rail already used. Fed the raw decode, it read the rail
	 *    sweeping through the Vol- band on a rocker-up or Vol+ edge as a
	 *    quick Vol- tap, and fired a master-volume step down (st68). */
	const enum vol_btn st_vdeb = st_vol_route_overlay_in(p->vol, st_vraw, loop_owns);
	/* A ladder reports ONE state, so a real chord arrives as VOL_BOTH
	 * rather than as two independent downs. */
	const bool chord = (st_vdeb == VOL_BOTH);
	st_scr_in_t si;

	/* 1b. MASTER SCRATCH (st72). It is shown the same two readings of the
	 *     rail everyone else gets and the FUNCTION pin; it samples nothing
	 *     of its own. What it takes -- a rocker reading under FUNCTION --
	 *     is withheld, at step 4, from main.c's pitch control and the
	 *     Looper's chop surface. (The overlay does not read the rocker.) */
	memset(&si, 0, sizeof(si));
	si.function_down = in->function_down;
	si.stem_song     = in->stem_song;
	si.playing       = in->playing;
	si.vraw          = st_vraw;
	si.vdeb          = st_vdeb;
	si.now_ms        = in->now_ms;
	st_scr_ctl_service(p->scr, &si, p->so);

	memset(&fi, 0, sizeof(fi));
	fi.vol_minus_down   = chord || (st_vdeb == VOL_DOWN);
	fi.vol_plus_down    = chord || (st_vdeb == VOL_UP);
	fi.function_down    = in->function_down;
	fi.track_down       = st_ladder_mask(p->fx_ladder);
	/* PLAY sits at the top of the Track ladder. With PLAY alone or PLAY +
	 * one Track the ladder still reads the Tracks (st71, st_ladder.h);
	 * with more under it, it cannot -- and the overlay is then told its
	 * mask is unknowable, not left to read a release. */
	fi.track_hidden     = !st_ladder_mask_known(p->fx_ladder);
	fi.loop_owns_volume = loop_owns;
	fi.fn_tap_mask      = fn_tap;
	fi.fn_hold_mask     = fn_hold;
	fi.now_ms           = in->now_ms;

	/* 2. */
	st_fx_ctl_service(p->fx, &fi, p->fxo);

	/* 3. A press the overlay withheld while the loop owns Volume is the
	 *    loop's resize, not master volume -- delivered when the overlay
	 *    fires, whether the button is already up (a tap) or still down. */
	tap = st_vol_route_loop_tap(p->vol, p->fxo->vol_minus_fire, p->fxo->vol_plus_fire,
				    loop_owns);

	/* 4. A press the overlay claimed is nobody else's: not master volume,
	 *    not a loop division, not a pitch step. */
	if (p->fxo->vol_minus_consumed || p->fxo->vol_plus_consumed) {
		st_vraw = VOL_NONE;
	}
	/* st72: and a rocker reading the tape took is nobody else's either.
	 * Only a ROCKER reading: the Volume buttons share this rail, and
	 * FUNCTION + Volume is still the loop's resize and the target walk. */
	if (p->so->rocker_consumed &&
	    (st_vraw == VOL_TEMPO_UP || st_vraw == VOL_TEMPO_DOWN)) {
		st_vraw = VOL_NONE;
	}

	/* 5. */
	memset(&ci, 0, sizeof(ci));
	ci.ladder_raw          = in->trk_raw;
	/* The claim is a MASK, not a zeroed rail: PLAY shares the rail. It
	 * stops a claimed Track from soloing; it does not hide the button from
	 * the dispatcher's FUNCTION gestures (reverse, and the latch tap). */
	ci.track_consumed_mask = p->fxo->track_consumed;
	/* In FX mode a FUNCTION + Track tap is a latch, and lifting FUNCTION
	 * means "now". */
	ci.fn_tap_resolves_on_release = p->fxo->fx_open;
	/* Only the master-volume pair maps to a loop division. The rocker is a
	 * different control and must never resize a loop. */
	ci.vol_dir         = (int8_t)st_vol_route_loop_dir(p->vol, st_vraw);
	ci.vol_tap_dir     = (int8_t)tap;
	ci.function_down   = in->function_down;
	ci.stem_song       = in->stem_song;
	ci.playing         = in->playing;
	ci.song_frame      = in->song_frame;
	ci.song_frames     = in->song_frames;
	ci.frames_per_beat = in->frames_per_beat;
	ci.now_ms          = in->now_ms;
	st_ctl_service(p->ctl, &ci, p->co);

	return st_vraw;
}

#endif /* ST_CTL_PASS_H_ */
