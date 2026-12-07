/*
 * st_scratch.h -- MASTER SCRATCH: a hand on the tape (st72, reworked st73).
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
 *            -> ST_SCR_SLEW_Q16: full speed to standstill in two blocks.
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
 * st73: WHAT st72 GOT WRONG ON HARDWARE, AND WHAT CHANGED
 * ======================================================================
 * st72 moved the tape at +/- the speed the song was already playing at. On
 * the device (61/64, docs/stem-tape-scratch-st72.md section 16):
 *
 *   A  FORWARD DID NOTHING AUDIBLE. It could not: forward under the hand
 *      was the song's own rate, starting from the song's own rate. The
 *      velocity never changed, so the output was ordinary playback, sample
 *      for sample. The host gate passed because it checked exactly that.
 *   B  IT DID NOT FEEL LIKE VINYL. Every gesture was forward or reverse
 *      playback at one speed.
 *   C  THE SCRUB WAS LATE AND SLOW. 4 s, then +15%.
 *
 * So the hand no longer copies the song's speed. Every press of the rocker
 * is a STROKE: the tape is thrown to a peak speed, well above anything the
 * song plays at, and loses that speed while the direction is held, down to a
 * slow drag. A short press is the top of that curve and nothing else; a long
 * one runs down it; alternating presses are a chain of them, each a fresh
 * throw the other way. One direction held on becomes the scrub.
 *
 * The speeds are ABSOLUTE -- fractions of the tape's nominal speed, not of
 * the song's pitch -- because a hand does not move a record faster for the
 * pitch fader being up. Pitch is what the transport returns to on release,
 * untouched.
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
	const int8_t deb = st_scr_rocker_dir(in->vdeb);
	const bool rocker_any = (raw != 0) || (deb != 0);
	const bool can = in->stem_song && in->playing;

	const int8_t deb_was = c->session ? c->dir : (int8_t)0;

	memset(out, 0, sizeof(*out));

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
 * THE ENVELOPE (st73). All Q16, 65536 = the tape's nominal speed. Every
 * figure here is a TUNING CONSTANT, absolute, and the same in both
 * directions -- forward and backward run the same code with the sign
 * changed, which the gate holds by comparing them.
 *
 *   A STROKE   each press of a direction. The tape is thrown to
 *              ST_SCR_PEAK_Q16 and, from the block it gets there, gives up
 *              one eighth of its excess over ST_SCR_DRAG_Q16 every audio
 *              block (half of it every 5.2 blocks, 28 ms). From rest:
 *
 *                  ms after the press   5     11    37    64    117   >250
 *                  speed                1.00  2.00  1.39  1.08  0.84  0.75
 *
 *              A 40 ms tap is a chirp at the top of that curve. A 150 ms
 *              press is the whole fall. Alternating presses are throw,
 *              brake, throw the other way.
 *   AT REST    0. Exactly 0: the tape does not creep, and where it stands
 *              is where it resumes from.
 *   SCRUB      ST_SCR_SUSTAIN_Q16, reached by a gentle climb
 *              (ST_SCR_SCRUB_SLEW_Q16: drag to scrub in 24 blocks, 128 ms)
 *              once one direction has been held ST_SCR_SCRUB_HOLD_MS.
 *
 * ---- THE TWO SPEEDS, AND WHY THERE ARE TWO --------------------------------
 *
 * ST_SCR_SUSTAIN_Q16 (1.5x) is the fastest the tape is asked to be HELD at.
 * Moving four stems continuously costs four 3-sector reads per 1530 frames
 * of tape. At the read cost measured on the device (st_planar.h: us = 650 +
 * 159 * blocks on the bench, x1.43 while playing) that is 14.6 ms of the
 * streamer's time per batch, and the reads are CPU-bound: 32% of the
 * processor at 1x, in proportion to the speed.
 *
 *     speed    a batch lasts   streamer busy   reads' CPU   + ~30% for audio
 *     1.00x    31.9 ms         46%             32%          62%
 *     1.155x   27.6 ms         53%             37%          67%   (top of pitch)
 *     1.50x    21.2 ms         69%             48%          78%
 *     2.00x    15.9 ms         92%             64%          94%
 *
 * and the four effects, all running, add another 18% (CI's M4 cost model:
 * 242 of the core's 1333 cycles a frame). So 1.5x is 78% with no effect on
 * and 96% with all four -- the neighbourhood of st_planar.h's own worst case
 * for the pitch range (85%), and at its far end only just possible. 2x is
 * 94% with NOTHING else running and over 100% with any effect, BEFORE
 * whatever the audio thread itself costs more for decoding twice the tape.
 * Continuous four-stem 2x is not available on this read path and nothing
 * here pretends otherwise.
 *
 * EVERY FIGURE IN THAT TABLE IS A MODEL. The read cost was measured, at 1x;
 * nothing has been measured at these speeds. So the sustained speed is not
 * trusted either: it is governed (below), and if the device delivers less
 * than the table says, the scrub runs at what it does deliver.
 *
 * ST_SCR_PEAK_Q16 (2.0x) is the top of a stroke, and it is NOT sustained: it
 * is spent out of tape that is ALREADY IN MEMORY. The ring holds the batch
 * under the head and one neighbour -- up to 3060 frames -- and a stroke that
 * stays inside it reads nothing at all, at any speed.
 *
 * 2.0x is also ST_RS_RATE_MAX, the resampler's structural bound: a block may
 * not consume more than two source frames per output frame. Going past it is
 * a resampler change, not a constant, and is not attempted.
 *
 * ---- THE GOVERNOR ----------------------------------------------------------
 *
 * What storage has to say about a block is ONE number, `cap_q16`: the
 * fastest the tape may move without reaching the end of what is in memory
 * before the batch beyond it can have arrived (st_xport_gov_cap(),
 * st_transport.h, where the rule and its derivation live). It is computed
 * from the least runway of the four stems, so no stem's residency can move
 * the tape differently from another's. Here it does one thing: it LOWERS
 * the speed the hand asked for -- a stroke's or the scrub's alike -- and
 * never below ST_SCR_CRAWL_Q16, so a tape pushed at storage that is not
 * arriving still gets there and the transport's own starvation policy still
 * gets to decide.
 *
 * ---- THE SLEW --------------------------------------------------------------
 *
 * The velocity moves towards its target by at most ST_SCR_SLEW_Q16 per audio
 * block (5.333 ms): rest to a full throw in two blocks, a throw to rest in
 * two, drag one way to a throw the other way in three. (st72: 0.5x per
 * block, and half the peak.) The velocity passes THROUGH zero and the
 * position never jumps -- st_xport_turn() re-spells the cursor at the block
 * it changes sign -- so a turn is a change of slope in the waveform, never a
 * step in it.
 */
#define ST_SCR_PEAK_Q16       (2u * ST_RS_ONE)
#define ST_SCR_SUSTAIN_Q16    (ST_RS_ONE + ST_RS_ONE / 2u)
#define ST_SCR_DRAG_Q16       ((3u * ST_RS_ONE) / 4u)
#define ST_SCR_DECAY_SHIFT    3
#define ST_SCR_SLEW_Q16       (ST_RS_ONE)
#define ST_SCR_SCRUB_SLEW_Q16 (ST_RS_ONE / 32u)
/* The slowest the governor may hold a moving tape to: 16 frames a block.
 * Never zero, so a hand pushing at tape that is not arriving still reaches
 * it, and the transport's own starvation policy still gets to decide. */
#define ST_SCR_CRAWL_Q16      (ST_RS_ONE / 16u)
/* "No constraint": what a caller with nothing to measure passes. */
#define ST_SCR_CAP_FREE       UINT32_MAX

/*
 * ---- THE SHUTTLE'S CEILING (st80; st79's is replaced) ----------------------
 *
 * A SUSTAINED SHUTTLE IS THE ONE PLACE THE HAND ASKS STORAGE FOR MORE THAN
 * PLAYBACK DOES, FOR AS LONG AS IT LIKES. A stroke is a throw out of tape
 * already in memory. A scrub at ST_SCR_SUSTAIN_Q16 reads half as much again as
 * playing does, continuously, through a read-ahead of a few tens of
 * milliseconds -- and the only thing between that request and the end of
 * memory is the governor, which is right about each block and is not a speed
 * control: when it caps, the fast slew throws the tape DOWN to the cap in one
 * block, and the gentle one lets it climb back a thirty-second of the song's
 * speed at a time. Every intervention is a drop and a ramp.
 *
 * So the speed a held rocker produces is st73's steady 1.5x ONLY while
 * storage can supply 1.5x with something to spare. The gates' storage model,
 * swept (tests/test_scratch_gate.c, "the shuttle holds one speed"), shows
 * what happens otherwise, in st73's code and every build since:
 *
 *   NOT ENOUGH, ALL THE TIME   the streamer a few percent short of what
 *       1.5x needs: 1.41 1.44 1.47 1.23 0.41, over and over. A swing between
 *       0.4x and 1.5x every batch for as long as the button is down.
 *   ENOUGH, BUT NOT JUST NOW   storage that does supply 1.5x, and one block
 *       in which the streamer does not get the CPU (a slow read, a burst of
 *       control work): 1.5x is thrown to 0.49x and spends a sixth of a
 *       second climbing back. At 1.5x there is nothing in hand to absorb it.
 *
 * st79 put a ceiling over the scrub that came down when storage refused and
 * WENT BACK UP when it thought it could. In the model that turned the first
 * into a slower wander -- the tape sagging and recovering over a 20 to 45%
 * range for as long as it was held -- and did nothing about the second.
 * Hardware said so: "accelerating and decelerating unpredictably despite
 * constant physical input".
 *
 * WHAT THIS DOES. One held shuttle in one direction has a ceiling, and
 * WITHIN THAT HOLD THE CEILING ONLY EVER COMES DOWN -- and only for ONE
 * reason, a shortage that does not stop (ST_SCR_SH_RUN windows running). A speed that can only fall, and has
 * a floor, settles; one that may also rise can hunt, and st79's did. What it
 * comes down ON is what the tape actually did, measured a window
 * (ST_SCR_SH_WIN blocks) at a time once it has reached its ceiling:
 *
 *   SHORT   a window whose mean speed is more than 1/128 under the ceiling,
 *           or in which the tape was at any moment more than 5/256 under it
 *           -- AND in which storage pushed it down afresh. A window the tape
 *           spends only climbing back out of an earlier hole is that hole's
 *           tail, not a second one, and counts for nothing either way.
 *           st73's own shuttle is never short: its easings are exactly
 *           1/64 deep and average out at 1/256.
 *
 *   ARRIVING is not measured at all. For ST_SCR_SH_GRACE blocks after the
 *           tape first gets to its ceiling the ring is still being
 *           re-centred for the new direction: turning from a forward scrub
 *           straight into a backward one, st73 is capped deep twice in nine
 *           blocks and then runs at the limit untouched. So does this,
 *           sample for sample.
 *   ONE short window, or TWO running, is a HICCUP: a slow read, a burst of
 *           control work. On the storage model a single hole of 5 to 21 ms
 *           in the streamer's time makes one short window or two in a row
 *           -- the throw, and the ring finding its place again as the tape
 *           arrives back -- and never three (tests/test_scratch_gate.c).
 *           It is let pass, every time, however many there are in a hold
 *           (st81, below).
 *   ST_SCR_SH_RUN IN A ROW -- twice what any one hiccup makes -- is storage
 *           not supplying what is asked. The tape cannot have used more
 *           than it was given, so the mean of the last of them IS what
 *           storage supplies; the ceiling goes to 7/8 of that. An eighth,
 *           because that is what the governor wants in hand: it will not
 *           let the tape nearer the end of memory than a block and a half,
 *           and a batch takes four or five blocks to read, so a tape asked
 *           for everything storage supplies is still pushed back every
 *           batch. (st80 took a sixteenth and then found the rest a
 *           sixteenth at a time, with the rule st81 removed.) And never to
 *           ST_SCR_CEIL_FLOOR_Q16 or under it, which is still faster than
 *           the song plays.
 *
 *   THE SONG'S OWN ENDS are not storage. The governor eases a shuttle into
 *           the first and last frame exactly as it eases it into the end
 *           of memory; the caller says which it is (st_scr_xport_edge()),
 *           and blocks spent there are not measured at all.
 *
 * After any of those the tape is given time to arrive at its new ceiling
 * before it is measured again, so the step itself is never counted.
 *
 * st81: A HICCUP COSTS NOTHING, AND NOTHING IS REMEMBERED. st80 did two
 * more things, and hardware showed what they add up to: "forward shuttle
 * works as intended for approximately 15 seconds after power-on ... then
 * begins fluctuating in speed and eventually loses its fast-forward
 * functionality. Subsequent forward shuttle attempts do not restore the
 * intended behavior. Power cycling temporarily restores [it], but the problem
 * returns."
 *
 *   IT TOOK TWO SHORT WINDOWS RUNNING FOR A SHORTAGE -- which is what one
 *   hiccup looks like -- AND A SIXTEENTH OR AN EIGHTH OFF THE CEILING FOR
 *   EVERY LATER SHORT WINDOW IN A HOLD, "until nothing reaches the tape". But something always
 *   does: this device's own measured worst read is 16.1 ms
 *   (ST_LAT_READ_WORST_US) and a shuttle at 1.5x has 2.6 ms in hand. A
 *   hiccup storage cannot hide every 2.5 s -- two blocks of nothing, in the
 *   gates' storage model -- walked st80's ceiling 1.50, 1.31, 1.15, 1.00,
 *   0.94 in sixteen seconds. That is a ratchet, not a regulator: each step
 *   is paid for a hiccup that the step does nothing to prevent.
 *
 *   AND IT KEPT WHAT IT HAD LEARNED -- for the next hold, for the other
 *   direction, across stop and play, until the power went off. So the loss
 *   was permanent, and it was one number for both directions: at 0.94x a
 *   forward shuttle is slower than the song and is no fast-forward at all,
 *   while a backward one at the same 0.94x is still a tape running
 *   backward. The same state, heard as one direction failing.
 *
 * Both are gone. The ceiling belongs to ONE HOLD: every hold starts from
 * ST_SCR_SUSTAIN_Q16, in either direction, whatever any earlier one did, and
 * nothing a hold sees outlives it. Within a hold only a shortage that does
 * not stop lowers it, to what storage is measured to supply; a hiccup is
 * what it was in st73 -- the governor's one drop and climb back to the SAME
 * speed -- and the ceiling does not move. Nothing here can take a shuttle to
 * the song's own speed or below.
 *
 * WHAT IT DOES NOT TOUCH. With storage that keeps up, no window is ever
 * short, the ceiling is ST_SCR_SUSTAIN_Q16 from the first block to the last
 * and the shuttle is st73's block for block -- the render gate compares the
 * audio. A stroke has no ceiling at all. The governor still has the last
 * word on every block: the ceiling only ever asks for LESS.
 *
 * WHAT IT COSTS. A shuttle on a device that cannot supply 1.5x is shaken for
 * about three quarters of a second -- the time it takes to tell a shortage from an arrival
 * -- before it settles, on every hold now and not only the first; and the
 * speed it settles at is whatever the device can hold, which is not 1.5x.
 * Both are the device's to report, by direction: "STSCR2 ... cf= cb=".
 */
#define ST_SCR_SH_WIN         24u                    /* blocks per window: 128 ms    */
#define ST_SCR_SH_GRACE       24u                    /* after arriving: not measured */
#define ST_SCR_SH_ARRIVE_MAX  64u                    /* ...arrived by now regardless */
#define ST_SCR_SH_NEAR_SHIFT  5                      /* arrived: within 1/32 of it   */
#define ST_SCR_SH_MEAN_SHIFT  7                      /* short: mean 1/128 under      */
#define ST_SCR_SH_MARGIN_SHIFT 3                     /* settle 1/8 under the supply  */
#define ST_SCR_SH_RUN         4u                     /* short windows running: a shortage */
/* st81: a shuttle is never asked to go slower than this -- a sixteenth over
 * the song's own speed. Under it there is no fast-forward to protect. */
#define ST_SCR_CEIL_FLOOR_Q16 (ST_RS_ONE + ST_RS_ONE / 16u)
_Static_assert(ST_SCR_CEIL_FLOOR_Q16 > ST_RS_ONE &&
	       ST_SCR_CEIL_FLOOR_Q16 < ST_SCR_SUSTAIN_Q16,
	       "a shuttle's ceiling stays above the song's own speed");
_Static_assert(ST_SCR_SH_WIN % 4u == 0u && ST_SCR_SH_WIN <= 255u,
	       "a window is a whole number of st73's four-block easings");

_Static_assert(ST_SCR_PEAK_Q16 <= ST_RS_RATE_MAX,
	       "a stroke may not ask the resampler for more than it can do");
_Static_assert(ST_SCR_DRAG_Q16 < ST_SCR_SUSTAIN_Q16 &&
	       ST_SCR_SUSTAIN_Q16 <= ST_SCR_PEAK_Q16,
	       "drag < sustain <= peak");
_Static_assert(ST_SCR_DRAG_Q16 != ST_RS_ONE && ST_SCR_PEAK_Q16 != ST_RS_ONE &&
	       ST_SCR_SUSTAIN_Q16 != ST_RS_ONE,
	       "no speed under the hand is the song's own: that was st72's "
	       "forward defect");

typedef struct {
	bool     active;      /* the hand owns this block's rate */
	int32_t  v_q16;       /* the signed velocity, this block */
	int32_t  target_q16;  /* what it is heading for */
	uint32_t stroke_q16;  /* the current stroke's speed, falling to drag */
	int8_t   dir;         /* the direction last commanded */
	uint8_t  seq;         /* the stroke it belonged to */
	bool     governed;    /* this block: the runway lowered the target */
	bool     struck;      /* this block: a new stroke began */
	/* st80: the shuttle's ceiling. Meaningful only while ceil_dir != 0;
	 * st81: nothing of it outlives the hold it belongs to. */
	uint32_t ceil_q16;    /* the most this hold asks for; it only comes down */
	uint32_t win_sum;     /* this window: the tape's speeds, summed */
	uint32_t win_min;     /* ... and the slowest of them */
	uint32_t v_last;      /* the speed it had on the block before */
	uint8_t  win_n;       /* blocks in this window */
	uint8_t  win_hits;    /* ...on which storage pushed the tape down (saturating) */
	uint8_t  arrive_n;    /* blocks spent getting to the ceiling */
	uint8_t  grace_n;     /* blocks left before a tape that has arrived is measured */
	uint8_t  shorts;      /* short windows this hold (saturating) */
	int8_t   ceil_dir;    /* the direction it belongs to; 0 = no shuttle */
	bool     arrived;     /* the tape has reached its ceiling: measure it */
	uint8_t  short_run;   /* short windows running, not counting a hole's tail */
	bool     ceil_dropped; /* this block: the ceiling came down */
	bool     win_short;   /* this block: a window closed, and it was short */
	bool     song_edge;   /* the NEXT block: the edge in front is the song's own
			       * (st_scr_xport_edge()); taken and cleared by it */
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
 * only while the tape is already moving the scrub's way at drag speed or
 * better and has further to climb. Everything else -- a throw, a brake, a
 * turn, the release, and the governor pulling a scrub DOWN -- is the fast
 * one.
 */
static inline int32_t st_scr_step(int32_t v, int32_t t, bool scrub)
{
	int32_t slew = (int32_t)ST_SCR_SLEW_Q16;
	int32_t d = t - v;

	if (scrub) {
		const int32_t g = (int32_t)ST_SCR_DRAG_Q16;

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
 * HOW FAR UNDER ITS CEILING IS "PUSHED DOWN". st73's governor, keeping up,
 * eases the tape by exactly 1/64 one block in four (the cap of a ring a batch
 * deep, aged); that is the shuttle everyone accepted and it is not to be
 * taken for anything. A quarter as much again is.
 */
static inline uint32_t st_scr_sh_dip(uint32_t ceil_q16)
{
	return (ceil_q16 >> 6) + (ceil_q16 >> 8);
}

/* A hold has ended. st81: IT LEAVES NOTHING FOR THE NEXT ONE. */
static inline void st_scr_ceiling_end(st_scr_xport_t *x)
{
	x->ceil_dir = 0;
}

/*
 * st80: the shuttle's ceiling for this block (THE SHUTTLE'S CEILING, above).
 * `v_q16` is the velocity the tape HAS -- the last block's -- which is what
 * there is to measure; `cap` is not consulted: what storage allowed is
 * already in what the tape did. Returns the most a scrub may ask for.
 */
static inline uint32_t st_scr_ceiling(st_scr_xport_t *x, bool scrub, int dir, int32_t v_q16,
				      bool song_edge)
{
	uint32_t vmag;

	x->ceil_dropped = false;
	x->win_short    = false;
	if (!scrub) {
		st_scr_ceiling_end(x);
		return ST_SCR_SUSTAIN_Q16;
	}
	if ((int)x->ceil_dir != dir) {
		st_scr_ceiling_end(x);                 /* a turn ends the other one */
		x->ceil_dir   = (int8_t)dir;
		/* st81: every hold, either way, from the top */
		x->ceil_q16   = ST_SCR_SUSTAIN_Q16;
		x->win_n      = 0u;
		x->win_sum    = 0u;
		x->win_min    = UINT32_MAX;
		x->arrive_n   = 0u;
		x->grace_n    = (uint8_t)ST_SCR_SH_GRACE;
		x->v_last     = 0u;
		x->win_hits   = 0u;
		x->shorts     = 0u;
		x->arrived    = false;
		x->short_run  = 0u;
	}
	/* The speed the tape has, in the direction it is being taken. Still
	 * turning counts as none. */
	if (dir > 0) {
		vmag = (v_q16 > 0) ? (uint32_t)v_q16 : 0u;
	} else {
		vmag = (v_q16 < 0) ? (uint32_t)(-v_q16) : 0u;
	}

	if (song_edge) {
		/* THE END OF THE SONG IS NOT A SHORTAGE. The governor is easing
		 * the tape into the first or last frame; whatever this window
		 * had seen is put down, and nothing is concluded from it. */
		x->win_n      = 0u;
		x->win_hits   = 0u;
		x->win_sum    = 0u;
		x->win_min    = UINT32_MAX;
		x->short_run  = 0u;
		x->v_last     = vmag;
		return x->ceil_q16;
	}
	if (!x->arrived) {
		/* GETTING THERE IS NOT MEASURED: the climb from the drag, or
		 * the fall to a ceiling just lowered. It has got there on the
		 * block the tape is within 1/32 of its ceiling -- or the block
		 * storage first pushes it back down on the way, which is as
		 * far as it is going to get; or, failing both, after
		 * ST_SCR_SH_ARRIVE_MAX blocks. */
		if (vmag + (x->ceil_q16 >> ST_SCR_SH_NEAR_SHIFT) >= x->ceil_q16 ||
		    vmag + st_scr_sh_dip(x->ceil_q16) < x->v_last ||
		    ++x->arrive_n >= ST_SCR_SH_ARRIVE_MAX) {
			x->arrived = true;
			x->win_n    = 0u;
			x->win_hits = 0u;
			x->win_sum  = 0u;
			x->win_min  = UINT32_MAX;
		}
		x->v_last = vmag;
		return x->ceil_q16;
	}
	if (x->grace_n != 0u) {
		/* ...NOR IS HAVING JUST ARRIVED, the first time in a hold. */
		x->grace_n--;
		x->v_last = vmag;
		return x->ceil_q16;
	}

	x->win_sum += vmag;
	if (vmag < x->win_min) {
		x->win_min = vmag;
	}
	/* PUSHED DOWN AFRESH: slower than the block before by more than the
	 * easing st73 makes of its own accord. Climbing back is not this. */
	if (vmag + st_scr_sh_dip(x->ceil_q16) < x->v_last && x->win_hits != UINT8_MAX) {
		x->win_hits++;
	}
	x->v_last = vmag;
	if (++x->win_n >= ST_SCR_SH_WIN) {
		const uint32_t mean = x->win_sum / ST_SCR_SH_WIN;
		const bool under =
			mean + (x->ceil_q16 >> ST_SCR_SH_MEAN_SHIFT) < x->ceil_q16 ||
			x->win_min + st_scr_sh_dip(x->ceil_q16) < x->ceil_q16;
		const bool is_short = under && x->win_hits != 0u;
		uint32_t to = 0u;

		x->win_short = is_short;
		if (is_short) {
			/* st81: ONE, OR TWO RUNNING, IS A HICCUP -- the first in a
			 * hold or the fiftieth. The governor has already dealt
			 * with it and the tape is on its way back to the speed it
			 * had; the ceiling stays where it is. */
			if (x->short_run != UINT8_MAX) {
				x->short_run++;
			}
			if (x->short_run >= ST_SCR_SH_RUN) {
				/* ...AND THIS MANY IS WHAT STORAGE SUPPLIES. An
				 * eighth under it. */
				to = mean - (mean >> ST_SCR_SH_MARGIN_SHIFT);
			}
			if (x->shorts != UINT8_MAX) {
				x->shorts++;
			}
		} else if (!under) {
			/* (a window that is only the tail of an earlier hole --
			 * under, but not pushed down afresh -- says nothing about
			 * the one after it, and leaves the count as it is) */
			x->short_run = 0u;
		}
		if (to != 0u) {
			if (to < ST_SCR_CEIL_FLOOR_Q16) {
				to = ST_SCR_CEIL_FLOOR_Q16;
			}
			if (to < x->ceil_q16) {
				/* DOWN, and never back up while this hold lasts. */
				x->ceil_q16     = to;
				x->ceil_dropped = true;
			}
			/* ...and the tape is given time to get there before
			 * it is measured again. */
			x->arrived   = false;
			x->arrive_n  = 0u;
			x->short_run = 0u;
		}
		x->win_n    = 0u;
		x->win_hits = 0u;
		x->win_sum  = 0u;
		x->win_min  = UINT32_MAX;
	}
	return x->ceil_q16;
}

/* BEFORE st_scr_xport_block(), every block: is the edge the governor's cap
 * was taken from the song's own first or last frame (st_transport.h,
 * st_xport_edge_is_song())? A caller with nothing to say need not call it:
 * the answer is taken, and cleared, by the block it was given for. */
static inline void st_scr_xport_edge(st_scr_xport_t *x, bool song_edge)
{
	x->song_edge = song_edge;
}

/* THE TRANSPORT HAS STOPPED EXISTING UNDER THE HAND (main.c's
 * stem_scratch_abort()): the session is dropped. st80 kept what the shuttle
 * had learned across this; st81 has nothing to keep, and this is
 * st_scr_xport_reset() under the name its caller knows it by. */
static inline void st_scr_xport_rest(st_scr_xport_t *x)
{
	st_scr_xport_reset(x);
}

/*
 * ONCE PER AUDIO BLOCK. `cmd` is the control thread's word; `normal_q16` the
 * rate the transport would run this block at with no hand on it; `cap_q16`
 * the fastest storage lets the tape move this block in the commanded
 * direction (st_xport_gov_cap()), or ST_SCR_CAP_FREE.
 *
 * Returns true while the hand owns the rate, with the block's signed velocity
 * in x->v_q16. Returns false otherwise -- and then nothing about the block
 * differs from a build without this file.
 *
 *   ENGAGE    the velocity starts from `normal_q16`: whatever the tape was
 *             doing. No step, no seek, nothing restarted.
 *   RELEASE   the target becomes `normal_q16` again, and the hand lets go on
 *             the block the velocity gets there. The position is wherever
 *             the hand left it; nothing catches up and nothing snaps.
 */
static inline bool st_scr_xport_block(st_scr_xport_t *x, uint32_t cmd,
				       uint32_t normal_q16, uint32_t cap_q16)
{
	const bool on = (cmd & ST_SCR_CMD_ON) != 0u;
	const int dir = st_scr_cmd_dir(cmd);
	const uint8_t seq = (uint8_t)((cmd & ST_SCR_CMD_SEQ_MASK) >> ST_SCR_CMD_SEQ_SHIFT);
	const bool scrub = on && dir != 0 && (cmd & ST_SCR_CMD_SCRUB) != 0u;
	/* st80: said for THIS block (st_scr_xport_edge()), and for no other */
	const bool song_edge = x->song_edge;
	int32_t target, free_target, d;
	uint32_t want, mag;

	x->song_edge = false;
	x->governed = false;
	x->struck   = false;
	if (!x->active) {
		if (!on) {
			return false;
		}
		x->active     = true;
		x->v_q16      = (int32_t)normal_q16;
		x->stroke_q16 = ST_SCR_DRAG_Q16;
		x->dir        = 0;
		x->seq        = (uint8_t)(seq - 1u);   /* the first press is a stroke */
	}

	if (!on) {
		target = free_target = (int32_t)normal_q16;
		x->dir = 0;
		(void)st_scr_ceiling(x, false, 0, 0, false);
	} else if (dir == 0) {
		target = free_target = 0;
		x->dir = 0;
		x->stroke_q16 = ST_SCR_DRAG_Q16;
		(void)st_scr_ceiling(x, false, 0, 0, false);
	} else {
		const uint32_t cap = (cap_q16 < ST_SCR_CRAWL_Q16) ? ST_SCR_CRAWL_Q16
								    : cap_q16;
		/* st80: what a shuttle asks for. SUSTAIN unless storage has
		 * shown, in THIS hold, that it cannot be held. */
		const uint32_t ceil = st_scr_ceiling(x, scrub, dir, x->v_q16, song_edge);

		/* A NEW STROKE: a direction that was not being commanded, or
		 * the same direction pressed again. */
		if (dir != (int)x->dir || seq != x->seq) {
			x->stroke_q16 = ST_SCR_PEAK_Q16;
			x->struck = true;
		}
		x->dir = (int8_t)dir;
		x->seq = seq;

		want = scrub ? ST_SCR_SUSTAIN_Q16 : x->stroke_q16;
		mag = scrub ? ceil : want;
		if (mag > cap) {
			mag = cap;
		}
		target = (dir > 0) ? (int32_t)mag : -(int32_t)mag;
		/* What the HAND asked for, ceiling or no ceiling: a block held
		 * under it by either is a block storage decided. */
		free_target = (dir > 0) ? (int32_t)want : -(int32_t)want;
	}
	x->target_q16 = target;

	/* What the block would have been with nothing in the way, and what
	 * it is. GOVERNED means storage made it a different one: a cap above
	 * what the slew allows this block changed nothing. */
	d = st_scr_step(x->v_q16, target, scrub);
	x->governed = (d != st_scr_step(x->v_q16, free_target, scrub));
	x->v_q16 += d;

	/* THE STROKE RUNS DOWN FROM THE BLOCK THE TAPE REACHES IT. While the
	 * slew is still bringing the tape up to the throw, the throw waits at
	 * its height -- so a stroke's peak is the peak, from rest in two
	 * blocks, not whatever was left of it by the time the tape arrived.
	 * A tape held under the stroke by the governor has arrived too: the
	 * stroke runs down behind the cap, which lowers it and does not
	 * postpone it. */
	if (on && dir != 0 && !scrub && x->v_q16 == target) {
		x->stroke_q16 -= (x->stroke_q16 - ST_SCR_DRAG_Q16) >> ST_SCR_DECAY_SHIFT;
	}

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
	/* st79, st80: the shuttle's ceiling (st_scr_ceiling()) */
	uint32_t ceil_q16;       /* where it stood on the last scrubbed block     */
	uint32_t ceil_min_q16;   /* the lowest storage has ever put it            */
	uint32_t ceil_drops;     /* times storage lowered it                      */
	uint32_t scrub_vmin_q16; /* slowest block of a scrub once it had reached
				  * its ceiling: with ceil_min, how steady it was  */
	/* st81, per direction: [0] forward, [1] backward. The report that led
	 * to st81 was of ONE direction failing; these say which side of the
	 * tape a shortage is on, and whether there is one. */
	uint32_t hold_ceil_min_q16[2];  /* lowest ceiling a hold that way has had;
					 * 0 = never shuttled that way           */
	uint32_t scrub_dir_blocks[2];   /* blocks under a scrub command that way  */
	uint32_t scrub_dir_gov[2];      /* ...on which storage held the tape under
					 * what was asked of it                   */
	uint32_t scrub_dir_vmin_q16[2]; /* slowest block of a shuttle that way,
					 * once it had reached its ceiling        */
	uint32_t short_windows;  /* measured windows that were short              */
	uint32_t scrub_breaks;   /* times the scrub command went away with the
				  * session still open: the ROCKER'S side of a
				  * shuttle that will not hold                    */
} st_scr_diag_t;

#endif /* STEMTAPE_PLAYER_SCRATCH_H_ */
