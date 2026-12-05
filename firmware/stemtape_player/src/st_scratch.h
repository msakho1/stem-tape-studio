/*
 * st_scratch.h -- MASTER SCRATCH: a hand on the record (st72; st73; st74; st75).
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
 * st75: WHAT THREE VELOCITY MODELS GOT WRONG ON HARDWARE
 * ======================================================================
 *   st72  forward under the hand was the song's own speed: inaudible.
 *   st73  every press THREW the tape to 2x and let it run down to a 0.75x
 *         drag: 2/10, "a horn, a turbo engine" -- a pitch glide of an
 *         octave and a half with the fader open all the way down.
 *   st74  a held direction was one steady speed, 19/16 of the song's:
 *         0/10. "It simply sounds like the track moving backward and
 *         forward faster." Which is what it was.
 *
 * Each made the rocker a SPEED CONTROL and differed only in the speed. A
 * switch with three states cannot say what a hand on a record says, and a
 * record under a hand is half of a scratch: the other half is the fader.
 *
 * So the stroke is now WRITTEN DOWN -- a movement of the record and a cut,
 * the same every time -- and the rocker says only when, and which way.
 * See "THE STROKE IS PROGRAMMED" below. The hold that follows a stroke
 * (drag, then scrub) is the part that is still the player's to shape.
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
 * 750 ms a held press has been dragging for over half a second
 * (ST_SCR_DRAG_AFTER_BLOCKS) -- and short enough that holding the rocker to travel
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
 * ---- st75: THE STROKE IS PROGRAMMED ----------------------------------------
 *
 * st72, st73 and st74 each made the rocker a speed control -- the song's
 * speed, a thrown-and-decaying speed, one steady speed -- and each came back
 * from the device as not a scratch (st74: 0/10, "the track moving backward
 * and forward faster"). The rocker has three states; a DJ's hand has a
 * continuous one, and a fader. So the firmware now plays the hand:
 *
 *   A PRESS IS A FLICK. A fixed movement of the record, the same every time:
 *   ST_SCR_FLICK_FRAMES of tape in ST_SCR_FLICK_BLOCKS blocks, up to 2x and
 *   back down to nothing (st_scr_flick_frames[]), with the fader open for the
 *   fast part and CUT while the record is still moving (st_scr_flick_gain[])
 *   -- the "k" of "wick". It runs to its end whether the rocker is still down
 *   or not, so every flick is the same piece of tape: a press the other way
 *   brings the record back over exactly that piece. Forward, back, forward,
 *   back is the same fragment of the song thrown under the needle each way.
 *
 *   HELD ON, IT WAITS, THEN DRAGS. After the flick the record stands still,
 *   silent. A direction still held ST_SCR_DRAG_AFTER_BLOCKS after its press
 *   becomes a slow drag (ST_SCR_DRAG_Q16, fader open): "whik ... errrr".
 *
 *   HELD ST_SCR_SCRUB_HOLD_MS, IT SCRUBS: ST_SCR_SUSTAIN_Q16, as before.
 *   Forward it steps in from the drag in one block, as st73's did -- the
 *   forward scrub that was preferred on the device; backward it climbs, as
 *   st74's did, which was accepted. What st73 and st74 fed the scrub FROM
 *   was the same either way round (st74's backward scrub, on the same pairs
 *   at the same speed, was clean), so the response is what is restored and
 *   the feeding is left as st74's.
 *
 *   AT REST THE FADER IS SHUT. The record does not move and nothing is heard.
 *
 * WHERE THE SPEED COMES FROM. Four stems cannot be READ at 2x (st73 tried),
 * so a flick never reads: its fragment is two pairs of sectors long, and the
 * ring under the hand is anchored so that the whole of it is already in
 * memory before the record is thrown (st_transport.h,
 * st_xport_scratch_anchor()). `runway` is how much tape is in hand in the
 * stroke's direction; a flick that does not have its fragment yet WAITS, up
 * to ST_SCR_FLICK_WAIT_BLOCKS, while it is fetched. That is the first
 * backward stroke after engaging, and a second flick the same way; an
 * alternating scratch never waits.
 *
 * Nothing is synthesised and nothing is layered: the sound is the song's own
 * frames passing the one shared position, faster, slower, backwards, and cut.
 *
 * THE GOVERNOR is unchanged from st73/st74: what storage has to say about a
 * block is one number, `cap_q16` (st_xport_gov_cap(), st_transport.h), and it
 * only ever LOWERS the speed asked for, never below ST_SCR_CRAWL_Q16. A
 * flick inside its fragment has the whole of it in memory and is not
 * touched; a drag (0.75x) is under what storage feeds; the scrub (1.5x) is
 * where it takes part, as before.
 *
 * EVERY FIGURE HERE IS A TUNING CONSTANT and the first thing to change by
 * ear: the fragment's length, the shape of the table, where the fader shuts,
 * how long the record waits before it drags.
 */
#define ST_SCR_FLICK_BLOCKS       8u
#define ST_SCR_FLICK_FRAMES       2040u   /* two pairs of sectors: 42.5 ms of tape */
/* How long a stroke may wait for its fragment: 64 ms. In the gates' storage
 * model the worst case -- the FIRST backward press of a session, two pairs
 * to fetch for four stems -- takes up to ten blocks; an alternating scratch
 * waits for nothing. */
#define ST_SCR_FLICK_WAIT_BLOCKS  12u
#define ST_SCR_DRAG_AFTER_BLOCKS  34u     /* 181 ms after the press */
/* ...and this long before it does, the ring stops keeping the stroke's
 * return and starts fetching what the drag will need (st_scr_follows()). */
#define ST_SCR_DRAG_PREP_BLOCKS   8u
#define ST_SCR_DRAG_Q16           ((3u * ST_RS_ONE) / 4u)
#define ST_SCR_SUSTAIN_Q16        (ST_RS_ONE + ST_RS_ONE / 2u)
/* The backward scrub's climb, a block: st74's figure exactly. From the drag
 * that is 24 blocks, 128 ms -- and it is also how fast a backward scrub
 * comes back up after storage has slowed it, which is what kept st74's
 * backward traversal of a loop smooth: at twice this rate the record ran
 * back into the far side of every wrap before the tape there had arrived
 * (the scratch gate's loop case counts it). */
#define ST_SCR_SCRUB_SLEW_Q16     (ST_RS_ONE / 32u)
/* The slowest the governor may hold a moving record to: 16 frames a block.
 * Never zero, so a hand pushing at tape that is not arriving still reaches
 * it, and the transport's own starvation policy still gets to decide. */
#define ST_SCR_CRAWL_Q16          (ST_RS_ONE / 16u)
/* "No constraint": what a caller with nothing to measure passes. */
#define ST_SCR_CAP_FREE           UINT32_MAX
#define ST_SCR_RUNWAY_FREE        UINT32_MAX
/* The fader, Q8: shut and open. */
#define ST_SCR_GAIN_OPEN          256u

/* Tape per block of a flick, in frames (x256 is the velocity in Q16, so each
 * block moves a whole number of frames and the fraction is left alone):
 * 1.2x, 2.0x, 1.7x, 1.3x, 0.9x, 0.5x, 0.25x, 0.12x. They add up to the
 * fragment. */
static const uint16_t st_scr_flick_frames[ST_SCR_FLICK_BLOCKS] = {
	307u, 512u, 435u, 333u, 230u, 128u, 64u, 31u,
};
/* The fader at the END of each of those blocks; the output ramps to it
 * across the block. Open at once, shut across the sixth block -- while the
 * record is still doing half speed -- and shut for the run-out. */
static const uint16_t st_scr_flick_gain[ST_SCR_FLICK_BLOCKS] = {
	256u, 256u, 256u, 256u, 256u, 0u, 0u, 0u,
};

_Static_assert(ST_SCR_SUSTAIN_Q16 <= ST_RS_RATE_MAX,
	       "the hand may not ask the resampler for more than it can do");
_Static_assert(307u + 512u + 435u + 333u + 230u + 128u + 64u + 31u == ST_SCR_FLICK_FRAMES,
	       "the flick's blocks add up to its fragment");
_Static_assert(512u * 256u <= ST_RS_RATE_MAX, "a flick's fastest block is within the resampler");

typedef enum {
	ST_SCR_MODE_REST = 0,   /* standing still, fader shut */
	ST_SCR_MODE_WAIT,       /* a flick asked for, its fragment not in hand yet */
	ST_SCR_MODE_FLICK,
	ST_SCR_MODE_DRAG,
	ST_SCR_MODE_SCRUB,
} st_scr_mode_t;

typedef struct {
	bool     active;      /* the hand owns this block's rate */
	int32_t  v_q16;       /* the signed velocity, this block */
	int32_t  target_q16;  /* what it is heading for */
	int8_t   dir;         /* the direction last commanded */
	uint8_t  seq;         /* the stroke it belonged to */
	bool     governed;    /* this block: storage lowered the speed */
	bool     struck;      /* this block: a new stroke began */
	/* st75 */
	uint8_t  mode;        /* st_scr_mode_t */
	int8_t   fdir;        /* the direction of the stroke being played */
	uint8_t  phase;       /* the flick's block; the wait's block */
	uint16_t held;        /* blocks since this stroke's press, saturating */
	bool     covered;     /* the flick's whole fragment was in hand when
			       * it was thrown: storage has no say in it */
	uint16_t gain_q8;     /* the fader at the END of this block */
} st_scr_xport_t;

static inline void st_scr_xport_reset(st_scr_xport_t *x)
{
	memset(x, 0, sizeof(*x));
	x->gain_q8 = (uint16_t)ST_SCR_GAIN_OPEN;
}

/* Which way the command points: -1, 0, +1. */
static inline int st_scr_cmd_dir(uint32_t cmd)
{
	if ((cmd & ST_SCR_CMD_ON) == 0u) {
		return 0;
	}
	return (cmd & ST_SCR_CMD_FWD) ? 1 : (cmd & ST_SCR_CMD_BACK) ? -1 : 0;
}

/* Is the ring the head's to follow this block (a drag, a scrub, and the
 * last ST_SCR_DRAG_PREP_BLOCKS of a hold that is about to become a drag), or
 * the stroke's to anchor (a flick, the wait before one, rest)? */
static inline bool st_scr_follows(const st_scr_xport_t *x)
{
	if (!x->active) {
		return false;
	}
	if (x->mode == (uint8_t)ST_SCR_MODE_DRAG || x->mode == (uint8_t)ST_SCR_MODE_SCRUB) {
		return true;
	}
	return x->mode == (uint8_t)ST_SCR_MODE_REST && x->dir != 0 && x->dir == x->fdir &&
	       (uint32_t)x->held + ST_SCR_DRAG_PREP_BLOCKS > ST_SCR_DRAG_AFTER_BLOCKS;
}

/* Which way storage is to think the record is going: the stroke's own
 * direction while one is being played or prepared -- a flick runs on after
 * the rocker has come up -- and otherwise the way the velocity is heading. */
static inline int st_scr_want_dir(const st_scr_xport_t *x)
{
	if (x->mode == (uint8_t)ST_SCR_MODE_FLICK || x->mode == (uint8_t)ST_SCR_MODE_WAIT ||
	    st_scr_follows(x)) {
		return x->fdir;
	}
	return (x->target_q16 < 0) ? -1 : (x->target_q16 > 0) ? 1 : 0;
}

/* Which way the governor is to measure BEFORE this block's command is taken:
 * the commanded direction, or -- the rocker up, a flick still running -- the
 * flick's. 0: nothing is going anywhere. */
static inline int st_scr_gov_dir(const st_scr_xport_t *x, uint32_t cmd)
{
	const int dir = st_scr_cmd_dir(cmd);

	if ((cmd & ST_SCR_CMD_ON) == 0u || dir != 0) {
		return dir;
	}
	return (x->active && (x->mode == (uint8_t)ST_SCR_MODE_FLICK ||
			      x->mode == (uint8_t)ST_SCR_MODE_WAIT)) ? x->fdir : 0;
}

/*
 * THE FADER, folded into the master gain the output stage already ramps
 * across a block: `*m0`, `*md`, `*mv` are main.c's (start, delta, steady
 * value; Q8), `g0` and `g1` the fader at the block's start and end. With the
 * fader open at both ends nothing is touched, so a block with no hand on it
 * is bit-for-bit what it was.
 */
static inline void st_scr_fader_fold(int32_t *m0, int32_t *md, int32_t *mv,
				      uint32_t g0, uint32_t g1)
{
	if (g0 == ST_SCR_GAIN_OPEN && g1 == ST_SCR_GAIN_OPEN) {
		return;
	}
	{
		const int32_t a  = (*md != 0) ? *m0 : *mv;
		const int32_t b  = (*md != 0) ? (*m0 + *md) : *mv;
		const int32_t a2 = (a * (int32_t)g0) >> 8;
		const int32_t b2 = (b * (int32_t)g1) >> 8;

		*m0 = a2;
		*md = b2 - a2;
		*mv = b2;
	}
}

/*
 * ONCE PER AUDIO BLOCK. `cmd` is the control thread's word; `normal_q16` the
 * rate the transport would run this block at with no hand on it; `cap_q16`
 * the fastest storage lets the record move this block in the commanded
 * direction (st_xport_gov_cap()), or ST_SCR_CAP_FREE; `runway` the frames of
 * tape in memory in that direction, or ST_SCR_RUNWAY_FREE.
 *
 * Returns true while the hand owns the rate, with the block's signed velocity
 * in x->v_q16 and the fader the block ends on in x->gain_q8. Returns false
 * otherwise -- and then nothing about the block differs from a build without
 * this file, except that the caller still has the fader to bring back up.
 *
 *   ENGAGE    the velocity starts from `normal_q16`: whatever the record
 *             was doing. No step, no seek, nothing restarted.
 *   RELEASE   the target becomes `normal_q16` again, the fader opens, and
 *             the hand lets go on the block the velocity gets there. The
 *             position is wherever the hand left it; nothing catches up and
 *             nothing snaps.
 */
static inline bool st_scr_xport_block(st_scr_xport_t *x, uint32_t cmd,
				       uint32_t normal_q16, uint32_t cap_q16,
				       uint32_t runway)
{
	const bool on = (cmd & ST_SCR_CMD_ON) != 0u;
	const int dir = st_scr_cmd_dir(cmd);
	const uint8_t seq = (uint8_t)((cmd & ST_SCR_CMD_SEQ_MASK) >> ST_SCR_CMD_SEQ_SHIFT);
	const bool scrub = on && dir != 0 && (cmd & ST_SCR_CMD_SCRUB) != 0u;
	const uint32_t cap = (cap_q16 < ST_SCR_CRAWL_Q16) ? ST_SCR_CRAWL_Q16 : cap_q16;
	uint32_t want = 0u, mag;
	int32_t target, d, slew = (int32_t)ST_RS_RATE_MAX * 2;   /* "at once" */
	int sign = 0;
	bool flick_free = false;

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
		x->mode   = (uint8_t)ST_SCR_MODE_REST;
		x->fdir   = 0;
		x->phase  = 0u;
		x->held   = 0u;
		x->covered = false;
	}

	if (!on) {
		/* LETTING GO: the song's own rate, the fader open, in a block
		 * (never less than nominal speed a block, so a song pitched
		 * down is released as quickly). */
		slew = (int32_t)((normal_q16 > ST_RS_ONE) ? normal_q16 : ST_RS_ONE);
		d = (int32_t)normal_q16 - x->v_q16;
		d = (d > slew) ? slew : (d < -slew) ? -slew : d;
		x->v_q16 += d;
		x->target_q16 = (int32_t)normal_q16;
		x->dir = 0;
		x->mode = (uint8_t)ST_SCR_MODE_REST;
		x->gain_q8 = (uint16_t)ST_SCR_GAIN_OPEN;
		if (x->v_q16 == (int32_t)normal_q16) {
			x->active = false;
			return false;
		}
		return true;
	}

	/* ---- a new press: a new stroke ----------------------------------- */
	if (dir != 0 && (dir != (int)x->dir || seq != x->seq)) {
		x->struck = true;
		x->fdir   = (int8_t)dir;
		x->phase  = 0u;
		x->held   = 0u;
		x->mode   = (uint8_t)ST_SCR_MODE_WAIT;
	}
	x->dir = (int8_t)dir;
	if (dir != 0) {
		x->seq = seq;
		if (x->held < 0xFFFFu) {
			x->held++;
		}
	}

	/* ---- what the hand is doing this block --------------------------- */
	if (x->mode == (uint8_t)ST_SCR_MODE_WAIT) {
		/* thrown as soon as the fragment is in hand; after
		 * ST_SCR_FLICK_WAIT_BLOCKS, thrown anyway and the governor
		 * shapes what is not there */
		if (runway >= ST_SCR_FLICK_FRAMES || x->phase >= ST_SCR_FLICK_WAIT_BLOCKS) {
			x->covered = (runway >= ST_SCR_FLICK_FRAMES);
			x->mode  = (uint8_t)ST_SCR_MODE_FLICK;
			x->phase = 0u;
		} else {
			x->phase++;
		}
	}
	if (x->mode == (uint8_t)ST_SCR_MODE_FLICK) {
		want = (uint32_t)st_scr_flick_frames[x->phase] << 8;
		sign = x->fdir;
		flick_free = x->covered;
		x->gain_q8 = st_scr_flick_gain[x->phase];
		if (++x->phase >= ST_SCR_FLICK_BLOCKS) {
			x->phase = 0u;
			/* played out: the record stands until the hand says
			 * more -- a scrub at once if it has already asked */
			x->mode = (uint8_t)((scrub && dir == (int)x->fdir) ? ST_SCR_MODE_SCRUB
									   : ST_SCR_MODE_REST);
		}
	} else if (x->mode != (uint8_t)ST_SCR_MODE_WAIT) {
		if (dir == 0 || dir != (int)x->fdir) {
			x->mode = (uint8_t)ST_SCR_MODE_REST;
		} else if (scrub) {
			x->mode = (uint8_t)ST_SCR_MODE_SCRUB;
		} else if (x->held > ST_SCR_DRAG_AFTER_BLOCKS) {
			x->mode = (uint8_t)ST_SCR_MODE_DRAG;
		}
		if (x->mode == (uint8_t)ST_SCR_MODE_SCRUB) {
			want = ST_SCR_SUSTAIN_Q16;
			sign = dir;
			x->gain_q8 = (uint16_t)ST_SCR_GAIN_OPEN;
			/* forward it steps in (st73); backward it climbs (st74)
			 * -- and storage pulling either DOWN is always at once */
			if (dir < 0 && x->v_q16 <= 0 && -x->v_q16 < (int32_t)ST_SCR_SUSTAIN_Q16) {
				slew = (int32_t)ST_SCR_SCRUB_SLEW_Q16;
			}
		} else if (x->mode == (uint8_t)ST_SCR_MODE_DRAG) {
			want = ST_SCR_DRAG_Q16;
			sign = dir;
			x->gain_q8 = (uint16_t)ST_SCR_GAIN_OPEN;
		} else {
			x->gain_q8 = 0u;             /* at rest: shut */
		}
	} else {
		x->gain_q8 = 0u;                     /* waiting: shut */
	}

	/* A flick whose fragment was in memory when it was thrown is played
	 * as written: the ring is anchored under it (st_transport.h) and
	 * nothing it needs can leave. Everything else is the governor's. */
	mag = (want > cap && !flick_free) ? cap : want;
	target = (sign > 0) ? (int32_t)mag : (sign < 0) ? -(int32_t)mag : 0;
	x->target_q16 = target;

	d = target - x->v_q16;
	if (slew < (int32_t)ST_RS_RATE_MAX && x->v_q16 <= 0 && d < 0) {
		/* the backward scrub's climb: only while it is climbing */
		d = (d < -slew) ? -slew : d;
	}
	/* GOVERNED means storage changed what this block does -- not merely
	 * that its cap is under a speed the record has not climbed to yet
	 * (st74's meaning, kept so that STSCR2's gov= counts the same thing). */
	{
		int32_t df = ((sign > 0) ? (int32_t)want : (sign < 0) ? -(int32_t)want : 0) -
			     x->v_q16;

		if (slew < (int32_t)ST_RS_RATE_MAX && x->v_q16 <= 0 && df < 0) {
			df = (df < -slew) ? -slew : df;
		}
		x->governed = (d != df);
	}
	x->v_q16 += d;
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
