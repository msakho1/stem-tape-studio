/*
 * st_scratch.h -- MASTER SCRATCH: a hand on the tape (st72).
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
 * no analogue hand speed and none is invented: the gesture is a DIRECTION
 * and a DURATION. Speed comes from what the tape was doing (the song's own
 * rate, pitch included) and from how long one direction has been held.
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
 * One direction held this long, unbroken, becomes SCRUB. A change of
 * direction or the rocker coming to rest starts the count again, so
 * alternating -- scratching -- can never turn into a scrub however long it
 * goes on.
 */
#define ST_SCR_SCRUB_HOLD_MS 4000u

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

	memset(out, 0, sizeof(*out));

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
	c->prev_fn = in->function_down;
}

/* ---- the command word, control thread -> audio thread ----------------- */
#define ST_SCR_CMD_ON    0x1u
#define ST_SCR_CMD_FWD   0x2u
#define ST_SCR_CMD_BACK  0x4u
#define ST_SCR_CMD_SCRUB 0x8u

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
	return w;
}

/* ====================================================================== */
/* ---- THE VELOCITY (audio thread) -------------------------------------- */
/* ====================================================================== */

/*
 * THE ENVELOPE. All Q16, 65536 = the tape's nominal speed.
 *
 *   SCRATCH   +/- the speed the song is playing at (its pitch, its slow
 *             mode) -- the hand moves the tape as fast as the tape was
 *             moving. Forward under the hand is therefore the song as it
 *             was; pitch is not applied a second time, and it is not
 *             touched: it is simply what the transport returns to.
 *   SCRUB     +/- `ceil_q16`, the fastest the tape may be read at all.
 *   AT REST   0. Exactly 0: the tape does not creep.
 *
 * `ceil_q16` IS THE STORAGE CEILING, NOT A MUSICAL CHOICE. st_pitch.h derives
 * the top of the pitch range from what the eMMC read path sustains, and that
 * figure -- +2.5 semitones, 1.1554x -- is the fastest this transport has been
 * validated at on hardware. The request for st72 suggested up to 2x for the
 * scrub "subject to demonstrated storage feasibility". It is not feasible:
 * four stems at 2x need four 3-sector reads every 15.9 ms, 92% of wall time
 * on the measured read cost, before the audio thread has rendered anything.
 * So the scrub is the ceiling the pitch control already has, the caller
 * passes that same constant, and nothing here can exceed it.
 *
 * THE SLEW. The velocity moves towards its target by at most
 * ST_SCR_SLEW_Q16 per audio block (5.333 ms): nominal speed to a standstill
 * in two blocks, a full reversal in four. It is what makes a turn click-free
 * -- the velocity passes THROUGH zero, the position never jumps -- and, not
 * incidentally, it is the time storage has to fetch the batch on the other
 * side of the head. The climb from scratch speed into scrub is gentler
 * (ST_SCR_SCRUB_SLEW_Q16), so it is heard as the tape speeding up rather
 * than as a step.
 */
#define ST_SCR_SLEW_Q16       (ST_RS_ONE / 2u)
#define ST_SCR_SCRUB_SLEW_Q16 (ST_RS_ONE / 64u)

typedef struct {
	bool    active;      /* the hand owns this block's rate */
	int32_t v_q16;       /* the signed velocity, this block */
	int32_t target_q16;  /* what it is heading for (diagnostic) */
} st_scr_xport_t;

static inline void st_scr_xport_reset(st_scr_xport_t *x)
{
	x->active     = false;
	x->v_q16      = 0;
	x->target_q16 = 0;
}

/*
 * ONCE PER AUDIO BLOCK. `cmd` is the control thread's word; `scratch_q16` is
 * the song's own rate (pitch and slow mode, no start/stop envelope);
 * `ceil_q16` the storage ceiling; `normal_q16` the rate the transport would
 * run this block at with no hand on it.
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
				       uint32_t scratch_q16, uint32_t ceil_q16,
				       uint32_t normal_q16)
{
	const bool on = (cmd & ST_SCR_CMD_ON) != 0u;
	int32_t target, slew, d;

	if (!x->active) {
		if (!on) {
			return false;
		}
		x->active = true;
		x->v_q16  = (int32_t)normal_q16;
	}

	if (scratch_q16 > ceil_q16) {
		scratch_q16 = ceil_q16;
	}
	if (on) {
		const int32_t mag = (int32_t)((cmd & ST_SCR_CMD_SCRUB) ? ceil_q16
								       : scratch_q16);

		target = (cmd & ST_SCR_CMD_FWD) ? mag
		       : (cmd & ST_SCR_CMD_BACK) ? -mag : 0;
	} else {
		target = (int32_t)normal_q16;
	}
	x->target_q16 = target;

	/* The gentle slew applies only to the part of the climb that lies
	 * ABOVE scratch speed, in the direction already being travelled. */
	slew = (int32_t)ST_SCR_SLEW_Q16;
	if (on && (cmd & ST_SCR_CMD_SCRUB) != 0u) {
		const int32_t s = (int32_t)scratch_q16;

		if ((target > 0 && x->v_q16 >= s) || (target < 0 && x->v_q16 <= -s)) {
			slew = (int32_t)ST_SCR_SCRUB_SLEW_Q16;
		}
	}
	d = target - x->v_q16;
	if (d > slew) {
		d = slew;
	} else if (d < -slew) {
		d = -slew;
	}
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
} st_scr_diag_t;

#endif /* STEMTAPE_PLAYER_SCRATCH_H_ */
