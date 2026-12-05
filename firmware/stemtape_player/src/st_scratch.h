/*
 * st_scratch.h -- MASTER SCRATCH: a hand on the record (st72; st73; st74).
 *
 * PURE: no Zephyr, no ADC, no clock of its own, no allocation. main.c and the
 * host gates include this same file.
 *
 * ======================================================================
 * WHAT IT IS
 * ======================================================================
 * FUNCTION is a hand resting on the tape. While it is down, the rocker moves
 * the tape: one way, the other way, or -- rocker at rest -- not at all. The
 * four stems are one tape, so what moves is the ONE position the shared
 * transport already owns (st_transport.h). Nothing is synthesised, nothing
 * is layered over playback, and no second stream exists: the sound of a
 * scratch is the sound of the song's own PCM being read at a signed speed.
 *
 * This file is two small state machines and nothing else:
 *
 *   st_scr_ctl_*     CONTROL THREAD. Turns FUNCTION + rocker into a command:
 *                    engaged, a direction (-1, 0, +1), and "scrub".
 *   st_scr_xport_*   AUDIO THREAD. Turns the command into ONE signed velocity
 *                    per audio block, slewed so that it never jumps.
 *
 * What the velocity DOES -- moving the group backwards, turning it round
 * without losing its place, wrapping a loop both ways, asking storage for the
 * right batch -- is st_transport.h's, because it is transport, and the
 * transport's gates run it.
 *
 * ======================================================================
 * WHAT st55 DID, AND WHY THIS IS NOT IT
 * ======================================================================
 * docs/postmortems/2026-09-scratch-series.md is the record. The causes, and
 * what stands in their place here:
 *
 *   2.1  the gesture asserted function_consumed continuously and the
 *        shutdown timer lived in the branch that flag gates.
 *            -> the power hold is power_hold_service(), above every
 *               dispatcher, and takes no output of this file. A stationary
 *               hand for ST_PWR_OFF_MS powers the device off, by design.
 *   2.2  arming fell through to volume, pitch and the Looper's decode.
 *            -> under FUNCTION, on a stem song, a rocker reading is
 *               withheld from every other consumer (rocker_consumed), from
 *               its first raw sample, session or not.
 *   2.3  all four faders were polled every pass while FUNCTION was held.
 *        2.7(a): two counts of fader jitter armed a stem scratch.
 *            -> no fader is read by this feature. It samples NOTHING: its
 *               inputs are the FUNCTION pin and the pass's one decode of
 *               the Volume/rocker rail, both of which already existed.
 *   2.5  forward and reverse read-ahead aliased on the ring.
 *            -> whole-batch requests in the direction of travel
 *               (st_xport_want()).
 *   2.6  master scratch reversed four heads and gave each the same rate.
 *   2.7(b)  a starved head stood still while the other three moved on.
 *            -> one signed velocity, one position, one advance or retreat
 *               applied to every ordinary stem whether it is resident or
 *               not (st_xport_commit()).
 *   2.9  a parking boundary (START_OF_SONG) restarted the song.
 *            -> a clamping boundary (st_stream_retreat_position()).
 *   2.10 an 80 ms ramp.
 *            -> (st72's slew): full speed to standstill in two blocks.
 *
 * ======================================================================
 * THE ROCKER IS A SWITCH
 * ======================================================================
 * It has three states -- up, down, at rest -- on a resistor ladder
 * (st_vol_ladder.h). There is no pressure and no travel to read, so there is
 * no analogue hand speed and none is invented: the gesture is a DIRECTION,
 * a DURATION and a RHYTHM.
 *
 * ======================================================================
 * st74: WHAT st72 AND st73 GOT WRONG ON HARDWARE
 * ======================================================================
 *   st72  forward under the hand was the song's own speed: inaudible.
 *   st73  every press THREW the tape to 2x and let it run down to a 0.75x
 *         drag. Both directions moved, and it was scored 2/10: "a horn, a
 *         turbo engine". It could not have been anything else. A speed that
 *         falls by a factor of 2.7 over a sixth of a second IS a pitch glide
 *         of an octave and a half, played by the firmware on every press
 *         whatever the hand then did -- and pressing forward on a playing
 *         song first sped it up and then SLOWED IT BELOW ITS OWN SPEED,
 *         which is the "slows down before it scrubs" that was reported.
 *
 * The lesson is the one the request states: the firmware may not play a
 * contour. On a record the pitch moves because the HAND's speed moves, and
 * here the hand has exactly two things to say -- which way, and for how
 * long. So:
 *
 *   A DIRECTION HELD IS THE RECORD MOVING THAT WAY AT ONE STEADY SPEED.
 *   The only changes of speed are the ones the hand makes: the start, the
 *   stop, the turn. Each takes one audio block per stroke speed and the
 *   velocity passes through zero, so the record is never anywhere it did
 *   not travel to.
 *
 * Equal presses are equal distances, forward and back: the same piece of
 * audio is traversed and retraced, which is what a baby scratch is. The
 * articulation -- how long each stroke, how sharp the rhythm, how unequal
 * the pair -- is entirely the player's.
 *
 * The speeds are ABSOLUTE -- fractions of the record's nominal speed, not
 * of the song's pitch -- because a hand does not move a record faster for
 * the pitch fader being up. Pitch is what the transport returns to on
 * release, untouched.
 */

#ifndef STEMTAPE_PLAYER_SCRATCH_H_
#define STEMTAPE_PLAYER_SCRATCH_H_

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "st_resample.h"
#include "st_vol_ladder.h"

/* ====================================================================== */
/* ---- THE GESTURE (control thread) ------------------------------------ */
/* ====================================================================== */

/*
 * TUNING CONSTANT. One direction held this long, unbroken, becomes SCRUB. A
 * change of direction or the rocker coming to rest starts the count again,
 * so alternating -- scratching -- can never turn into a scrub however long
 * it goes on.
 *
 * 750 ms (st72: 4000, which hardware testing found far too long). It has to
 * be longer than the longest press that is still a scratch stroke -- by
 * 750 ms a stroke has long since run down to its drag speed
 * (ST_SCR_DECAY_SHIFT) -- and short enough that holding the rocker to travel
 * feels like one continuous gesture.
 */
#define ST_SCR_SCRUB_HOLD_MS 750u

/*
 * TUNING CONSTANT (st74). How many consecutive control passes must read the
 * same rocker direction before the gesture takes it: 2, where every other
 * consumer of this rail waits 3 (ST_VOL_ROUTE_SETTLE).
 *
 * WHY THE GESTURE MAY BE QUICKER THAN THE RAIL'S OWN DEBOUNCE. A pass is
 * 8 ms. st73 answered a rocker edge 16..24 ms after it happened, and a baby
 * scratch stroke is 60..150 ms: a quarter of a short stroke was gone before
 * the record moved, and the same again before it stopped. What the third
 * pass buys the pitch control and the Volume buttons is protection from a
 * reading that would CHANGE SOMETHING THAT STAYS CHANGED -- a pitch step, a
 * volume step, a loop division. Under FUNCTION the rocker is the record's
 * alone (rocker_owned), and a misread costs one pass of movement that the
 * next pass takes back.
 *
 * WHY NOT ONE. The rocker-up plateau sits ABOVE the rocker-down and Volume-
 * bands, so one sample caught while the rail sweeps up or down decodes as
 * the other direction (st73, case_forward). One sample; the sweep is far
 * shorter than a pass. Two agreeing passes cannot be a sweep. A single pass
 * would begin every forward press with a backward stroke.
 *
 * No ADC conversion is added and no cadence changes: these are the same raw
 * readings the pass already takes.
 */
#define ST_SCR_SETTLE 2u

typedef struct {
	bool     prev_fn;
	/* The rocker has been seen at rest since FUNCTION went down. Only then
	 * can a rocker press start a session: a rocker that was ALREADY down
	 * when FUNCTION arrived was a pitch click, and stays one. */
	bool     fresh;
	bool     session;     /* this FUNCTION press is a hand on the tape */
	/* FUNCTION came up with the rocker still down. The rest of that press
	 * is still the tape's: it must not become a pitch click, nor an edge
	 * the FX overlay reads as a fresh press. */
	bool     tail;
	bool     noted;       /* this FUNCTION press's conflict is counted */
	int8_t   dir;         /* the debounced rocker, as a direction */
	int8_t   last_dir;    /* the session's last non-zero direction */
	int8_t   hold_dir;    /* the direction the scrub count is running for */
	bool     scrub;
	uint32_t hold_ms0;
	/* st74: the gesture's own two-pass settle of the rail (below). */
	int8_t   cand;        /* the raw direction being counted */
	uint8_t  cand_n;      /* consecutive passes it has been read */
	int8_t   sdir;        /* the settled direction */
	/* st73. A press of a direction is a STROKE; each gets the next number,
	 * so the audio thread can tell two presses of the same direction apart
	 * even if it never sampled the rest between them. */
	uint8_t  stroke_seq;
	int8_t   prev_raw;    /* last pass's RAW rocker direction (diagnostic edges) */
} st_scr_ctl_t;

/* What is physically true this pass. Nothing here is sampled for scratch:
 * these are readings the control pass already has. */
typedef struct {
	bool         function_down;   /* the FUNCTION pin */
	bool         stem_song;
	bool         playing;
	enum vol_btn vraw;            /* the pass's ONE decode of the rail */
	enum vol_btn vdeb;            /* the debounced reading every consumer uses */
	uint32_t     now_ms;
} st_scr_in_t;

typedef struct {
	bool   session;            /* publish: a hand is on the tape */
	int8_t dir;                /* -1 backward, 0 at rest, +1 forward */
	bool   scrub;
	/* MUSICAL consumption only. These gate the pitch rocker, the Looper's
	 * chop surface and main.c's FUNCTION-tap gestures. Neither is an input
	 * to the power hold, and neither may ever become one. */
	bool   rocker_consumed;    /* this pass's rocker reading is nobody else's */
	bool   rocker_owned;       /* the rocker is the tape's right now, whatever
				    * it reads: the level behind rocker_consumed */
	bool   function_consumed;  /* this FUNCTION press is spent on the tape */
	/* one-pass edges, for the diagnostic counters */
	bool   engaged;
	bool   released;
	bool   turned;             /* direction changed to the opposite one */
	bool   scrub_edge;
	bool   conflict;           /* FUNCTION + rocker that could not be a scratch */
	/* st73 */
	uint8_t stroke_seq;        /* the number of the stroke `dir` belongs to */
	bool   stroke_fwd;         /* one pass: a forward stroke began */
	bool   stroke_back;        /* one pass: a backward stroke began */
	/* INPUT RECOGNITION, for the diagnostic that separates "the rocker was
	 * never seen" from "it was seen and nothing moved". Edges of the RAW
	 * decode under FUNCTION on a stem song -- before the debounce, before
	 * any session logic -- and of the debounced reading the gesture uses. */
	bool   raw_fwd_edge;
	bool   raw_back_edge;
	bool   deb_fwd_edge;
	bool   deb_back_edge;
} st_scr_out_t;

static inline int8_t st_scr_rocker_dir(enum vol_btn b)
{
	return (b == VOL_TEMPO_UP) ? (int8_t)1 : (b == VOL_TEMPO_DOWN) ? (int8_t)-1 : (int8_t)0;
}

static inline void st_scr_ctl_reset(st_scr_ctl_t *c)
{
	memset(c, 0, sizeof(*c));
}

/*
 * ONE PASS.
 *
 * FUNCTION ALONE DOES NOTHING: with the rocker at rest and no session, *out
 * is the same on every pass however long it is held, and nothing in it acts
 * -- rocker_owned says only whose a rocker reading WOULD be (postmortem I3). The session starts on the pass the DEBOUNCED rocker first
 * reads a direction with FUNCTION already down, and ends on the pass FUNCTION
 * is seen up -- or the song stops, or is no longer a stem song. That exit is
 * unconditional: nothing in the audio engine, the streamer or this file can
 * hold a session open.
 */
static inline void st_scr_ctl_service(st_scr_ctl_t *c, const st_scr_in_t *in,
				       st_scr_out_t *out)
{
	const int8_t raw = st_scr_rocker_dir(in->vraw);
	int8_t deb;
	bool rocker_any;
	const bool can = in->stem_song && in->playing;

	const int8_t deb_was = c->session ? c->dir : (int8_t)0;

	/* THE GESTURE'S OWN SETTLE (st74): ST_SCR_SETTLE agreeing raw passes.
	 * See the constant. Volume readings are "no direction" here, exactly
	 * as rest is. */
	if (raw == c->cand) {
		if (c->cand_n < 255u) {
			c->cand_n++;
		}
	} else {
		c->cand   = raw;
		c->cand_n = 1u;
	}
	if (c->cand_n >= ST_SCR_SETTLE) {
		c->sdir = c->cand;
	}
#ifdef ST_SCR_USE_SHARED_DEBOUNCE      /* mutation testing only */
	deb = st_scr_rocker_dir(in->vdeb);
#else
	deb = c->sdir;
#endif

	memset(out, 0, sizeof(*out));
	/* "Any" is the rail's own word as well as the gesture's: the shared
	 * debounce lags the gesture's by a pass, and a rocker it still reads
	 * as down is still down for whoever reads it next (the pitch control). */
	rocker_any = (raw != 0) || (deb != 0) || (st_scr_rocker_dir(in->vdeb) != 0);

	if (in->function_down && in->stem_song) {
		if (raw != c->prev_raw) {
			out->raw_fwd_edge  = (raw > 0);
			out->raw_back_edge = (raw < 0);
		}
		c->prev_raw = raw;
	} else {
		c->prev_raw = 0;
	}

	if (in->function_down && !c->prev_fn) {
		c->fresh = !rocker_any;
		c->noted = false;
	}

	/* FUNCTION let go over a rocker that is still down: session or not,
	 * the remainder of that press stays out of everyone else's hands. */
	if (!in->function_down && c->prev_fn && in->stem_song && rocker_any) {
		c->tail = true;
	}

	/* ---- THE EXIT, first, and before anything can start a session. */
	if (c->session && (!in->function_down || !can)) {
		c->session  = false;
		c->dir      = 0;
		c->last_dir = 0;
		c->hold_dir = 0;
		c->scrub    = false;
		out->released = true;
	}

	if (in->function_down && in->stem_song) {
		if (!c->session) {
			if (!c->fresh) {
				if (!rocker_any) {
					c->fresh = true;
				} else if (deb != 0 && !c->noted) {
					/* the rocker was down first: a pitch
					 * click, not a hand on the tape */
					c->noted = true;
					out->conflict = true;
				}
			} else if (deb != 0) {
				if (can) {
					c->session  = true;
					c->last_dir = 0;
					c->hold_dir = 0;
					c->scrub    = false;
					out->engaged = true;
				} else if (!c->noted) {
					/* nothing is turning: there is no tape
					 * under the hand */
					c->noted = true;
					out->conflict = true;
				}
			}
		}
		if (c->session) {
			/* A STROKE BEGINS on the pass the debounced rocker first
			 * reads a direction it was not already reading: from
			 * rest, or straight from the other direction. */
			if (deb != 0 && (out->engaged || deb != deb_was)) {
				c->stroke_seq++;
				out->stroke_fwd    = (deb > 0);
				out->stroke_back   = (deb < 0);
				out->deb_fwd_edge  = (deb > 0);
				out->deb_back_edge = (deb < 0);
			}
			c->dir = deb;
			if (deb == 0) {
				c->hold_dir = 0;
				c->scrub    = false;
			} else {
				if (c->last_dir != 0 && deb != c->last_dir) {
					out->turned = true;
				}
				c->last_dir = deb;
				if (deb != c->hold_dir) {
					c->hold_dir = deb;
					c->hold_ms0 = in->now_ms;
					c->scrub    = false;
				} else if (!c->scrub &&
					   (uint32_t)(in->now_ms - c->hold_ms0) >=
					   ST_SCR_SCRUB_HOLD_MS) {
					c->scrub = true;
					out->scrub_edge = true;
				}
			}
		}
		/* UNDER FUNCTION, ON A STEM SONG, THE ROCKER IS THE TAPE'S --
		 * from its first raw sample, before the debounce has made up
		 * its mind and whether or not a session came of it. Nothing
		 * else may act on it: not the pitch control, not the FX
		 * overlay, not the Looper's chop surface. */
		out->rocker_owned = true;
	}

	if (c->tail) {
		if (!rocker_any) {
			c->tail = false;
		} else {
			out->rocker_owned = true;
		}
	}
	out->rocker_consumed = out->rocker_owned && (raw != 0);

	out->session           = c->session;
	out->dir               = c->session ? c->dir : (int8_t)0;
	out->scrub             = c->session && c->scrub;
	out->function_consumed = c->session;
	out->stroke_seq        = c->stroke_seq;
	c->prev_fn = in->function_down;
}

/* ---- the command word, control thread -> audio thread ----------------- */
#define ST_SCR_CMD_ON    0x1u
#define ST_SCR_CMD_FWD   0x2u
#define ST_SCR_CMD_BACK  0x4u
#define ST_SCR_CMD_SCRUB 0x8u
/* st73: which stroke the direction belongs to (st_scr_ctl_t.stroke_seq). */
#define ST_SCR_CMD_SEQ_SHIFT 8
#define ST_SCR_CMD_SEQ_MASK  0xFF00u

static inline uint32_t st_scr_cmd(const st_scr_out_t *o)
{
	uint32_t w = 0u;

	if (!o->session) {
		return 0u;
	}
	w = ST_SCR_CMD_ON;
	if (o->dir > 0) {
		w |= ST_SCR_CMD_FWD;
	} else if (o->dir < 0) {
		w |= ST_SCR_CMD_BACK;
	}
	if (o->scrub && o->dir != 0) {
		w |= ST_SCR_CMD_SCRUB;
	}
	w |= ((uint32_t)o->stroke_seq << ST_SCR_CMD_SEQ_SHIFT) & ST_SCR_CMD_SEQ_MASK;
	return w;
}

/* ====================================================================== */
/* ---- THE VELOCITY (audio thread) -------------------------------------- */
/* ====================================================================== */

/*
 * THE HAND'S SPEEDS (st74). All Q16, 65536 = the record's nominal speed.
 * Every figure is a TUNING CONSTANT, absolute, and the same in both
 * directions -- forward and backward run the same code with the sign
 * changed, which the gate holds by comparing them.
 *
 *   A DIRECTION HELD   the stroke's speed (st_scr_speed_q16()), steadily,
 *                      for as long as it is held. No peak, no decay, no
 *                      drag: nothing about the speed changes that the hand
 *                      did not change.
 *   AT REST            0. Exactly 0: the record does not creep, and where
 *                      it stands is where it resumes from.
 *   SCRUB              one direction held ST_SCR_SCRUB_HOLD_MS: a short
 *                      climb (ST_SCR_SCRUB_SLEW_Q16, 8 blocks, 43 ms) from
 *                      the stroke's speed to ST_SCR_SUSTAIN_Q16.
 *
 * THE STROKE'S SPEED IS THE RECORD'S OWN, TIMES 19/16. `normal` is the rate
 * the transport is playing at -- the pitch -- so at pitch 0 a stroke is
 * 1.1875x, and at any pitch it is the same musical interval, just under a
 * minor third, above the song it is scratching.
 *
 * It has to be (a) fast enough that a 60..150 ms stroke covers a recognisable
 * piece of audio -- 70..180 ms of it; (b) near enough the record's own speed
 * that what is scratched is still recognisably the vocal or the drum it is,
 * which is what a baby scratch sounds like: the sample, forward, then the
 * sample, backward; (c) ABOVE THE SONG'S SPEED AT EVERY PITCH, and audibly --
 * st72's forward stroke was the song's own speed and could not be heard, and
 * st73's slowed the song down before it sped it up, and both were reported;
 * a fixed speed can only be clear of the top of the pitch range (1.155x) by
 * being further from the bottom of it, which is why it is a ratio; and
 *
 * (d) WHAT STORAGE CAN FEED WITHOUT TOUCHING IT. The ring under the hand is
 * three pairs of sectors, centred (st_transport.h): the pair beyond is asked
 * for as the head enters the last one, and has one pair's worth of travel to
 * arrive in. In the gates' storage model (four 2-sector reads, 4300 us of
 * streamer time a block) that is about 3.25 blocks, which a pair lasts at
 * 1.22x. st74's first draft was a fixed 1.25x and its own render showed
 * the consequence: in a held forward stroke one block in every thirteen was
 * held to 0.94x by the governor -- a 14 Hz flutter that nobody had asked for,
 * on a build whose whole subject was a speed the firmware does not bend. At
 * 1.1875x the same render has no such block (the least tape in hand is 1.36
 * blocks' worth). At the top of the pitch range a stroke is 1.37x and the
 * governor does take part; THAT IS A MODEL, the margin is a third of a
 * block, and the device's own read time decides it. STSCR2's gov= is the
 * count to read after a session.
 *
 * It is one ratio in one place, and it is the first thing to retune by ear.
 *
 * THE SLEW. The stroke's own speed a block:
 *
 *     rest -> moving      1 block     5.3 ms
 *     moving -> rest      1 block
 *     one way -> other    2 blocks    10.7 ms, through exactly zero
 *
 * st72 took 3 blocks to stop and st73 2 to 4; a reversal smoothed over 20 ms
 * of a 60 ms stroke is a third of the articulation gone. One block is the
 * finest step this renderer has -- it takes one rate per run -- and it is
 * enough: the POSITION never jumps (st_xport_turn() re-spells the cursor at
 * the block the sign changes), so a turn is a corner in the waveform, never
 * a step in it. A corner is what a record's turning point is.
 *
 * ---- WHAT STORAGE SUSTAINS, AND THE GOVERNOR -------------------------------
 *
 * Moving four stems continuously costs reads in proportion to the speed. At
 * the read cost measured on the device (st_planar.h: us = 650 + 159 * blocks
 * on the bench, x1.43 while playing), CPU-bound:
 *
 *     speed    reads' CPU   + ~30% audio   + all four FX (18%)
 *     1.00x    32%          62%            80%
 *     1.25x    40%          70%            88%
 *     1.50x    48%          78%            96%
 *     2.00x    64%          94%            112%
 *
 * EVERY FIGURE IS A MODEL: the read cost was measured, at 1x. On the device
 * (st73, 8/8) the 1.5x scrub was accepted, with no counters collected.
 *
 * What storage has to say about a block is ONE number, `cap_q16`: the
 * fastest the record may move without reaching the end of what is in memory
 * before the batch beyond it can have arrived (st_xport_gov_cap(),
 * st_transport.h). It only ever LOWERS the speed the hand asked for, never
 * below ST_SCR_CRAWL_Q16. st74 also changes what is KEPT in memory under the
 * hand (st_xport_want_scratch()) so that a stroke and its return are, as
 * far as the ring allows, tape that is already there -- a governor that had
 * to shape every other turn made equal presses unequal.
 */
#define ST_SCR_SPEED_NUM      19u
#define ST_SCR_SPEED_DEN      16u
/* The stroke's speed at pitch 0 -- the number most of this file's reasoning,
 * and most of the gate, is written against. */
#define ST_SCR_SPEED_Q16      ((ST_RS_ONE * ST_SCR_SPEED_NUM) / ST_SCR_SPEED_DEN)
#define ST_SCR_SUSTAIN_Q16    (ST_RS_ONE + ST_RS_ONE / 2u)
#define ST_SCR_SCRUB_SLEW_Q16 (ST_RS_ONE / 32u)
/* The slowest the governor may hold a moving record to: 16 frames a block.
 * Never zero, so a hand pushing at tape that is not arriving still reaches
 * it, and the transport's own starvation policy still gets to decide. */
#define ST_SCR_CRAWL_Q16      (ST_RS_ONE / 16u)
/* "No constraint": what a caller with nothing to measure passes. */
#define ST_SCR_CAP_FREE       UINT32_MAX

_Static_assert(ST_SCR_SUSTAIN_Q16 <= ST_RS_RATE_MAX,
	       "the hand may not ask the resampler for more than it can do");
_Static_assert(ST_SCR_SPEED_NUM > ST_SCR_SPEED_DEN && ST_SCR_SPEED_Q16 <= ST_SCR_SUSTAIN_Q16,
	       "a stroke is faster than the record's own speed (st72's forward "
	       "defect) and no faster than the scrub");

/*
 * The stroke's speed for a record playing at `normal_q16`. Never under the
 * nominal speed (a transport reporting a rate of 0 does not make a stroke
 * that does not move) and never over the scrub's.
 */
static inline uint32_t st_scr_speed_q16(uint32_t normal_q16)
{
	const uint32_t s = (uint32_t)(((uint64_t)normal_q16 * ST_SCR_SPEED_NUM) /
				      ST_SCR_SPEED_DEN);

	return (s < ST_RS_ONE) ? ST_RS_ONE : (s > ST_SCR_SUSTAIN_Q16) ? ST_SCR_SUSTAIN_Q16 : s;
}

typedef struct {
	bool     active;      /* the hand owns this block's rate */
	int32_t  v_q16;       /* the signed velocity, this block */
	int32_t  target_q16;  /* what it is heading for */
	int8_t   dir;         /* the direction last commanded */
	uint8_t  seq;         /* the stroke it belonged to */
	bool     governed;    /* this block: storage lowered the speed */
	bool     struck;      /* this block: a new stroke began */
} st_scr_xport_t;

static inline void st_scr_xport_reset(st_scr_xport_t *x)
{
	memset(x, 0, sizeof(*x));
}

/* Which way the command points: -1, 0, +1. */
static inline int st_scr_cmd_dir(uint32_t cmd)
{
	if ((cmd & ST_SCR_CMD_ON) == 0u) {
		return 0;
	}
	return (cmd & ST_SCR_CMD_FWD) ? 1 : (cmd & ST_SCR_CMD_BACK) ? -1 : 0;
}

/*
 * One block's change of velocity, from `v` towards `t`.
 *
 * The gentle slew is the climb into the scrub and nothing else: it applies
 * only while the record is already moving the scrub's way at stroke speed
 * or better and has further to climb. Everything else -- a start, a stop, a
 * turn, the release, and the governor pulling a scrub DOWN -- is the fast
 * one.
 */
static inline int32_t st_scr_step(int32_t v, int32_t t, bool scrub, uint32_t speed_q16)
{
	const int32_t g = (int32_t)speed_q16;
	/* never less than the record's own speed a block, so that a release
	 * into a song pitched below nominal still takes one block */
	int32_t slew = (g > (int32_t)ST_RS_ONE) ? g : (int32_t)ST_RS_ONE;
	int32_t d = t - v;

	if (scrub) {
		if ((t > 0 && v >= g && v < t) || (t < 0 && v <= -g && v > t)) {
			slew = (int32_t)ST_SCR_SCRUB_SLEW_Q16;
		}
	}
	if (d > slew) {
		d = slew;
	} else if (d < -slew) {
		d = -slew;
	}
	return d;
}

/*
 * ONCE PER AUDIO BLOCK. `cmd` is the control thread's word; `normal_q16` the
 * rate the transport would run this block at with no hand on it; `cap_q16`
 * the fastest storage lets the record move this block in the commanded
 * direction (st_xport_gov_cap()), or ST_SCR_CAP_FREE.
 *
 * Returns true while the hand owns the rate, with the block's signed velocity
 * in x->v_q16. Returns false otherwise -- and then nothing about the block
 * differs from a build without this file.
 *
 *   ENGAGE    the velocity starts from `normal_q16`: whatever the record
 *             was doing. No step, no seek, nothing restarted.
 *   RELEASE   the target becomes `normal_q16` again, and the hand lets go on
 *             the block the velocity gets there. The position is wherever
 *             the hand left it; nothing catches up and nothing snaps.
 *
 * THERE IS NO STATE HERE BUT THE VELOCITY. The target is a function of this
 * block's command and nothing else, so the same command always heads for
 * the same speed: nothing the firmware remembers about a press can bend it.
 */
static inline bool st_scr_xport_block(st_scr_xport_t *x, uint32_t cmd,
				       uint32_t normal_q16, uint32_t cap_q16)
{
	const bool on = (cmd & ST_SCR_CMD_ON) != 0u;
	const int dir = st_scr_cmd_dir(cmd);
	const uint8_t seq = (uint8_t)((cmd & ST_SCR_CMD_SEQ_MASK) >> ST_SCR_CMD_SEQ_SHIFT);
	const bool scrub = on && dir != 0 && (cmd & ST_SCR_CMD_SCRUB) != 0u;
	const uint32_t speed = st_scr_speed_q16(normal_q16);
	int32_t target, free_target, d;

	x->governed = false;
	x->struck   = false;
	if (!x->active) {
		if (!on) {
			return false;
		}
		x->active = true;
		x->v_q16  = (int32_t)normal_q16;
		x->dir    = 0;
		x->seq    = (uint8_t)(seq - 1u);
	}

	if (!on) {
		target = free_target = (int32_t)normal_q16;
		x->dir = 0;
	} else if (dir == 0) {
		target = free_target = 0;
		x->dir = 0;
	} else {
		const uint32_t cap = (cap_q16 < ST_SCR_CRAWL_Q16) ? ST_SCR_CRAWL_Q16
								    : cap_q16;
		const uint32_t want = scrub ? ST_SCR_SUSTAIN_Q16 : speed;
		const uint32_t mag = (want > cap) ? cap : want;

		/* A new stroke, for the diagnostic only: nothing below reads it. */
		if (dir != (int)x->dir || seq != x->seq) {
			x->struck = true;
		}
		x->dir = (int8_t)dir;
		x->seq = seq;
		target = (dir > 0) ? (int32_t)mag : -(int32_t)mag;
		free_target = (dir > 0) ? (int32_t)want : -(int32_t)want;
	}
	x->target_q16 = target;

	/* What the block would have been with nothing in the way, and what
	 * it is. GOVERNED means storage made it a different one. */
	d = st_scr_step(x->v_q16, target, scrub, speed);
	x->governed = (d != st_scr_step(x->v_q16, free_target, scrub, speed));
	x->v_q16 += d;

	if (!on && x->v_q16 == target) {
		x->active = false;
		return false;
	}
	return true;
}

/* ---- what the audio thread publishes back ----------------------------- */
#define ST_SCR_PUB_ON    0x1u   /* the hand owns the rate */
#define ST_SCR_PUB_FWD   0x2u   /* the tape is moving forward under it */
#define ST_SCR_PUB_BACK  0x4u   /* ... backward */
#define ST_SCR_PUB_SCRUB 0x8u   /* ... faster than scratch speed */

/*
 * THE DIAGNOSTIC SNAPSHOT. Plain counters and last-values the audio thread
 * already has in hand; nothing is logged while a session runs. Printed once,
 * after the listening test, with the other snapshots ("STSCR").
 *
 * st73: IT MUST SAY WHERE A DIRECTION WENT MISSING. st72's forward defect
 * was reported from hardware with no counter that could tell "the rocker was
 * never recognised" from "it was recognised and the tape did not move". The
 * chain is now counted at every link, per direction:
 *
 *     control thread  raw decode edge -> debounced edge -> stroke commanded
 *     audio thread    stroke taken up -> blocks at +/- velocity -> peak +/-
 *                     -> source frames actually travelled +/-
 *
 * A direction whose first number is zero is an INPUT fault. Commands with no
 * blocks at that sign is a VELOCITY fault. Blocks with no frames travelled is
 * a RENDER or storage fault (and `stall`, `miss` and `edge` say which).
 */
typedef struct {
	uint32_t engages;        /* sessions the audio thread took up            */
	uint32_t releases;       /* ... and handed back                          */
	uint32_t blocks;         /* audio blocks rendered under the hand         */
	uint32_t v_max_q16;      /* largest |velocity| ever applied              */
	int32_t  v_cmd_q16;      /* last commanded (target) velocity             */
	int32_t  v_eff_q16;      /* last effective velocity                      */
	uint32_t pos_engage;     /* master frame at the last engagement          */
	uint32_t pos_release;    /* master frame at the last release             */
	uint32_t sep_max;        /* MUST STAY 0: largest ordinary-stem separation
				  * seen at a block boundary under the hand      */
	uint32_t misses;         /* ordinary-stem residency misses under it      */
	uint32_t stalls;         /* blocks cut short by a coherent stall         */
	uint32_t runs_max;       /* most render runs in one block                */
	uint32_t edges;          /* runs held at a song edge                     */
	uint32_t eof;            /* MUST STAY 0: end of song reached under it    */
	/* st73, per direction: [0] forward, [1] backward */
	uint32_t strokes[2];     /* strokes the audio thread took up             */
	uint32_t vblocks[2];     /* blocks rendered at a velocity of that sign   */
	uint32_t vpeak_q16[2];   /* largest velocity of that sign                */
	uint32_t travel[2];      /* source frames actually travelled that way    */
	uint32_t rest_blocks;    /* blocks at exactly zero                       */
	uint32_t governed;       /* blocks the runway lowered a stroke           */
	uint32_t scrub_blocks;   /* blocks under a scrub command                 */
	uint32_t runway_min;     /* least runway seen at a stroke's first block  */
} st_scr_diag_t;

#endif /* STEMTAPE_PLAYER_SCRATCH_H_ */
