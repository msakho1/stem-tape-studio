/*
 * st_stem_scr.h -- INDEPENDENT STEM SCRATCH: a hand on ONE record (st77).
 *
 * PURE: no Zephyr, no ADC, no clock of its own, no allocation. main.c and the
 * host gate include this same file.
 *
 * ======================================================================
 * WHAT IT IS
 * ======================================================================
 * FUNCTION held and ONE stem's fader moved: that stem's playhead follows the
 * fader -- up is forward, down is backward, still is still -- while the
 * other three play on as one tape. FUNCTION up: the stem is back with them.
 *
 * Master scratch (st_scratch.h, FUNCTION + rocker) is not touched and not
 * consulted. It OUTRANKS this: while a master session is live no stem is
 * detached, and one that was is let go.
 *
 * ======================================================================
 * THE DESIGN, AND WHY IT IS THIS ONE
 * ======================================================================
 * THE SCRATCHED STEM NEVER LEAVES THE TRANSPORT. Its stream stays an ordinary
 * member of the group: it keeps the master's position and the master's
 * fraction, block after block, through loop wraps, pitch and turns, exactly
 * as a stem whose storage is late already does (st_transport.h's "silent but
 * still moving with the master"). What changes is only that the transport is
 * told not to wait for it, and that its place in the mix is taken by a
 * VOICE -- a second, small playhead that reads the same stem's ring wherever
 * the fader has taken it.
 *
 * So there is nothing to resynchronise. When FUNCTION comes up the voice
 * stops, the ring is asked for the master's sector again, and on the run it
 * arrives the stem is simply audible: at the master's frame and fraction,
 * because it never had any other. No seek, no fraction copied, and nothing
 * about the other three stems is so much as read. That is the whole reason
 * for the design: st55's isolated scratch moved real heads and stranded them.
 *
 * ONE VOICE. One stem is detached at a time. A second fader that takes over
 * lets the first stem go first.
 *
 * ======================================================================
 * st55, AND WHAT STANDS IN ITS PLACE (docs/postmortems/2026-09-scratch-series)
 * ======================================================================
 *   2.3  all four faders polled every pass under FUNCTION: 14-16 conversions.
 *            -> NOT ONE CONVERSION IS ADDED. Under FUNCTION the pass already
 *               reads one fader, for the power governor (st71). This file is
 *               handed that one reading and may only say WHICH fader the
 *               next pass reads.
 *   2.4  that traffic produced phantom Track presses on the shared rail.
 *            -> same: the rail sees what it saw in st76.
 *   2.7a two counts of jitter on one pass armed a stem.
 *            -> a DISTANCE gate, not a speed gate: ST_SSCR_ARM_COUNTS from
 *               where the fader stood when FUNCTION went down, on two
 *               consecutive readings of that fader.
 *   2.7b a starved head was left behind for good.
 *            -> no head is moved. See above.
 *   2.9  a boundary rule made for reverse restarted the song.
 *            -> the voice CLAMPS at the song's ends and at a loop's, and
 *               never touches a stream.
 *   2.1  the gesture reset the power timer's state.
 *            -> the power service is handed nothing by this file but the
 *               ORDER its one reading a pass goes round the faders in.
 *               Whatever the order, faders at rest read as at rest: a
 *               fader held still for 5.000 s under FUNCTION powers the
 *               device off, with a stem under the hand or not, exactly as
 *               a resting master-scratch hand does. (What does change: the
 *               owner is read every pass, so the service's 16 counts
 *               between readings is a faster hand than it was at one
 *               reading in four -- about a quarter of the record's speed.
 *               A drag slower than that does not hold the power clock.)
 *
 * THE FADER RAIL'S NOISE IS STILL UNMEASURED (postmortem M3). The thresholds
 * below are set against the one bound hardware has validated: the power
 * governor's 16 counts between consecutive readings of a resting fader,
 * which every 5.000 s power-off since st71 has depended on. `noise_max`
 * records what the rail actually does on the device ("STSSC").
 */

#ifndef STEMTAPE_PLAYER_STEM_SCR_H_
#define STEMTAPE_PLAYER_STEM_SCR_H_

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "st_planar.h"
#include "st_sector_v11.h"
#include "st_stem_bufmbox.h"
#include "st_stem_stream.h"

#define ST_SSCR_STEMS 4u
#define ST_SSCR_NONE  (-1)

/* ====================================================================== */
/* ---- THE GESTURE (control thread) ------------------------------------ */
/* ====================================================================== */

/*
 * TUNING CONSTANTS, all in ADC counts of a ~3700-count fader.
 *
 *   ARM      how far a fader must have travelled from where it stood when
 *            FUNCTION went down before it owns its stem: 3x the governor's
 *            validated per-sample bound, 1.3% of the travel.
 *   HYST     backlash on the owner's reading: jitter inside it moves
 *            nothing, a hand moving through it loses HYST once per reversal.
 *   PICKUP   after release the stem's volume is held where it was until the
 *            fader comes back within this of it (Q8 volume steps: 3 of 256,
 *            about 43 counts), or crosses it.
 */
#define ST_SSCR_ARM_COUNTS     48
#define ST_SSCR_HYST_COUNTS    8
#define ST_SSCR_PICKUP_Q8      3
/* WHILE THE OWNER IS MOVING IT IS READ ON EVERY PASS: the record follows the
 * hand reading by reading, with no pass guessed. Once it has been still this
 * long, every other pass looks at one of the other three faders instead --
 * which is also the only time a second fader may take over. */
#define ST_SSCR_SWITCH_STILL_MS 150u

typedef struct {
	bool     prev_fn;
	int8_t   owner;         /* the stem under the hand, or ST_SSCR_NONE */
	int8_t   cand;          /* a fader past the gate once: read it again */
	uint8_t  seq;           /* counts sessions; the audio thread sees a new one */
	uint8_t  pass_n;
	uint8_t  rr_other;
	int16_t  base[ST_SSCR_STEMS];     /* reading when FUNCTION went down; <0 unseeded */
	int16_t  filt;          /* the owner's reading, through the backlash */
	int16_t  filt0;         /* ... as it took ownership */
	uint32_t still_ms0;     /* when the owner last moved */
	/* stems whose volume waits for their fader to come back to it */
	uint8_t  hold_mask;
	int8_t   side[ST_SSCR_STEMS];
	/* what a resting fader's readings actually do: postmortem M3 */
	uint16_t noise_max;
} st_sscr_ctl_t;

typedef struct {
	bool     function_down;
	bool     stem_song;
	bool     playing;
	/* Something else has the hand: a master scratch session or the rocker,
	 * a Track or PLAY button, the Volume rail, a loop or FX gesture that
	 * spent FUNCTION. Nothing arms while it is true and a session ends. */
	bool     blocked;
	uint8_t  reversed_mask;  /* stems playing reversed: never detached */
	int32_t  fader_raw;      /* this pass's ONE fader reading, <0 = none */
	uint8_t  fader_idx;
	uint32_t now_ms;
} st_sscr_in_t;

typedef struct {
	bool    session;        /* a stem is under the hand */
	int8_t  stem;
	int16_t disp;           /* counts travelled since it was taken */
	uint8_t seq;
	/* one-pass edges */
	bool    engaged;
	bool    released;
	bool    switched;
	/* Which fader the next pass is to read, or ST_SSCR_NONE: leave the
	 * round-robin alone. Never a second reading. */
	int8_t  next_fader;
} st_sscr_out_t;

static inline void st_sscr_ctl_reset(st_sscr_ctl_t *c)
{
	uint32_t k;

	memset(c, 0, sizeof(*c));
	c->owner = ST_SSCR_NONE;
	c->cand  = ST_SSCR_NONE;
	for (k = 0u; k < ST_SSCR_STEMS; k++) {
		c->base[k] = -1;
	}
}

static inline void st_sscr_ctl_hold(st_sscr_ctl_t *c, int stem)
{
	/* THE STEM'S VOLUME STAYS WHERE IT WAS. Nothing wrote it while the
	 * fader was the record, and nothing writes it now until the fader is
	 * brought back to it (st_sscr_vol_allow()). Which side of it the fader
	 * is on is learned from the first reading the volume poll takes. */
	if (stem >= 0) {
		c->hold_mask |= (uint8_t)(1u << stem);
		c->side[stem] = 0;
	}
}

static inline void st_sscr_ctl_drop(st_sscr_ctl_t *c, st_sscr_out_t *out)
{
	if (c->owner != ST_SSCR_NONE) {
		st_sscr_ctl_hold(c, c->owner);
		out->released = true;
	}
	c->owner = ST_SSCR_NONE;
	c->cand  = ST_SSCR_NONE;
}

static inline void st_sscr_ctl_take(st_sscr_ctl_t *c, int stem, int32_t raw,
				     uint32_t now_ms)
{
	c->owner     = (int8_t)stem;
	c->cand      = ST_SSCR_NONE;
	c->filt      = (int16_t)raw;
	c->filt0     = (int16_t)raw;
	c->still_ms0 = now_ms;
	c->pass_n    = 0u;
	c->seq++;
}

/* ONCE PER CONTROL PASS, with the pass's one fader reading. */
static inline void st_sscr_ctl_service(st_sscr_ctl_t *c, const st_sscr_in_t *in,
					st_sscr_out_t *out)
{
	const bool can = in->function_down && in->stem_song && in->playing && !in->blocked;
	const bool have = in->fader_raw >= 0 && in->fader_idx < ST_SSCR_STEMS;
	const int idx = (int)in->fader_idx;
	uint32_t k;

	memset(out, 0, sizeof(*out));
	out->stem = ST_SSCR_NONE;
	out->next_fader = ST_SSCR_NONE;

	/* FUNCTION going down forgets every fader: where each one stands NOW
	 * is where its travel is measured from. */
	if (in->function_down && !c->prev_fn) {
		for (k = 0u; k < ST_SSCR_STEMS; k++) {
			c->base[k] = -1;
		}
		c->cand = ST_SSCR_NONE;
	}
	c->prev_fn = in->function_down;

	/* THE EXIT, first. FUNCTION up, the song stopped, something else with
	 * the hand, or the stem reversed under it. */
	if (c->owner != ST_SSCR_NONE &&
	    (!can || (in->reversed_mask & (1u << c->owner)) != 0u)) {
		st_sscr_ctl_drop(c, out);
		/* a new movement is needed to take a stem again */
		for (k = 0u; k < ST_SSCR_STEMS; k++) {
			c->base[k] = -1;
		}
	}
	if (!can) {
		c->cand = ST_SSCR_NONE;
		return;
	}

	if (have) {
		const int32_t raw = in->fader_raw;

		if (c->base[idx] < 0) {
			/* the first reading of a hold is where the fader IS,
			 * never a movement */
			c->base[idx] = (int16_t)raw;
		} else if (idx == (int)c->owner) {
			int32_t f = c->filt;

			if (raw > f + ST_SSCR_HYST_COUNTS) {
				f = raw - ST_SSCR_HYST_COUNTS;
			} else if (raw < f - ST_SSCR_HYST_COUNTS) {
				f = raw + ST_SSCR_HYST_COUNTS;
			}
			if (f != c->filt) {
				c->filt = (int16_t)f;
				c->still_ms0 = in->now_ms;
			}
		} else {
			int32_t d = raw - c->base[idx];
			const int32_t mag = (d < 0) ? -d : d;
			const bool rev = (in->reversed_mask & (1u << idx)) != 0u;

			if (mag < ST_SSCR_ARM_COUNTS || rev) {
				if (!rev && (uint32_t)mag > c->noise_max) {
					c->noise_max = (uint16_t)mag;
				}
				if (c->cand == (int8_t)idx) {
					c->cand = ST_SSCR_NONE;     /* a spike, not a hand */
				}
			} else if (c->cand != (int8_t)idx) {
				c->cand = (int8_t)idx;              /* once: look again */
			} else if (c->owner == ST_SSCR_NONE) {
				st_sscr_ctl_take(c, idx, raw, in->now_ms);
				out->engaged = true;
			} else if ((uint32_t)(in->now_ms - c->still_ms0) >=
				   ST_SSCR_SWITCH_STILL_MS) {
				/* A SECOND HAND, AND THE FIRST ONE STILL: the
				 * first stem is let go, then this one taken. */
				st_sscr_ctl_hold(c, c->owner);
				st_sscr_ctl_take(c, idx, raw, in->now_ms);
				out->switched = true;
			} else {
				/* the owner is still being moved: this fader
				 * has to move again, later, to be heard */
				c->base[idx] = (int16_t)raw;
				c->cand = ST_SSCR_NONE;
			}
		}
	}

	/* ---- which fader the next pass reads --------------------------- */
	if (c->cand != ST_SSCR_NONE) {
		out->next_fader = c->cand;
	} else if (c->owner != ST_SSCR_NONE) {
		c->pass_n++;
		if ((uint32_t)(in->now_ms - c->still_ms0) >= ST_SSCR_SWITCH_STILL_MS &&
		    (c->pass_n & 1u) == 0u) {
			do {
				c->rr_other = (uint8_t)((c->rr_other + 1u) % ST_SSCR_STEMS);
			} while ((int)c->rr_other == (int)c->owner);
			out->next_fader = (int8_t)c->rr_other;
		} else {
			out->next_fader = c->owner;
		}
	}

	if (c->owner != ST_SSCR_NONE) {
		const int32_t d = (int32_t)c->filt - (int32_t)c->filt0;

		out->session = true;
		out->stem    = c->owner;
		out->disp    = (int16_t)d;
		out->seq     = c->seq;
	}
}

/*
 * MAY THIS FADER READING SET ITS STEM'S VOLUME? Asked by the ordinary volume
 * poll, with the volume the reading it has just taken would give (`q_new`,
 * Q8) and the volume the stem has (`q_cur`). A stem that was scratched keeps
 * the volume it had until its fader is brought back to it: within
 * ST_SSCR_PICKUP_Q8 of it, or across it. Compared as volumes, so a fader
 * resting past the end of its range is at its volume, wherever it reads.
 */
static inline bool st_sscr_vol_allow(st_sscr_ctl_t *c, uint32_t idx, int32_t q_new,
				      int32_t q_cur)
{
	const uint8_t bit = (uint8_t)(1u << (idx & 3u));
	int32_t d;
	int8_t s;

	if (idx >= ST_SSCR_STEMS || q_new < 0) {
		return false;
	}
	if ((int)c->owner == (int)idx) {
		return false;                       /* under the hand right now */
	}
	if ((c->hold_mask & bit) == 0u) {
		return true;
	}
	d = q_new - q_cur;
	s = (d > ST_SSCR_PICKUP_Q8) ? (int8_t)1
	    : (d < -ST_SSCR_PICKUP_Q8) ? (int8_t)-1 : (int8_t)0;
	if (s == 0 || (c->side[idx] != 0 && s != c->side[idx])) {
		c->hold_mask &= (uint8_t)~bit;      /* picked up */
		return true;
	}
	c->side[idx] = s;
	return false;
}

/* ---- the command word, control thread -> audio thread ----------------- */
#define ST_SSCR_CMD_ON         0x1u
#define ST_SSCR_CMD_STEM_SHIFT 1
#define ST_SSCR_CMD_STEM_MASK  0x6u
#define ST_SSCR_CMD_SEQ_SHIFT  8
#define ST_SSCR_CMD_SEQ_MASK   0xFF00u
#define ST_SSCR_CMD_DISP_SHIFT 16

static inline uint32_t st_sscr_cmd(const st_sscr_out_t *o)
{
	if (!o->session || o->stem < 0) {
		return 0u;
	}
	return ST_SSCR_CMD_ON |
	       (((uint32_t)o->stem << ST_SSCR_CMD_STEM_SHIFT) & ST_SSCR_CMD_STEM_MASK) |
	       (((uint32_t)o->seq << ST_SSCR_CMD_SEQ_SHIFT) & ST_SSCR_CMD_SEQ_MASK) |
	       ((uint32_t)(uint16_t)o->disp << ST_SSCR_CMD_DISP_SHIFT);
}

/* ====================================================================== */
/* ---- THE VOICE (audio thread) ----------------------------------------- */
/* ====================================================================== */

/*
 * TUNING CONSTANTS. None of them has been heard: they are chosen from
 * arithmetic, and the device is where they are judged.
 *
 *   FRAMES PER COUNT   6.5: the fader's whole travel is half a second of
 *                      tape, so a stroke across a quarter of it in 60 ms is
 *                      about twice the record's own speed.
 *   STEP MAX           512 frames a block: 2x. What one stem's ring can be
 *                      fed at, and master scratch's own peak.
 *   LAG MAX            how far the playhead may be behind the fader. At a
 *                      steady speed the servo below trails by four blocks
 *                      of travel -- 2048 frames at 2x -- so this is that
 *                      and a little. A faster hand slips: the excess is
 *                      given up, and the record is at rest within ~60 ms
 *                      of a hand that stops.
 *
 * THE SERVO. The fader is read every 8-10 ms and an audio block is 5.3 ms,
 * so the playhead cannot simply be put where the fader is: it would move in
 * steps, and a record moved in steps is a buzz at the reading rate. It is
 * driven instead as a mass on a damped spring towards where the fader says
 * it should be -- two equal poles at 0.6 a block:
 *
 *     v += K1 * (target - pos) - K2 * v          K1 = 0.16, K2 = 0.64
 *     pos += v
 *
 * about 10 ms each, 40 ms to 90% of a step, no overshoot from rest. The
 * speed is constant across a block and changes by a bounded amount between
 * blocks; the position is never stepped. What is heard is the stem's own
 * samples, linearly interpolated at that speed.
 */
#define ST_SSCR_FRAMES_PER_COUNT_Q8 1664
#define ST_SSCR_STEP_MAX            512
#define ST_SSCR_LAG_MAX             2560
#define ST_SSCR_BLOCK_FRAMES        256
#define ST_SSCR_K1_Q8               41
#define ST_SSCR_K2_Q8               164
/* Lean the ring the way the hand is going once it is this far ahead, or
 * moving this fast (Q8 frames a block: an eighth of the record's speed).
 * Below both, the ring is left as it is: a hand at rest reads nothing. */
#define ST_SSCR_LEAN_FRAMES         64
#define ST_SSCR_LEAN_V_Q8           (32 * 256)
/* THE RING IS READ IN BATCHES OF THIS MANY SECTORS (main.c asserts it is
 * ST_PL_REFILL_GROUPS): the voice asks for whole batches, as a reversed head
 * and a scratched tape already do (st_xport_want()). */
#define ST_SSCR_BATCH               3u
/* EVERY EDGE IS A RAMP of 256 / ST_SSCR_RAMP_STEP frames (2.7 ms): the voice
 * coming to rest and starting again, the voice let go, the stem coming back. */
#define ST_SSCR_RAMP_STEP           2

typedef struct {
	int8_t   lane;          /* the detached stem, or ST_SSCR_NONE */
	uint8_t  seq;
	uint8_t  rejoin_mask;   /* stems let go, waiting for the master's sector */
	uint8_t  in_mask;       /* stems back with the master, fading in */
	uint32_t pos;           /* the frame under the voice's head */
	uint32_t frac;          /* Q16 */
	int32_t  v_q8;          /* frames a block, Q8 == frames an output frame, Q16 */
	int32_t  step_q16;      /* this block: v_q8, after storage has had its say */
	int32_t  anchor;        /* the frame `disp0` counts are measured from */
	int32_t  disp0;
	int32_t  lo, hi;        /* where the head may stand this block */
	uint32_t request;       /* the sector this stem's ring is asked for */
	/* the one sector held, and the two samples last decoded */
	uint32_t held_sector;
	uint32_t held_slot;
	uint32_t c_idx[2];
	int32_t  c_l[2], c_r[2];
	int32_t  out_l, out_r;  /* the tape under the head, before the gain */
	int16_t  gain;          /* Q8: 256 moving, 0 at rest */
	bool     primed;        /* out_l/out_r are the tape under the head */
	/* the last of a voice that was let go, run down to nothing */
	int8_t   tail_lane;
	int16_t  tail_gain;
	int32_t  tail_l, tail_r;
	int16_t  in_gain[ST_SSCR_STEMS];
	/* this block, for the record */
	bool     capped;        /* storage, not the hand, set the speed */
	bool     missed;        /* a frame the head stood on was not in memory */
} st_sscr_voice_t;

#define ST_SSCR_NO_SECTOR 0xFFFFFFFFu

static inline void st_sscr_voice_reset(st_sscr_voice_t *v)
{
	memset(v, 0, sizeof(*v));
	v->lane = ST_SSCR_NONE;
	v->tail_lane = ST_SSCR_NONE;
	v->held_sector = ST_SSCR_NO_SECTOR;
	v->c_idx[0] = v->c_idx[1] = ST_SSCR_NO_SECTOR;
}

/* Is anything of this file in the mix right now? One test a run. */
static inline bool st_sscr_busy(const st_sscr_voice_t *v)
{
	return v->lane != ST_SSCR_NONE || v->tail_gain > 0 || v->in_mask != 0u;
}

static inline bool st_sscr_lane_active(const st_sscr_voice_t *v, uint32_t k)
{
	return (int)v->lane == (int)k;
}

/* Stems that are not in the mix from their own stream: under the hand, or
 * let go and waiting for the master's sector. */
static inline uint32_t st_sscr_absent(const st_sscr_voice_t *v)
{
	return (uint32_t)v->rejoin_mask |
	       ((v->lane != ST_SSCR_NONE) ? (1u << v->lane) : 0u);
}

static inline void st_sscr_voice_let_go(st_sscr_voice_t *v, st_stem_mbox_t mb[])
{
	if (v->lane != ST_SSCR_NONE) {
		st_stem_mbox_release(&mb[v->lane]);
		v->rejoin_mask |= (uint8_t)(1u << v->lane);
		/* what was sounding runs down; it is not cut */
		v->tail_lane = v->lane;
		v->tail_l    = v->out_l;
		v->tail_r    = v->out_r;
		v->tail_gain = v->gain;
	}
	v->lane = ST_SSCR_NONE;
	v->v_q8 = 0;
	v->step_q16 = 0;
	v->gain = 0;
	v->held_sector = ST_SSCR_NO_SECTOR;
	v->c_idx[0] = v->c_idx[1] = ST_SSCR_NO_SECTOR;
}

/* THE TRANSPORT HAS STOPPED EXISTING (a stop, the song's end, a reload):
 * nothing is under a hand and nothing is waiting to come back. */
static inline void st_sscr_voice_abort(st_sscr_voice_t *v, st_stem_mbox_t mb[])
{
	if (v->lane != ST_SSCR_NONE) {
		st_stem_mbox_release(&mb[v->lane]);
	}
	st_sscr_voice_reset(v);
}

/*
 * A STEM COMING BACK WAITS FOR A LITTLE TAPE, not only for the frame the
 * master is on. Its ring was wherever the hand had it; the read that brings
 * the master's sector back may bring that sector alone, and a stem that
 * rejoined on one sector would be late at the next boundary -- late as an
 * ORDINARY stem, which the transport waits for. So it stays absent, silent
 * and waited for by nobody, until the master's sector and the
 * ST_SSCR_REJOIN_AHEAD after it are in its ring (fewer at the song's end).
 * Usually one read; the gate measures it.
 */
#define ST_SSCR_REJOIN_AHEAD 2u

static inline bool st_sscr_lane_waiting(const st_sscr_voice_t *v, const st_stem_mbox_t *mb,
					 uint32_t k, uint32_t needed, uint32_t sector_count)
{
	uint32_t n;

	if ((v->rejoin_mask & (1u << (k & 3u))) == 0u) {
		return false;
	}
	for (n = 0u; n <= ST_SSCR_REJOIN_AHEAD && needed + n < sector_count; n++) {
		if (!st_stem_mbox_peek(mb, needed + n)) {
			return true;
		}
	}
	return false;
}

/* A stem that was let go has the master's sector again: it is in the mix
 * from this run, faded in. A no-op for every other stem. */
static inline void st_sscr_rejoined(st_sscr_voice_t *v, uint32_t k)
{
	const uint8_t bit = (uint8_t)(1u << (k & 3u));

	if ((v->rejoin_mask & bit) != 0u) {
		v->rejoin_mask &= (uint8_t)~bit;
		v->in_mask |= bit;
		v->in_gain[k & 3u] = 0;
	}
}

/*
 * RESIDENCY, AS THE TRANSPORT IS TO SEE IT (once a run, after each stem's
 * own residency is known).
 *
 *   res_set   for st_xport_settle(): the stem under the hand IS reading its
 *             ring -- through the voice -- so its hold stands.
 *   res_pol   for st_xport_policy() and st_xport_commit(): a stem that is
 *             absent ABSTAINS. It does not make the group wait (it is not
 *             late, it is elsewhere) and it does not keep the group moving
 *             when nothing else is in memory: it counts as resident exactly
 *             when some other ordinary stem is, or when there is no other.
 *
 * With no stem absent both are `resident`, element for element.
 */
static inline void st_sscr_residency(const st_sscr_voice_t *v, const st_stream_t s[],
				      const bool resident[], bool res_set[],
				      bool res_pol[])
{
	const uint32_t absent = st_sscr_absent(v);
	uint32_t k, others = 0u;
	bool any = false;

	for (k = 0u; k < ST_SSCR_STEMS; k++) {
		res_set[k] = resident[k];
		res_pol[k] = resident[k];
		if (!s[k].reverse && (absent & (1u << k)) == 0u) {
			others++;
			any = any || resident[k];
		}
	}
	if (absent == 0u) {
		return;
	}
	for (k = 0u; k < ST_SSCR_STEMS; k++) {
		if ((absent & (1u << k)) == 0u || s[k].reverse) {
			continue;
		}
		res_pol[k] = (others == 0u) || any;
		if (st_sscr_lane_active(v, k)) {
			res_set[k] = true;
		}
	}
}

/*
 * AN ABSENT STEM IS NOT STARVING. st_xport_commit() moves every ordinary
 * stem with the master and records an underrun episode for one that has no
 * sector -- which for a stem under a hand would be an episode per scratch in
 * the one counter the device's storage health is read from. For the length
 * of the commit, and no longer, the absent stems are told they have their
 * sector; nothing is read on the strength of it, because nothing reads
 * between these two calls, and st_xport_adopt() never sees it.
 */
static inline void st_sscr_commit_begin(const st_sscr_voice_t *v, st_stream_t s[])
{
	const uint32_t absent = st_sscr_absent(v);
	uint32_t k;

	for (k = 0u; absent != 0u && k < ST_SSCR_STEMS; k++) {
		if ((absent & (1u << k)) != 0u && !s[k].reverse) {
			st_stream_sector_ready(&s[k], st_stream_required_sector(&s[k]));
		}
	}
}

static inline void st_sscr_commit_end(const st_sscr_voice_t *v, st_stream_t s[])
{
	const uint32_t absent = st_sscr_absent(v);
	uint32_t k;

	for (k = 0u; absent != 0u && k < ST_SSCR_STEMS; k++) {
		if ((absent & (1u << k)) != 0u && !s[k].reverse) {
			st_stream_drop_sector(&s[k]);
		}
	}
}

/* Frames of this stem's tape in memory from `pos`, going `dir`, contiguous. */
static inline uint32_t st_sscr_runway(const st_stem_mbox_t *mb, uint32_t pos, int dir,
				       uint32_t sector_count)
{
	const uint32_t sec = pos / ST11_FRAMES_PER_SECTOR;
	const uint32_t fis = pos - sec * ST11_FRAMES_PER_SECTOR;
	uint32_t run, n;

	if (sec >= sector_count || !st_stem_mbox_peek(mb, sec)) {
		return 0u;
	}
	if (dir < 0) {
		run = fis;
		for (n = 1u; n < ST_STEM_MBOX_SLOTS && n <= sec; n++) {
			if (!st_stem_mbox_peek(mb, sec - n)) {
				break;
			}
			run += ST11_FRAMES_PER_SECTOR;
		}
		return run;
	}
	run = ST11_FRAMES_PER_SECTOR - 1u - fis;
	for (n = 1u; n < ST_STEM_MBOX_SLOTS && sec + n < sector_count; n++) {
		if (!st_stem_mbox_peek(mb, sec + n)) {
			break;
		}
		run += ST11_FRAMES_PER_SECTOR;
	}
	return run;
}

/*
 * ONCE PER AUDIO BLOCK, before anything is rendered.
 *
 *   cmd           the control thread's word
 *   allow         the transport is turning and no master scratch owns it
 *   reversed      stems playing reversed (never detached)
 *   master_pos    the transport's frame: where a stem is taken up from
 *   frames        the song's length
 *   lp_on/lo/hi   the loop window
 *
 * Afterwards: v->lane is the detached stem or ST_SSCR_NONE, v->step_q16 its
 * speed this block, v->request the sector its ring is to be asked for.
 */
static inline void st_sscr_voice_block(st_sscr_voice_t *v, uint32_t cmd, bool allow,
					uint32_t reversed, uint32_t master_pos,
					uint32_t frames, bool lp_on, uint32_t lp_lo,
					uint32_t lp_hi, st_stem_mbox_t mb[],
					uint32_t sector_count)
{
	const bool on = (cmd & ST_SSCR_CMD_ON) != 0u;
	const int stem = (int)((cmd & ST_SSCR_CMD_STEM_MASK) >> ST_SSCR_CMD_STEM_SHIFT);
	const uint8_t seq = (uint8_t)((cmd & ST_SSCR_CMD_SEQ_MASK) >> ST_SSCR_CMD_SEQ_SHIFT);
	const int32_t disp = (int32_t)(int16_t)(uint16_t)(cmd >> ST_SSCR_CMD_DISP_SHIFT);
	const bool want = on && allow && frames >= 4u && sector_count != 0u &&
			  (reversed & (1u << stem)) == 0u;
	int32_t target, err, v_q8;
	uint32_t sec, b;

	v->capped = false;
	v->missed = false;

	if (v->lane != ST_SSCR_NONE && (!want || v->lane != (int8_t)stem || v->seq != seq)) {
		st_sscr_voice_let_go(v, mb);
	}
	if (!want) {
		return;
	}
	if (v->lane == ST_SSCR_NONE) {
		/* TAKEN UP WHERE THE MASTER IS, which is where the stem is --
		 * at full level, so that coming to rest under the hand is a
		 * ramp down from what was playing and not a cut. */
		v->lane   = (int8_t)stem;
		v->seq    = seq;
		v->rejoin_mask &= (uint8_t)~(1u << stem);
		v->in_mask &= (uint8_t)~(1u << stem);
		v->pos    = (master_pos > frames - 2u) ? (frames - 2u) : master_pos;
		v->frac   = 0u;
		v->v_q8   = 0;
		v->anchor = (int32_t)v->pos;
		v->disp0  = disp;
		v->out_l  = v->out_r = 0;
		v->primed = false;
		v->gain   = 256;
		v->request = (v->pos / ST11_FRAMES_PER_SECTOR / ST_SSCR_BATCH) * ST_SSCR_BATCH;
	}

	/* ---- where the hand may take it: the song, or the loop it is in.
	 * CLAMPED, never wrapped and never parked: a loop's ends stop the
	 * record as the song's do, and the first movement away is heard. */
	v->lo = 0;
	v->hi = (int32_t)frames - 2;
	if (lp_on && lp_hi > lp_lo + 2u && v->pos >= lp_lo && v->pos < lp_hi) {
		v->lo = (int32_t)lp_lo;
		if ((int32_t)lp_hi - 2 < v->hi) {
			v->hi = (int32_t)lp_hi - 2;
		}
	}

	/* ---- where the fader says it should be -------------------------- */
	target = v->anchor +
		 (int32_t)((((int64_t)(disp - v->disp0)) * ST_SSCR_FRAMES_PER_COUNT_Q8) / 256);
	if (target < v->lo) {
		v->anchor += v->lo - target;    /* pushing at an end gathers nothing */
		target = v->lo;
	} else if (target > v->hi) {
		v->anchor -= target - v->hi;
		target = v->hi;
	}
	err = target - (int32_t)v->pos;
	if (err > ST_SSCR_LAG_MAX) {
		v->anchor -= err - ST_SSCR_LAG_MAX;     /* the record slips */
		err = ST_SSCR_LAG_MAX;
	} else if (err < -ST_SSCR_LAG_MAX) {
		v->anchor += -ST_SSCR_LAG_MAX - err;
		err = -ST_SSCR_LAG_MAX;
	}

	/* ---- this block's speed ----------------------------------------- */
	v_q8 = v->v_q8 + err * ST_SSCR_K1_Q8 - ((v->v_q8 * ST_SSCR_K2_Q8) / 256);
	if (err == 0 && v_q8 > -ST_SSCR_K1_Q8 && v_q8 < ST_SSCR_K1_Q8) {
		v_q8 = 0;                           /* arrived: at rest, exactly */
	}
	if (v_q8 > ST_SSCR_STEP_MAX * 256) {
		v_q8 = ST_SSCR_STEP_MAX * 256;
	} else if (v_q8 < -ST_SSCR_STEP_MAX * 256) {
		v_q8 = -ST_SSCR_STEP_MAX * 256;
	}
	if (v_q8 != 0) {
		/* NEVER FURTHER THAN THE TAPE IN MEMORY: two thirds of what is
		 * there, so the head eases into the edge of it and the read
		 * that extends it has time to land. One frame is kept back
		 * going forward: the interpolator's far sample. */
		uint32_t rw = st_sscr_runway(&mb[v->lane], v->pos, v_q8, sector_count);
		int32_t cap;

		if (v_q8 > 0 && rw > 0u) {
			rw--;
		}
		cap = (int32_t)((rw > 24u) ? ((rw * 2u) / 3u) : rw) * 256;
		if (v_q8 > cap) {
			v_q8 = cap;
			v->capped = true;
		} else if (v_q8 < -cap) {
			v_q8 = -cap;
			v->capped = true;
		}
	}
	v->v_q8 = v_q8;
	v->step_q16 = v_q8;

	/* ---- what the ring is asked for ---------------------------------
	 * Whole batches, as st_xport_want() asks for a tape moved by hand: the
	 * ring is the batch under the head and ONE neighbour -- the one above
	 * going forward, the one below going back. The batch under the head
	 * is in both windows, so turning round never puts it at risk; at rest
	 * the request stays where it was and nothing is read at all.
	 *
	 * A head whose own sector is not in memory holds nothing, so that the
	 * producer may fill any slot (st_stem_bufmbox.h, "a consumer that has
	 * nothing to read is holding nothing"). */
	sec = v->pos / ST11_FRAMES_PER_SECTOR;
	b = sec / ST_SSCR_BATCH;
	if (!st_stem_mbox_peek(&mb[v->lane], sec)) {
		st_stem_mbox_release(&mb[v->lane]);
		v->held_sector = ST_SSCR_NO_SECTOR;
		v->request = b * ST_SSCR_BATCH;     /* the one under the head, first */
	} else if (err >= ST_SSCR_LEAN_FRAMES || v_q8 >= ST_SSCR_LEAN_V_Q8) {
		v->request = b * ST_SSCR_BATCH;
	} else if (err <= -ST_SSCR_LEAN_FRAMES || v_q8 <= -ST_SSCR_LEAN_V_Q8) {
		v->request = (b > 0u) ? (b - 1u) * ST_SSCR_BATCH : 0u;
	} else if (v->request != b * ST_SSCR_BATCH &&
		   !(b > 0u && v->request == (b - 1u) * ST_SSCR_BATCH)) {
		v->request = b * ST_SSCR_BATCH;     /* at rest, but left behind */
	}
	if (v->request >= sector_count) {
		v->request = sector_count - 1u;
	}
}

/* One frame of the detached stem's tape, if it is in memory. */
static inline bool st_sscr_voice_fetch(st_sscr_voice_t *v, st_stem_mbox_t *mb,
					const uint8_t *ring, uint32_t frame,
					int32_t *l, int32_t *r)
{
	const uint32_t sec = frame / ST11_FRAMES_PER_SECTOR;
	uint32_t slot;

	if (v->c_idx[0] == frame) {
		*l = v->c_l[0];
		*r = v->c_r[0];
		return true;
	}
	if (v->c_idx[1] == frame) {
		*l = v->c_l[1];
		*r = v->c_r[1];
		return true;
	}
	/* THE MAILBOX'S OWN HANDSHAKE, every time the sector changes: nothing
	 * is decoded from a slot that is not held. */
	if (v->held_sector != sec ||
	    st_atomic_get(&mb->held_sector) != (int32_t)sec) {
		if (!st_stem_mbox_try_acquire(mb, sec, &slot)) {
			return false;
		}
		v->held_sector = sec;
		v->held_slot = slot;
	}
	st_pl_decode_stem_inline(ring + (size_t)v->held_slot * ST_PL_GROUP_BYTES,
				 frame - sec * ST11_FRAMES_PER_SECTOR, l, r);
	/* keep the newer of the two */
	v->c_idx[1] = v->c_idx[0];
	v->c_l[1] = v->c_l[0];
	v->c_r[1] = v->c_r[0];
	v->c_idx[0] = frame;
	v->c_l[0] = *l;
	v->c_r[0] = *r;
	return true;
}

/*
 * ONE OUTPUT FRAME of the detached stem's tape, before the gain. `ring` is
 * that stem's slots, one after another. Returns true if the head moved. If
 * the frame it would move to is not in memory, or is past where it may
 * stand, the head does not move and the last sample is held.
 */
static inline bool st_sscr_voice_frame(st_sscr_voice_t *v, st_stem_mbox_t *mb,
					const uint8_t *ring)
{
	const int64_t p = (((int64_t)v->pos << 16) | (int64_t)v->frac) + (int64_t)v->step_q16;
	const uint32_t npos = (uint32_t)(p >> 16);
	const uint32_t nfrac = (uint32_t)(p & 0xFFFF);
	int32_t al, ar, bl = 0, br = 0;

	if (v->step_q16 == 0) {
		return false;
	}
	if (p < ((int64_t)v->lo << 16) || p > ((int64_t)v->hi << 16)) {
		return false;                       /* the end of the tape it may use */
	}
	/* (the far sample first: the near one is then the newer in the cache
	 * and survives into the next frame's lookup) */
	if (nfrac != 0u && !st_sscr_voice_fetch(v, mb, ring, npos + 1u, &bl, &br)) {
		v->missed = true;
		return false;
	}
	if (!st_sscr_voice_fetch(v, mb, ring, npos, &al, &ar)) {
		v->missed = true;
		return false;
	}
	if (nfrac != 0u) {
		al += (int32_t)(((int64_t)(bl - al) * (int32_t)nfrac) >> 16);
		ar += (int32_t)(((int64_t)(br - ar) * (int32_t)nfrac) >> 16);
	}
	v->pos = npos;
	v->frac = nfrac;
	v->out_l = al;
	v->out_r = ar;
	return true;
}

/*
 * ONE OUTPUT FRAME OF THE MIX'S FOUR STEMS, between the decode and the
 * mixer -- so the stem's own fader, mute and solo, the meters, the FX rack
 * (stem scope and global), master volume and the loop seam all see the
 * scratched stem exactly as they would see it playing.
 *
 *   sl/sr     the four stems' samples for this frame, as decoded
 *   rings     the four stems' rings, one after another; `ring_bytes` each
 *
 * Call only while st_sscr_busy().
 */
static inline void st_sscr_frame(st_sscr_voice_t *v, st_stem_mbox_t mb[],
				  const uint8_t *rings, size_t ring_bytes,
				  int32_t sl[], int32_t sr[])
{
	if (v->in_mask != 0u) {
		uint32_t k;

		/* a stem back with the master: its own samples, faded in */
		for (k = 0u; k < ST_SSCR_STEMS; k++) {
			if ((v->in_mask & (1u << k)) == 0u) {
				continue;
			}
			sl[k] = (int32_t)(((int64_t)sl[k] * v->in_gain[k]) >> 8);
			sr[k] = (int32_t)(((int64_t)sr[k] * v->in_gain[k]) >> 8);
			v->in_gain[k] = (int16_t)(v->in_gain[k] + ST_SSCR_RAMP_STEP);
			if (v->in_gain[k] >= 256) {
				v->in_mask &= (uint8_t)~(1u << k);
			}
		}
	}
	if (v->lane != ST_SSCR_NONE) {
		const uint32_t k = (uint32_t)v->lane;
		const uint8_t *const ring = rings + k * ring_bytes;
		bool moved;

		if (!v->primed) {
			/* THE FRAME IT WAS TAKEN UP ON: what the stem was
			 * playing, so that a hand which takes it and holds it
			 * still is heard as that sample run down to nothing. */
			v->primed = st_sscr_voice_fetch(v, &mb[k], ring, v->pos,
							&v->out_l, &v->out_r);
		}
		moved = st_sscr_voice_frame(v, &mb[k], ring);
		if (moved) {
			v->primed = true;
		}

		/* A RECORD AT REST IS SILENT, and gets there and back by a
		 * ramp: held still, the last sample would be a DC step into the
		 * mixer and a click on the way out. */
		if (moved) {
			if (v->gain < 256) {
				v->gain = (int16_t)(v->gain + ST_SSCR_RAMP_STEP);
			}
		} else if (v->gain > 0) {
			v->gain = (int16_t)(v->gain - ST_SSCR_RAMP_STEP);
		}
		sl[k] = (int32_t)(((int64_t)v->out_l * v->gain) >> 8);
		sr[k] = (int32_t)(((int64_t)v->out_r * v->gain) >> 8);
	}
	if (v->tail_gain > 0) {
		const uint32_t k = (uint32_t)v->tail_lane & 3u;

		/* the last of a voice that was let go */
		v->tail_gain = (int16_t)(v->tail_gain - ST_SSCR_RAMP_STEP);
		if (v->tail_gain < 0) {
			v->tail_gain = 0;
		}
		sl[k] += (int32_t)(((int64_t)v->tail_l * v->tail_gain) >> 8);
		sr[k] += (int32_t)(((int64_t)v->tail_r * v->tail_gain) >> 8);
	}
}

/* ---- what the tape is doing, audio thread -> lights and diagnostics ---- */
#define ST_SSCR_PUB_ON         0x01u
#define ST_SSCR_PUB_FWD        0x02u
#define ST_SSCR_PUB_BACK       0x04u
#define ST_SSCR_PUB_STEM_SHIFT 4
#define ST_SSCR_PUB_STEM_MASK  0x30u

static inline uint32_t st_sscr_pub(const st_sscr_voice_t *v)
{
	if (v->lane == ST_SSCR_NONE) {
		return 0u;
	}
	return ST_SSCR_PUB_ON |
	       ((v->step_q16 > 0) ? ST_SSCR_PUB_FWD : 0u) |
	       ((v->step_q16 < 0) ? ST_SSCR_PUB_BACK : 0u) |
	       (((uint32_t)v->lane << ST_SSCR_PUB_STEM_SHIFT) & ST_SSCR_PUB_STEM_MASK);
}

#endif /* STEMTAPE_PLAYER_STEM_SCR_H_ */
