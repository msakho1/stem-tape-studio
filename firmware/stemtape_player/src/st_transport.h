/*
 * st_transport.h -- THE SHARED STEM TRANSPORT (st67).
 *
 * PRODUCTION CODE. main.c's stem_audio_block() calls every function here, in
 * the order they appear, once per render run; tests/test_transport_gate.c
 * links this same header (with the real st_stem_stream.c, st_stem_bufmbox.c,
 * st_seam.h, st_resample.h and st_rs_cursor.h) and drives it against a
 * simulated streamer. The decisions that keep four stems on one tape are
 * therefore the same object code on the device and in the gate; only the
 * glue that calls them is transcribed, and
 * .github/scripts/stemtape_player_transport_wiring_check.py pins that glue.
 *
 * ---- THE INVARIANT ---------------------------------------------------------
 *
 *   At every run boundary, every ORDINARY stem has the SAME integer song
 *   position and the SAME fractional resampler position as the master.
 *
 *   ORDINARY  = not reversed.            (st_xport_ordinary())
 *   INDEPENDENT = reversed (which includes a reversed head parked at
 *                 START_OF_SONG). Nothing else makes a stem independent.
 *
 * Residency -- whether a stem's sector has arrived from storage -- decides
 * whether that stem is AUDIBLE in a run. It never decides WHERE the stem is.
 *
 * ---- WHY (what st66 and earlier did instead) --------------------------------
 *
 * Each stem owned its position and advanced it with
 * st_stream_advance_frames(), which freezes a head whose sector is missing.
 * Four independent heads stayed together only as long as nothing ever
 * happened to one of them alone, and five things did:
 *
 *   A. THE STALL SKEWED. A whole-block underrun called
 *      st_stream_advance_frames(.., 1) on all four heads "to record the
 *      episode". A starved head froze; every RESIDENT head moved one frame.
 *      Each stalled block pushed the resident stems one frame ahead of the
 *      starved one, with silence playing.
 *
 *   B. THE STALL WAS POSITIONAL. It only fired for a starved head that was
 *      still exactly at the master's frame. One frame of skew (from A) and a
 *      later miss on that stem no longer stalled anything: it froze alone and
 *      drifted without bound.
 *
 *   C. THE LOOP SEAM COUNTED THE WRONG UNITS. The fade-out was armed when the
 *      master was within 128 SOURCE frames of the loop end and counted down
 *      that many OUTPUT frames, while a separate clamp landed the master
 *      128 OUTPUT frames' worth of source before the end. Off unity those
 *      disagree: above 1x the seam usually never armed and the wrap fell to
 *      the un-faded backstop, one lane at a time; below 1x it jumped early.
 *
 *   D. ONE STARVED STEM COULD NOT BE REFILLED. The mailbox forbids the
 *      producer the slot of the consumer's held sector, and main.c released
 *      that hold only when ALL FOUR stems missed. A stem that sought alone to
 *      a sector congruent (mod ring size) to the one it last held could never
 *      be served while any other stem stayed resident.
 *
 *   E. LANES WRAPPED ALONE. The backstop sought each forward lane the moment
 *      it individually reached the loop end -- a run before the master at
 *      pitch -- which is the lone seek D needs, and reset only that lane's
 *      resampler fraction.
 *
 *   (F. A reverse release re-joined the master's integer frame but reset the
 *      lane's fraction to 0, leaving a permanent sub-sample offset off unity
 *      and defeating the shared-lane resampler until the next wrap.)
 *
 * ---- WHAT THIS FILE DOES ABOUT IT -------------------------------------------
 *
 *   st_xport_converge()  the invariant, checked and enforced before every
 *                        run. With everything below it has nothing to do;
 *                        pos_repairs / frac_repairs count the times it did.
 *   st_xport_settle()    D: a stem that is not reading releases its OWN
 *                        mailbox hold (the mailboxes are per stem).
 *   st_xport_policy()    A, B: the explicit underrun policy (below).
 *   st_xport_wrap_arm(), _wrap_due(), _wrap_jump(), _arm_clamp()
 *                        C: one unit system, and the BOUNDARY -- not the
 *                        countdown -- is the authority on where a loop ends.
 *   st_xport_bounds()    every ordinary lane gets the master's cursor inputs.
 *   st_xport_commit()    ONE advance, taken from the master lane and applied
 *                        to every ordinary stem whether resident or not.
 *   st_xport_backstop()  E: ordinary stems wrap as a group or not at all.
 *
 * ---- THE UNDERRUN POLICY -----------------------------------------------------
 *
 *   all ordinary stems resident   -> PLAY.
 *   no ordinary stem resident     -> STALL. Nothing can be played; the
 *                                    position does not move; no audio is
 *                                    skipped. (Every seek without pinned
 *                                    data lands here for a read or two.)
 *   some resident, some not       -> STALL, coherently, for at most
 *                                    ST_XPORT_STALL_PATIENCE_BLOCKS blocks of
 *                                    one episode; after that PLAY with the
 *                                    missing stems SILENT BUT STILL MOVING
 *                                    with the master ("degraded"), until all
 *                                    are resident again.
 *
 * A stall moves nobody -- not even by a frame -- so it cannot skew. Patience
 * exists because a short coherent pause is the better artefact for the
 * ordinary case (a read that is one or two blocks late, or a reverse release
 * waiting on one sector: every stem re-enters together), while an unbounded
 * one lets a single unservable sector hold the whole mix silent. Past
 * patience the missing stem is inaudible for as long as its data is missing
 * and not one frame longer, and when it returns it is at the right place by
 * construction.
 *
 * ---- ONE POSITION, EITHER DIRECTION (st72: master scratch) -----------------
 *
 * The transport has a DIRECTION OF TRAVEL, `xdir`: +1 always, except while a
 * hand is on the tape (st_scratch.h), when it is the sign of the hand's
 * velocity. It is a property of the TRANSPORT, not of any stream:
 *
 *   - no ordinary stem is ever marked `reverse` to make the group go
 *     backwards. `reverse` keeps its one meaning -- "independent" -- so
 *     st_xport_ordinary(), the invariant, the underrun policy and the master
 *     search are all untouched, and "the transport head is a forward-role
 *     head" stays true while the tape is moving backwards under it;
 *   - backwards is ONE retreat, taken from the master lane and applied to
 *     every ordinary stem resident or not (st_xport_commit()), exactly as
 *     forwards is one advance. There are not four positions being integrated
 *     and there is nothing to drift. That is the whole difference from st55,
 *     which reversed four heads and gave them the same number
 *     (docs/postmortems/2026-09-scratch-series.md, 2.6 and 2.7);
 *   - turning round re-expresses the same audible position in the other
 *     direction's cursor (st_xport_turn()) -- an exact, self-inverse change of
 *     representation, so a thousand direction changes lose nothing;
 *   - a loop is a loop in both directions: backwards the group lands ON
 *     loop_start and wraps to the last frame of the window, through the same
 *     seam; outside a loop the start of the song is a CLAMP (the group holds
 *     on frame 0, still PLAYING), never the parking state a reversed stem
 *     gets, and with a hand on the tape so is the last frame;
 *   - what is asked of storage follows the direction of travel in whole
 *     batches (st_xport_want()), so the ring holds the batch being played and
 *     the next one that way. A change of direction therefore costs at most
 *     ONE read per stem -- for a batch the head is then walking into -- and
 *     never empties the ring or moves a request that is being served.
 *
 * A stem the player has reversed stays independent and stays reversed: it
 * shares the hand's SPEED (it slows, stops and restarts with the others) and
 * keeps its own direction and its own position. It is never the master.
 *
 * STORAGE CONSEQUENCES. A stall costs no reads and wastes none: the request
 * of every missing stem stays on the sector it is waiting for. Degraded
 * playback can waste at most the read in flight when the position leaves a
 * sector the missing stem never got -- bounded by one read per sector per
 * missing stem, and only past patience. Neither path issues a seek. The
 * read amplification st65/st66 showed at pitch came from E and D (lone
 * seeks, each invalidating a ring), not from the underrun policy.
 */

#ifndef STEMTAPE_PLAYER_TRANSPORT_H_
#define STEMTAPE_PLAYER_TRANSPORT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "st_resample.h"
#include "st_seam.h"
#include "st_stem_bufmbox.h"
#include "st_stem_stream.h"

#define ST_XPORT_STEMS 4u

/*
 * How many consecutive blocks one PARTIAL-miss episode may hold the mix.
 * Derived, not chosen: the missing stems are at most (STEMS - 1), each is
 * served by one read, and st_latency.h's worst observed read is
 * ST_LAT_READ_WORST_US. 3 x 16.1 ms = 48.3 ms = 9.06 blocks of 5.333 ms.
 */
#define ST_XPORT_BLOCK_US 5333u
#define ST_XPORT_STALL_PATIENCE_BLOCKS \
	ST_LAT_CEIL_DIV((ST_XPORT_STEMS - 1u) * ST_LAT_READ_WORST_US, ST_XPORT_BLOCK_US)

/*
 * BOUNDED DIAGNOSTIC COUNTERS. Written by the audio thread only, as plain
 * increments on values it already has in hand: no printing, no allocation,
 * no storage access, nothing per sample. They accumulate from boot with no
 * console attached and are printed once the console is attached AFTER the
 * listening test (controls_diag(), "XPORT" lines) -- see the hardware
 * procedure in docs/stem-tape-shared-transport.md.
 */
typedef struct {
	uint32_t blocks;          /* stem blocks processed while not parked     */
	uint32_t runs;            /* render runs                                */
	uint32_t runs_max;        /* most runs in one block                     */
	uint32_t unity_runs;      /* runs on the unity (copy) path              */
	uint32_t locked_runs;     /* non-unity runs on the shared lane          */
	uint32_t group_runs;      /* non-unity runs: forward stems shared, a
				   * reversed stem on its own (st68)          */
	uint32_t indep_runs;      /* non-unity runs walked per lane             */
	uint32_t stall_blocks;    /* blocks cut short by a coherent stall       */
	uint32_t stall_all;       /*   ... because no ordinary stem was there   */
	uint32_t stall_max;       /* longest single stall episode, blocks       */
	uint32_t degraded_runs;   /* runs played with an ordinary stem silent   */
	uint32_t silent_runs[ST_XPORT_STEMS];  /* runs this stem rendered silence */
	uint32_t silent_max[ST_XPORT_STEMS];   /* longest silent streak, runs     */
	uint32_t silent_now[ST_XPORT_STEMS];   /* (current streak)                */
	uint32_t pos_repairs;     /* MUST STAY 0: ordinary stem off the master  */
	uint32_t frac_repairs;    /* MUST STAY 0: ordinary fraction off master  */
	uint32_t used_mismatch;   /* MUST STAY 0: ordinary lanes consumed != */
	uint32_t pos_spread_max;  /* largest |pos - master| ever repaired       */
	uint32_t frac_spread_max; /* largest |frac - master| ever repaired      */
	uint32_t wraps;           /* authoritative (seamed) loop wraps          */
	uint32_t backstops;       /* un-seamed group wraps                      */
	uint32_t rev_wraps;       /* reversed-lane loop wraps                   */
	uint32_t seeks;           /* stream seeks issued by the transport       */
	uint32_t releases;        /* per-stem mailbox holds released on a miss  */
	uint32_t turns;           /* st72: changes of the direction of travel   */
	uint32_t back_wraps;      /* st72: loop wraps taken travelling backward */
	uint32_t resize_pulls;    /* st82: a resize left the transport outside the
				   * window and it was brought back to loop_start */
	uint32_t resize_rev;      /* st82: ...a reversed lane, to the window's last
				   * frame                                       */
	uint32_t edge_holds;      /* st72: runs held at a song edge by a hand   */
} st_xport_diag_t;

/* "No request" for st_xport_want()'s back_req. */
#define ST_XPORT_NO_REQ UINT32_MAX

typedef struct {
	uint16_t stall_blocks;    /* consecutive stalled blocks, this episode */
	bool     degraded;        /* patience spent: play on, missing = silent */
} st_xport_policy_t;

typedef enum {
	ST_XPORT_PLAY = 0,
	ST_XPORT_STALL,
} st_xport_verdict_t;

#define ST_XPORT_INLINE static inline __attribute__((always_inline))

/* The ONLY thing that makes a stem independent of the shared transport. */
ST_XPORT_INLINE bool st_xport_ordinary(const st_stream_t *st)
{
	return !st->reverse;
}

/*
 * st72: what an ordinary stem asks the ring for while it is travelling
 * BACKWARD through the loop's entry pin: the batch holding the window's last
 * frame and the one below it -- the two the head walks into after the wrap.
 * Batch-aligned, so each is one read. See st_xport_want().
 */
ST_XPORT_INLINE uint32_t st_xport_back_req(uint32_t lp_hi, uint32_t refill)
{
	const uint32_t top = (lp_hi > 0u) ? ((lp_hi - 1u) / ST11_FRAMES_PER_SECTOR) : 0u;
	const uint32_t b = top / refill;

	return (b > 0u) ? (b - 1u) * refill : 0u;
}

/*
 * WHICH WAY TO ASK STORAGE (st72).
 *
 * The velocity passes THROUGH zero when the hand turns the tape: for a block
 * or two after the rocker changes it is still travelling the old way, slower.
 * Storage can use that time. The ring's second batch is the neighbour in the
 * direction of the REQUEST, so asking for where the hand is TAKING the tape
 * (`cmd_dir`, the sign of the velocity's target) as soon as it is known puts
 * the read for the batch on the far side of the turn in flight two blocks
 * earlier than waiting for the velocity's own sign would -- most of the
 * 14.6 ms that one read a stem takes.
 *
 * It is safe exactly when the tape cannot leave the batch it is in before it
 * stops: the request gives up the neighbour on the side it is still coasting
 * towards. ST_XPORT_TURN_GUARD is the most tape a deceleration can cover --
 * from a stroke's peak (2x) at st_scratch.h's slew of the nominal speed per
 * block that is one block at 1x, 256 frames, and then it is standing --
 * taken as a block and a half. Nearer the edge than that, the request
 * simply follows the direction of travel, as it always did.
 *
 * A hint about WHAT TO FETCH, and nothing else: it never moves a head and
 * nothing reads it but st_xport_want().
 */
#define ST_XPORT_TURN_GUARD 384u

ST_XPORT_INLINE int st_xport_want_dir(const st_stream_t *tr, int xdir, int cmd_dir,
				       uint32_t refill)
{
	const uint32_t batch = ST11_FRAMES_PER_SECTOR * refill;
	const uint32_t off = tr->song_frame % batch;
	const uint32_t room = (xdir < 0) ? off : (batch - 1u - off);

#ifdef ST_XPORT_WANT_NO_REST_RULE
	if (cmd_dir == 0) {
		return xdir;
	}
#else
	if (cmd_dir == 0) {
		/* THE HAND IS STOPPING THE TAPE, OR HOLDING IT STILL. Which way
		 * it will go next is not known, so the ring keeps the neighbour
		 * the head is NEARER: a push that way is already covered, and a
		 * push the other way has at least half a batch of tape -- 765
		 * frames, three blocks at nominal speed after a block and a
		 * half of acceleration -- in which to fetch the other one.
		 * (The coast to a standstill is under ST_XPORT_TURN_GUARD,
		 * well inside half a batch, so it cannot cross the edge this
		 * gives up.) */
		return (off < batch / 2u) ? -1 : 1;
	}
#endif
	if (cmd_dir == xdir) {
		return xdir;
	}
	return (room >= ST_XPORT_TURN_GUARD) ? cmd_dir : xdir;
}

/*
 * THE RUNWAY (st73): how much tape is in memory in front of the heads.
 *
 * The contiguous resident frames from each head in its own direction of
 * travel -- `dir` for an ordinary stem, backward for a reversed one, which
 * keeps its direction under the hand -- and the LEAST of them. One number
 * for the whole tape: no stem's residency can let the tape go faster, or
 * make it go slower, than another's. *edge is where that least runway ends,
 * as an absolute frame of the stem that set it: the name of the boundary,
 * so the governor below can tell "the same edge, one block later" from "a
 * new edge".
 *
 * It looks; it does not touch. st_stem_mbox_peek() is one atomic load per
 * sector, at most ST_STEM_MBOX_SLOTS per stem, and acquires nothing. The
 * answer is advisory -- a slot can be claimed after it is counted -- and that
 * is all it needs to be: it sets a speed, and what may actually be READ is
 * still decided, run by run, by st_xport_adopt() and st_xport_bounds().
 *
 * `pinned` is the loop pin's own lookup (main.c: stem_loop_pin_lookup()): a
 * sector the pin holds is in memory as surely as one the ring holds.
 */
typedef bool (*st_xport_pin_fn)(uint32_t sector, uint32_t *idx);

ST_XPORT_INLINE bool st_xport_runway_has(const st_stem_mbox_t *mb, st_xport_pin_fn pinned,
					  uint32_t sector)
{
	uint32_t idx;

	return st_stem_mbox_peek(mb, sector) || (pinned != NULL && pinned(sector, &idx));
}

/* Contiguous resident frames from `pos` (inclusive) in direction `d`.
 * `ready` is the sector the head itself has adopted, or ST_STREAM_NO_SECTOR
 * when `pos` is not where a head stands. */
ST_XPORT_INLINE uint32_t st_xport_runway_from(const st_stem_mbox_t *mb,
					       st_xport_pin_fn pinned, uint32_t pos, int d,
					       uint32_t sector_count, uint32_t ready)
{
	const uint32_t sec = pos / ST11_FRAMES_PER_SECTOR;
	const uint32_t fis = pos - sec * ST11_FRAMES_PER_SECTOR;
	uint32_t run, n;

	if (sec >= sector_count || !(ready == sec || st_xport_runway_has(mb, pinned, sec))) {
		return 0u;
	}
	run = (d < 0) ? (fis + 1u) : (ST11_FRAMES_PER_SECTOR - fis);
	for (n = 1u; n < ST_STEM_MBOX_SLOTS; n++) {
		uint32_t nx;

		if (d < 0) {
			if (sec < n) {
				break;
			}
			nx = sec - n;
		} else {
			nx = sec + n;
			if (nx >= sector_count) {
				break;
			}
		}
		if (!st_xport_runway_has(mb, pinned, nx)) {
			break;
		}
		run += ST11_FRAMES_PER_SECTOR;
	}
	return run;
}

ST_XPORT_INLINE uint32_t st_xport_runway(const st_stream_t *s, const st_stem_mbox_t *mb,
					  int dir, uint32_t sector_count,
					  st_xport_pin_fn pinned, bool lp_on, uint32_t lp_lo,
					  uint32_t lp_end, uint32_t *edge)
{
	uint32_t least = UINT32_MAX;
	uint32_t k;

	*edge = UINT32_MAX;
	for (k = 0u; k < ST_XPORT_STEMS; k++) {
		const st_stream_t *st = &s[k];
		const int d = st_xport_ordinary(st) ? dir : -1;
		const uint32_t pos = st->song_frame;
		uint32_t run, e;

		if (st->foreign) {
			continue;       /* st83: another song's lane -- st_mash.h */
		}
		if (st->state != ST_STREAM_PLAYING && st->state != ST_STREAM_UNDERRUN) {
			continue;       /* parked or stopped: it is reading nothing */
		}
		if (d == 0) {
			continue;
		}
		run = st_xport_runway_from(&mb[k], pinned, pos, d, sector_count,
					   st->ready_sector);
		e = (d < 0) ? (pos - run) : (pos + run);
		/* INSIDE A LOOP THE TAPE IS A RING. Memory that reaches the
		 * boundary the head is travelling towards carries on from the
		 * frame the wrap lands on -- the loop's last frame going
		 * backward, its first going forward -- not from the tape on
		 * the far side of the boundary, which the head will never
		 * read. Without this a hand in a loop would be slowed into
		 * every wrap as if it were the edge of memory. */
		if (lp_on && lp_end > lp_lo && pos >= lp_lo && pos < lp_end) {
			const uint32_t dist = (d < 0) ? (pos - lp_lo + 1u) : (lp_end - pos);

			if (run >= dist) {
				const uint32_t to = (d < 0) ? (lp_end - 1u) : lp_lo;
				const uint32_t more =
					st_xport_runway_from(&mb[k], pinned, to, d, sector_count,
							     ST_STREAM_NO_SECTOR);

				run = dist + more;
				e = (d < 0) ? (to - more) : (to + more);
			}
		}
		if (run < least) {
			least = run;
			*edge = e;
		}
	}
	return least;
}

/*
 * st80: IS THE EDGE IN FRONT OF THE HEADS THE SONG'S OWN? st_xport_runway()
 * stops at the first and last frame as it stops at the end of memory, and the
 * governor eases the tape into them the same way -- which is right, and is
 * not storage failing to supply anything. The shuttle's ceiling
 * (st_scratch.h) learns from what storage does and must not learn from this.
 *
 * Going forward the runway that reaches the end of the song ends on the
 * frame after its last sector; going backward the one that reaches the start
 * ends one frame before frame 0, which in unsigned arithmetic is UINT32_MAX.
 * `runway` UINT32_MAX is "no stream is reading": no edge at all.
 */
ST_XPORT_INLINE bool st_xport_edge_is_song(uint32_t runway, uint32_t edge,
					    uint32_t sector_count)
{
	return runway != UINT32_MAX &&
	       (edge == UINT32_MAX || edge >= sector_count * ST11_FRAMES_PER_SECTOR);
}

/*
 * THE GOVERNOR (st73): how fast a hand may move the tape this block.
 *
 * ONE RULE: the tape may not reach the end of what is in memory before the
 * batch beyond it can have arrived.
 *
 *     speed <= runway / (256 * time still needed)
 *
 * `time still needed` starts at ST_XPORT_GOV_FETCH_Q8 -- 3.5 audio blocks,
 * what a batch for four stems takes (4 x 3657 us measured-and-scaled read
 * cost = 14.6 ms = 2.74 blocks, 3.4 in the gates' storage model) -- and
 * falls by one for every block the SAME edge has been the one in front of
 * the heads with a batch or less of runway left, which is when
 * st_xport_want() has the batch beyond it on request. It never falls below
 * ST_XPORT_GOV_MIN_Q8 (1.5 blocks), so the tape may use at most two thirds
 * of what is left in any one block: it slows into the edge of memory and
 * does not run off it.
 *
 * What that does, in the three situations there are:
 *
 *   TAPE IN HAND   a stroke that stays inside the ring -- the batch under
 *                  the head and its neighbour, up to 3060 frames -- reads
 *                  nothing and is not limited by storage at all. 1792 frames
 *                  of runway is the full 2x of a stroke's peak.
 *   KEEPING UP     moving steadily into new tape, the batch ahead goes on
 *                  request as the head enters the one before it: 1530 frames
 *                  and 3.5 blocks is 1.71x, and the allowance RISES from
 *                  there as the fetch ages. The sustained scrub (1.5x,
 *                  st_scratch.h) runs under it untouched for as long as
 *                  storage really does deliver a batch in 3.5 blocks.
 *   A TURN         the hand reverses 200 frames from a batch that has just
 *                  been given up. Nothing can make that batch arrive sooner
 *                  than it will; st72 ran into the edge and stalled -- a
 *                  hard gap. Now the tape EASES back towards it -- 200
 *                  frames over 3.5 blocks is 0.22x -- and is thrown as the
 *                  batch lands. A record's turning point is slow anyway.
 *
 * It is one number for the whole tape (the least runway), a pure function of
 * that number and the age of its edge, and it only ever LOWERS a speed the
 * hand asked for. It is not the transport's safety: a run that is not
 * resident is still not rendered (st_xport_bounds(), st_xport_policy()),
 * governor or no governor. It makes that rare, and audible as a slowing
 * rather than as a hole.
 *
 * The song's own edges are edges like any other, so the tape eases into the
 * first and last frame as well.
 */
#define ST_XPORT_GOV_FETCH_Q8 896u    /* 3.5 blocks */
#define ST_XPORT_GOV_MIN_Q8   384u    /* 1.5 blocks */
#define ST_XPORT_GOV_FREE     UINT32_MAX

typedef struct {
	uint32_t edge;     /* the boundary in front of the heads, last block */
	int8_t   dir;
	uint8_t  age;      /* blocks it has been on request */
} st_xport_gov_t;

ST_XPORT_INLINE void st_xport_gov_reset(st_xport_gov_t *g)
{
	g->edge = UINT32_MAX;
	g->dir  = 0;
	g->age  = 0u;
}

/* The fastest the tape may move this block, Q16 of nominal, or
 * ST_XPORT_GOV_FREE. `dir` is where the hand is taking the tape. */
ST_XPORT_INLINE uint32_t st_xport_gov_cap(st_xport_gov_t *g, uint32_t runway,
					   uint32_t edge, int dir, uint32_t refill)
{
	const uint32_t batch = ST11_FRAMES_PER_SECTOR * refill;
	uint32_t need;
	uint32_t cap;

	if (dir == 0 || runway == UINT32_MAX) {
		st_xport_gov_reset(g);
		return ST_XPORT_GOV_FREE;
	}
	if (dir != (int)g->dir || edge != g->edge) {
		g->dir  = (int8_t)dir;
		g->edge = edge;
		g->age  = 0u;
	} else if (runway <= batch && g->age < 255u) {
		g->age++;
	}
	need = ST_XPORT_GOV_FETCH_Q8;
	if ((uint32_t)g->age * 256u + ST_XPORT_GOV_MIN_Q8 >= need) {
		need = ST_XPORT_GOV_MIN_Q8;
	} else {
		need -= (uint32_t)g->age * 256u;
	}
	/* frames / (256 frames a block * blocks), Q16; the 256 is the Q8. A
	 * runway is at most two rings long (a loop's far side), far inside 16
	 * bits -- clamped so that it is, and the divide is the core's own
	 * 32-bit one rather than a library call on the audio thread. */
	if (runway > 0xFFFFu) {
		runway = 0xFFFFu;
	}
	cap = (runway << 16) / need;
	return cap;
}


/* The loop boundary the transport is heading for. Past loop_end it is the
 * next whole period from loop_start, so ENGAGING a loop never seeks: the head
 * is a whole hold past the captured start by then, and with a division
 * shorter than the hold it is past the window's end too.
 *
 * st82: THAT IS FOR THE LAP A LOOP IS ENTERED ON, AND FOR NOTHING ELSE. Until
 * st82 it was also what happened when a RESIZE shortened the window behind
 * the head -- see THE LOOP ANCHOR, below, for what that did and what replaced
 * it. This function is unchanged: it is still the boundary an entry lap runs
 * to, and still an upper bound on where any head inside a loop may be.
 *
 * st71: AND NEVER PAST THE SONG. With the head beyond a shortened loop's end
 * and less than one period of song left, "the next whole period" is a frame
 * the song does not have. The head then ran to the last frame and parked at
 * END_OF_SONG -- inside an active loop, where the end-of-song handling is
 * deliberately switched off (the loop is supposed to own the boundary) and
 * the backstop was waiting for a boundary that could not be reached. All
 * four stems silent, transport "playing", until PLAY. The song's end is the
 * boundary in that case: the head wraps there, exactly as a window whose end
 * IS the song end already does. */
ST_XPORT_INLINE uint32_t st_xport_loop_end(bool lp_on, const st_stream_t *tr,
					    uint32_t lp_lo, uint32_t lp_hi)
{
	const uint32_t pos = tr->song_frame;

	if (lp_on && pos >= lp_hi) {
		const uint32_t len = lp_hi - lp_lo;
		const uint32_t end = lp_lo + ((pos - lp_lo) / len + 1u) * len;

		return (end > tr->frames && tr->frames > lp_lo) ? tr->frames : end;
	}
	return lp_hi;
}

/*
 * ======================================================================
 * THE LOOP ANCHOR (st82)
 * ======================================================================
 * A loop is [loop_start, loop_start + length). loop_start is captured when
 * PLAY goes down and st_loop.c never moves it: a resize changes the end and
 * nothing else. That was already true of the WINDOW, and the gates held it.
 * It was not true of what was HEARD.
 *
 * Hardware, st81: "resizing an active loop changes its musical position.
 * When shortening a loop and subsequently restoring its original length, the
 * resulting loop contains a different section of the song."
 *
 * THE CAUSE. Since st67 a head beyond the end of the window -- wherever it
 * came from -- was left to finish "the period it is in": the window was
 * treated as repeating from loop_start, and the boundary the transport ran to
 * was the first loop_start + n * length above THE PLAYHEAD
 * (st_xport_loop_end()). That is right for the lap a loop is entered on,
 * where it stands in for a seek the product ruled out. Applied to a resize it
 * meant that shortening a loop with the head past the new end kept playing a
 * slice of the song chosen by where the playhead happened to be -- outside
 * the loop that had just been asked for, for up to a whole new length -- and
 * only then went to loop_start. One bar shortened to a half with the head in
 * the second half played the SECOND half; shortened again, a quarter out of
 * the middle; and the loop "moved" to its real start a moment later. A
 * reversed stem that wrapped in the meantime was sent to the end of that
 * same playhead-chosen period, outside the window altogether.
 *
 * THE RULE. After a resize every head is inside the window, and stays there.
 *
 *   THE GROUP, travelling forward and past the new end: a seamed wrap to
 *       loop_start is armed on the block the resize is seen -- the same fade,
 *       the same jump, the same pinned landing as every lap's wrap
 *       (st_xport_resize_arm()). The fade is all that is heard from outside
 *       the window: ST_SEAM_FRAMES of it, going down.
 *   THE GROUP, travelling backward (a hand on the tape) and above the new
 *       end: nothing. It is walking INTO the window through its last frame,
 *       which is where a backward lap begins anyway.
 *   A REVERSED LANE at or above the new end: to the window's last frame, as
 *       its own wrap would put it (st_xport_resize_rev()).
 *   A REVERSED LANE'S OWN WRAP goes to the WINDOW'S last frame -- lp_hi - 1 --
 *       and not to the end of whatever period the master is in
 *       (st_xport_backstop()).
 *
 * WHAT IS NOT CHANGED. Entering a loop still moves nothing, and its first
 * lap still ends on the next whole length from loop_start: st_xport_lap_t
 * knows the difference between a window that is new and one that has been
 * resized. Lengthening moves nothing: the head is inside the longer window
 * already. A release still moves nothing.
 *
 * WHAT IT COSTS. A wrap to loop_start at the moment of the press, rather than
 * on the next multiple of the new length: the loop restarts from its anchor
 * when it is shortened behind the head, and so its timing is the press's.
 * The landing is the entry pin, as for every wrap, so it is as smooth as one.
 */
typedef struct {
	uint32_t lo, hi;      /* the window as it was last seen */
	bool     on;          /* ...and whether a loop was running then */
	bool     entry_lap;   /* this loop has not been resized: a head past its
			       * end can only be finishing the hold the loop was
			       * entered on, and is left to. (Once it has wrapped
			       * it is inside the window, and only a resize can
			       * put it outside again -- which clears this.) */
} st_xport_lap_t;

ST_XPORT_INLINE void st_xport_lap_reset(st_xport_lap_t *l)
{
	l->lo        = 0u;
	l->hi        = 0u;
	l->on        = false;
	l->entry_lap = false;
}

/* ONCE PER ITERATION, with the window just sampled. Returns true when the
 * same loop's end has come DOWN since the last look.
 *
 * A NEW loop is known by its start: st_loop.c gives every loop the frame PLAY
 * went down on, and nothing else ever writes it. So the audio thread needs no
 * edge from the control thread to tell entry from resize -- and cannot be
 * told the wrong one by where it was pre-empted between two stores. */
ST_XPORT_INLINE bool st_xport_lap_note(st_xport_lap_t *l, bool lp_on, uint32_t lp_lo,
					uint32_t lp_hi)
{
	bool shortened = false;

	if (!lp_on) {
		l->on        = false;
		l->entry_lap = false;
		return false;
	}
	if (!l->on || lp_lo != l->lo) {
		l->entry_lap = true;
	} else if (lp_hi != l->hi) {
		l->entry_lap = false;
		shortened    = lp_hi < l->hi;
	}
	l->on = true;
	l->lo = lp_lo;
	l->hi = lp_hi;
	return shortened;
}

/*
 * THE INVARIANT, ENFORCED. Called at the top of every run. Any ordinary stem
 * that is not exactly at the master's integer and fractional position is put
 * there, and the event is counted: with the rest of this file in place there
 * is no path that separates them, so both counters reading 0 after a
 * hardware session is the evidence that the structure held, and a non-zero
 * count is a specific, bounded lead rather than a drifting stem.
 */
ST_XPORT_INLINE void st_xport_converge(st_stream_t s[], uint32_t tr,
					uint32_t frac[], st_xport_diag_t *d)
{
	uint32_t k;

	if (!st_xport_ordinary(&s[tr])) {
		return;
	}
	for (k = 0u; k < ST_XPORT_STEMS; k++) {
		if (s[k].foreign) {
			continue;       /* st83: another song's lane -- st_mash.h */
		}
		if (k == tr || !st_xport_ordinary(&s[k])) {
			continue;
		}
		if (s[k].song_frame != s[tr].song_frame) {
			const uint32_t a = s[k].song_frame, b = s[tr].song_frame;
			const uint32_t spread = (a > b) ? (a - b) : (b - a);

			if (spread > d->pos_spread_max) {
				d->pos_spread_max = spread;
			}
			d->pos_repairs++;
			st_stream_follow(&s[k], &s[tr]);
		}
		if (frac[k] != frac[tr]) {
			const uint32_t a = frac[k], b = frac[tr];
			const uint32_t spread = (a > b) ? (a - b) : (b - a);

			if (spread > d->frac_spread_max) {
				d->frac_spread_max = spread;
			}
			d->frac_repairs++;
			frac[k] = frac[tr];
		}
	}
}

/*
 * ADOPT THE SECTOR A STEM NEEDS, from the loop pin if it is there, else from
 * the stem's ring. `pin_hit` is the caller's pin lookup for `needed`.
 * Returns false on a miss (nothing adopted).
 *
 * THE PIN CAN BE TAKEN AWAY (st67, root cause H). A stream remembers the
 * sector it has adopted, and a stream whose ready_sector already equals
 * `needed` is not asked again. That is right while the bytes stay where they
 * were -- and wrong the moment the pin region that was serving this sector
 * is dropped or re-based, which the streamer does on every loop release and
 * every resize. The stream then still says "resident", the pin lookup says
 * no, and st66 and earlier went on to decode
 * ring[active_slot] -- a slot last used for some OTHER sector -- for the rest
 * of that sector: up to 10 ms of the wrong part of the song on every stem,
 * exactly at a loop release or resize. `*pin_adopted` remembers where the
 * adopted sector came from, so losing the pin forgets it and asks the ring.
 */
ST_XPORT_INLINE bool st_xport_adopt(st_stream_t *st, st_stem_mbox_t *mb,
				     uint32_t needed, bool pin_hit,
				     bool *pin_adopted, uint8_t *active_slot)
{
	uint32_t slot;

	if (pin_hit) {
		*pin_adopted = true;
		st_stream_sector_ready(st, needed);
		return true;
	}
	if (*pin_adopted) {
		*pin_adopted = false;
		st_stream_drop_sector(st);
	}
	if (st->ready_sector == needed) {
		return true;
	}
	if (st_stem_mbox_try_acquire(mb, needed, &slot)) {
		*active_slot = (uint8_t)slot;
		st_stream_sector_ready(st, needed);
		return true;
	}
	return false;
}

/*
 * A STEM THAT IS NOT READING ITS RING HOLDS NOTHING IN IT. For every stem
 * whose needed sector is not resident, release that stem's own mailbox hold
 * and forget its adopted sector. For every stem being served FROM THE LOOP
 * PIN, release the hold too: it is decoding the pin's buffer, not a ring
 * slot, and a stale hold from before the wrap otherwise forbids the producer
 * one slot for the whole time the pin is in use -- which, for the loop
 * lengths where that slot is the first sector after the pinned region, was a
 * stall of a read per stem on EVERY lap.
 *
 * This is st_stem_bufmbox.h's documented contract ("calling this whenever
 * the needed sector is genuinely not resident removes that class of stall
 * entirely"). The mailboxes are PER STEM, so releasing stem k says nothing
 * about the buffers the other three are decoding. st66 and earlier released
 * only when all four missed at once -- correct for the single shared mailbox
 * that rule was written for, and a permanent starvation for any stem that
 * misses alone on a sector whose slot it still holds (root cause D).
 */
ST_XPORT_INLINE void st_xport_settle(st_stream_t s[], st_stem_mbox_t mb[],
				      const bool resident[], const bool from_pin[],
				      st_xport_diag_t *d)
{
	uint32_t k;

	for (k = 0u; k < ST_XPORT_STEMS; k++) {
		if (resident[k] && !from_pin[k]) {
			continue;       /* decoding out of its ring: the hold stands */
		}
		if (st_atomic_get(&mb[k].held_sector) != ST_STEM_MBOX_NO_SECTOR) {
			st_stem_mbox_release(&mb[k]);
			d->releases++;
		}
		if (!resident[k]) {
			st_stream_drop_sector(&s[k]);
		}
	}
}

/*
 * WHAT TO ASK THE PRODUCER FOR. Forward, not resident: the sector itself,
 * and nothing else until it arrives. Reversed: the start of a whole batch
 * (below). Resident and forward: the next sector --
 *
 * -- UNLESS THE STEM IS BEING SERVED FROM THE LOOP PIN (st67), in which case
 * the first sector PAST the pinned region (`pin_end`). The pin already holds
 * everything before that, and asking the ring for it anyway spent two of
 * every three reads per stem per lap on bytes that are never decoded from
 * the ring, so the first sector the ring actually has to supply arrived
 * late on every lap -- later still at pitch, where the pinned stretch goes by
 * faster. (Only for the region being read: st_xport_adopt()'s caller marks it
 * busy and the streamer does not take a busy region away.)
 */
ST_XPORT_INLINE uint32_t st_xport_want(const st_stream_t *st, uint32_t needed,
					bool resident, bool from_pin,
					uint32_t pin_end, uint32_t sector_count,
					uint32_t refill, int xdir, uint32_t back_req)
{
	uint32_t ahead;

	/* st72: AN ORDINARY STEM READS THE WAY THE TRANSPORT IS TRAVELLING.
	 * Backwards it takes exactly the rule a reversed head already has, for
	 * the same reason -- and that rule is what makes a change of direction
	 * cheap. The ring is two batches: the one being played and ONE
	 * neighbour. Travelling forward the neighbour is the batch above,
	 * backward the batch below; the batch being played is in the window of
	 * BOTH requests, so turning round never puts it at risk and the only
	 * thing a turn can cost is the other neighbour -- one read per stem,
	 * for sectors the head is then walking into. st55 asked for
	 * needed-3..needed-1 against needed+1..needed+3 on a direct-mapped ring
	 * of six: the two windows aliased slot for slot, so every sign change
	 * redirected the producer onto slots the other direction had just
	 * filled (postmortem 2.5). Whole batches cannot alias that way.
	 *
	 * ...AND WHILE IT IS BEING SERVED FROM THE LOOP'S ENTRY PIN, travelling
	 * backward, it asks for the TOP of the loop (`back_req`): the mirror of
	 * the pin_end rule below. The pin already holds everything down to
	 * loop_start; the next thing the ring has to supply is the far side of
	 * the wrap. */
	if (st->reverse || xdir < 0) {
		/* A REVERSED HEAD READS WHOLE BATCHES (st68). The producer
		 * always reads FORWARD from the request, `refill` sectors to a
		 * read, aligned to the ring's batch boundaries. A head
		 * travelling backward that asked for `needed - refill` was
		 * served one sector per read: each time it crossed into a new
		 * sector exactly one more sector below the window became
		 * missing, and that one sector was the whole read. A read's
		 * fixed cost is about half of a one-group read (st_planar.h:
		 * us = 650 + 159 * blocks), so a reversed stem cost as many
		 * read commands as the three forward stems together -- on the
		 * path (pitch + reverse) that also lost the shared resampler.
		 *
		 * Asking for the START of the batch below the one being played
		 * makes that batch one read: its slots are the ones the batch
		 * two below last used, which the head has already left. Not
		 * resident, it asks for the start of its OWN batch, so the
		 * urgent read brings the sectors it is about to walk back into
		 * rather than the ones after it in the song. */
		const uint32_t b = needed / refill;

		if (!resident) {
			return b * refill;
		}
		if (!st->reverse && from_pin && back_req != ST_XPORT_NO_REQ) {
			return back_req;
		}
		return (b > 0u) ? (b - 1u) * refill : 0u;
	}
	if (!resident) {
		return needed;
	}
	ahead = needed + 1u;
	if (from_pin && pin_end > ahead) {
		ahead = pin_end;
	}
	if (ahead >= sector_count) {
		ahead = st->loop_enabled ? 0u : needed;
	}
	return ahead;
}

/*
 * THE UNDERRUN POLICY (see the header comment). Called once per run with
 * this run's residency. A STALL verdict means: emit silence for the rest of
 * the block and move NOTHING. The caller breaks out of the block on STALL,
 * so the episode length counts blocks.
 *
 * A reversed stem never stalls the group and is never stalled by this: it is
 * independent, and st_stream_advance_frames() already holds it still while
 * its own sector is missing.
 */
ST_XPORT_INLINE st_xport_verdict_t st_xport_policy(st_xport_policy_t *p,
						    st_stream_t s[], uint32_t tr,
						    const bool resident[],
						    st_xport_diag_t *d)
{
	uint32_t k, n_ord = 0u, n_res = 0u;
	bool live;

	for (k = 0u; k < ST_XPORT_STEMS; k++) {
		if (s[k].foreign) {
			continue;       /* st83: another song's lane -- st_mash.h */
		}
		if (!st_xport_ordinary(&s[k])) {
			continue;
		}
		n_ord++;
		if (resident[k]) {
			n_res++;
		}
	}
	if (n_res == n_ord) {
		p->stall_blocks = 0u;
		p->degraded = false;
		return ST_XPORT_PLAY;
	}
	if (n_res != 0u) {
		if (p->degraded) {
			return ST_XPORT_PLAY;
		}
		if (p->stall_blocks >= ST_XPORT_STALL_PATIENCE_BLOCKS) {
			p->degraded = true;
			return ST_XPORT_PLAY;
		}
	}

	/* STALL. Count it only while the tape is actually running: heads
	 * parked at END_OF_SONG (or stopped) are not resident either, and
	 * that is not starvation. */
	live = (s[tr].state == ST_STREAM_PLAYING || s[tr].state == ST_STREAM_UNDERRUN);
	if (live) {
		if (p->stall_blocks < UINT16_MAX) {
			p->stall_blocks++;
		}
		d->stall_blocks++;
		if (n_res == 0u) {
			d->stall_all++;
		}
		if (p->stall_blocks > d->stall_max) {
			d->stall_max = p->stall_blocks;
		}
	}
	for (k = 0u; k < ST_XPORT_STEMS; k++) {
		if (!resident[k]) {
			st_stream_mark_underrun(&s[k]);
		}
	}
	return ST_XPORT_STALL;
}

/*
 * Output frames the transport needs to travel `src` source frames from a
 * cursor at fraction `frac` -- i.e. to arrive ON the boundary, including the
 * forced last frame st_rs_out_frames() floors away. This is the loop seam's
 * countdown, and it is in the unit the seam ticks in.
 */
ST_XPORT_INLINE uint16_t st_xport_out_to_boundary(uint32_t src, uint32_t frac,
						   uint32_t rate_q16)
{
	uint32_t n = st_rs_out_frames(src, frac, rate_q16);

	if ((uint32_t)(((uint64_t)frac + (uint64_t)n * rate_q16) >> 16) < src) {
		n++;
	}
	if (n > ST_SEAM_FRAMES) {
		n = ST_SEAM_FRAMES;
	}
	return (uint16_t)n;
}

/*
 * ARM THE WRAP. `seam_src` is the source the transport consumes during one
 * whole fade (st_rs_src_for_out(ST_SEAM_FRAMES, rate)); the fade must start
 * when exactly that much tape is left, at ANY rate. st_xport_arm_clamp()
 * lands the transport on that frame, and this arms there.
 *
 * At unity seam_src == ST_SEAM_FRAMES and the countdown equals the distance,
 * so this is the pre-st67 behaviour bit for bit.
 */
ST_XPORT_INLINE bool st_xport_wrap_arm(bool lp_on, uint8_t *pend, uint8_t kind,
					uint32_t *jump_to, uint32_t *seam_lo,
					uint32_t *seam_hi, st_seam_t *seam,
					const st_stream_t *tr, uint32_t lp_lo,
					uint32_t lp_end, uint32_t seam_src,
					uint32_t frac, uint32_t rate_q16,
					int xdir, uint32_t lp_hi, int8_t *armed_dir)
{
	const uint32_t pos = tr->song_frame;

	/* st72: a transport standing still is not approaching anything, and
	 * the countdown below divides by the rate. */
	if (!lp_on || *pend != 0u || pos < lp_lo || pos >= lp_end || rate_q16 == 0u) {
		return false;
	}
	if (xdir < 0) {
		/* THE MIRROR (st72). Travelling backward the boundary is
		 * loop_start and the far side is the LAST frame of the window
		 * -- the real window, lp_hi, even while the head is still out
		 * in a later period of it. Same fade, same unit. */
		if (pos - lp_lo > seam_src || lp_hi <= lp_lo) {
			return false;
		}
		*jump_to   = lp_hi - 1u;
		*pend      = kind;
		*seam_lo   = lp_lo;
		*seam_hi   = lp_end;
		*armed_dir = -1;
		st_seam_begin_in(seam, st_xport_out_to_boundary(pos - lp_lo, frac, rate_q16));
		return true;
	}
	if (pos + seam_src < lp_end) {
		return false;
	}
	*jump_to   = lp_lo;
	*pend      = kind;
	*seam_lo   = lp_lo;
	*seam_hi   = lp_end;
	*armed_dir = 1;
	st_seam_begin_in(seam, st_xport_out_to_boundary(lp_end - pos, frac, rate_q16));
	return true;
}

/*
 * st82: A RESIZE HAS LEFT THE TRANSPORT PAST THE END OF THE WINDOW (THE LOOP
 * ANCHOR, above). Arm the wrap to loop_start NOW: one whole fade from here,
 * or what is left of the period if that is nearer. Called before
 * st_xport_wrap_arm(), which then finds a wrap pending and does nothing.
 *
 * `lp_end` is st_xport_loop_end()'s answer for this head -- the period end,
 * already held inside the song -- and is only ever a LIMIT here.
 */
ST_XPORT_INLINE bool st_xport_resize_arm(bool lp_on, bool entry_lap, uint8_t *pend,
					  uint8_t kind, uint32_t *jump_to, uint32_t *seam_lo,
					  uint32_t *seam_hi, st_seam_t *seam,
					  const st_stream_t *tr, uint32_t lp_lo, uint32_t lp_hi,
					  uint32_t lp_end, uint32_t seam_src, uint32_t frac,
					  uint32_t rate_q16, int xdir, int8_t *armed_dir,
					  st_xport_diag_t *d)
{
	const uint32_t pos = tr->song_frame;
	uint32_t at;

	if (!lp_on || entry_lap || *pend != 0u || !st_xport_ordinary(tr) ||
	    pos < lp_hi || pos >= lp_end || rate_q16 == 0u || xdir < 0) {
		return false;
	}
	at = (lp_end - pos > seam_src) ? pos + seam_src : lp_end;
	*jump_to   = lp_lo;
	*pend      = kind;
	*seam_lo   = lp_lo;
	*seam_hi   = at;
	*armed_dir = 1;
	st_seam_begin_in(seam, st_xport_out_to_boundary(at - pos, frac, rate_q16));
	d->resize_pulls++;
	return true;
}

/* THE BOUNDARY A FORWARD RUN MAY NOT CROSS while such a wrap is pending: where
 * its fade was armed to end, not the end of the period beyond it. For a lap's
 * own wrap the two are the same frame. The fade counts OUTPUT frames, so a
 * tape that speeds up while it runs -- a hand, a pitch glide -- reaches that
 * frame before the fade reaches its bottom; st_xport_wrap_due() takes the wrap
 * there, because the boundary is the authority, and this is what stops the
 * run ON it. Without it a head being brought back plays on past the frame it
 * was to leave from: the tests that found that are the randomized ones in
 * tests/test_scratch_gate.c and tests/test_transport_gate.c. */
ST_XPORT_INLINE uint32_t st_xport_pending_end(uint8_t pend, int armed_dir,
					       const st_stream_t *tr, uint32_t lp_hi,
					       uint32_t seam_hi, uint32_t lp_end)
{
	if (pend != 0u && armed_dir > 0 && tr->song_frame >= lp_hi && seam_hi < lp_end) {
		return seam_hi;
	}
	return lp_end;
}

/* ...AND A REVERSED LANE THE SAME RESIZE LEFT AT OR ABOVE THE END: to the
 * window's last frame, where its own wrap would have put it. On the block
 * the shortening is seen (st_xport_lap_note()), once. */
ST_XPORT_INLINE void st_xport_resize_rev(st_stream_t s[], uint32_t lp_lo, uint32_t lp_hi,
					  uint32_t frac[], bool prev_valid[],
					  st_xport_diag_t *d)
{
	uint32_t k;

	if (lp_hi <= lp_lo) {
		return;
	}
	for (k = 0u; k < ST_XPORT_STEMS; k++) {
		if (s[k].foreign) {
			continue;       /* st83: another song's lane -- st_mash.h */
		}
		if (st_xport_ordinary(&s[k]) || s[k].song_frame < lp_hi) {
			continue;
		}
		if (st_stream_seek(&s[k], lp_hi - 1u)) {
			d->seeks++;
			d->resize_rev++;
			prev_valid[k] = false;
			frac[k]       = 0u;
		}
	}
}

/*
 * IS THE WRAP DUE? When the fade has reached its bottom -- or when the
 * transport has reached the boundary, whichever is first. The boundary is
 * the authority: st_xport_bounds() never lets an ordinary stem past it, so a
 * countdown that is a frame long (a rate still gliding) cannot play
 * post-boundary material, and one that is a frame short costs one frame at
 * zero gain.
 */
ST_XPORT_INLINE bool st_xport_wrap_due(uint8_t pend, const st_seam_t *seam,
					const st_stream_t *tr, uint32_t seam_lo,
					uint32_t seam_hi, int armed_dir)
{
	if (pend == 0u) {
		return false;
	}
	if (st_seam_jump_due(seam)) {
		return true;
	}
	if (!st_xport_ordinary(tr)) {
		return false;
	}
	return (armed_dir < 0) ? (tr->song_frame <= seam_lo)
			       : (tr->song_frame >= seam_hi);
}

/*
 * A WRAP ARMED FOR A BOUNDARY THE TRANSPORT IS NO LONGER HEADING FOR (st72).
 * The fade counts OUTPUT frames, so it reaches its bottom whether or not the
 * tape got there. A hand that stops the tape inside the last fade length of a
 * lap, or turns it round, would otherwise have the loop jump under it a few
 * milliseconds later -- a position change nobody commanded, while the tape is
 * standing still. So the wrap is dropped and the fade turned back up, exactly
 * as a released loop's is; it re-arms by itself if the transport comes back.
 */
ST_XPORT_INLINE bool st_xport_wrap_turned(uint8_t *pend, uint8_t kind, int armed_dir,
					   int xdir, bool moving, st_seam_t *seam)
{
	if (*pend != kind || (moving && xdir == armed_dir)) {
		return false;
	}
	*pend = 0u;
	st_seam_cancel(seam);
	return true;
}

/*
 * A WRAP ARMED FOR A LOOP THAT IS NO LONGER RUNNING (released, or exited)
 * is dropped, and its fade is TURNED AROUND, not left to finish. st67 cleared
 * the pending flag here and left the fade going down: it ran on to zero gain
 * and only then came back up -- a dip to silence of up to 5 ms on every
 * release that landed inside the last fade length of a lap, with no wrap at
 * the bottom of it. st_seam_cancel() reverses the ramp from where it is; on a
 * fade that is not running it does nothing.
 */
ST_XPORT_INLINE void st_xport_wrap_abandon(uint8_t *pend, uint8_t kind, bool lp_on,
					    st_seam_t *seam)
{
	if (*pend == kind && !lp_on) {
		*pend = 0u;
		st_seam_cancel(seam);
	}
}

/*
 * THE ONE AUTHORITATIVE WRAP. Every ordinary stem seeks to `to`; a reversed
 * stem is independent and is not touched. Returns true when the master
 * moved (the caller counts the loop pass and clears its pending flag; it has
 * already dropped the resampler state for all lanes, so the group restarts
 * with one fraction).
 */
ST_XPORT_INLINE bool st_xport_wrap_jump(st_stream_t s[], uint32_t tr, uint32_t to,
					 st_seam_t *seam, st_xport_diag_t *d)
{
	uint32_t k;
	bool master = false;

	st_seam_force_due(seam);
	for (k = 0u; k < ST_XPORT_STEMS; k++) {
		if (s[k].foreign) {
			continue;       /* st83: another song's lane -- st_mash.h */
		}
		if (!st_xport_ordinary(&s[k])) {
			continue;
		}
		if (st_stream_seek(&s[k], to)) {
			d->seeks++;
			if (k == tr) {
				master = true;
			}
		}
	}
	if (master) {
		d->wraps++;
	}
	return master;
}

/*
 * RUN BOUNDS. Fills each lane's cursor inputs (frame-in-sector, direction,
 * source available) and returns the run length in source frames.
 *
 * EVERY ORDINARY LANE GETS THE MASTER'S NUMBERS -- computed once and copied,
 * resident or not -- so the resampler walks them identically and the shared
 * lane (st_rs_cursor_locked()) stays engaged through a miss. A reversed lane
 * keeps its own bound; a reversed lane with nothing resident is rendered
 * from the silent group at the master's offset and bounds nothing, exactly
 * as before.
 */
ST_XPORT_INLINE uint32_t st_xport_bounds(const st_stream_t s[], uint32_t tr,
					  const bool resident[], const uint32_t needed[],
					  bool lp_on, uint32_t lp_lo, uint32_t lp_end,
					  int xdir, bool hand, bool *at_edge,
					  uint32_t fis[], int8_t dirs[], uint32_t run_k[])
{
	const uint32_t fis_tr = s[tr].song_frame - needed[tr] * ST11_FRAMES_PER_SECTOR;
	const bool group = st_xport_ordinary(&s[tr]);
	const int8_t g_dir = (xdir < 0) ? (int8_t)-1 : (int8_t)1;
	uint32_t run = ST11_FRAMES_PER_SECTOR;
	uint32_t g_rk = 0u;
	uint32_t k;

	*at_edge = false;
	if (group) {
		const uint32_t pos = s[tr].song_frame;
		const bool in_loop = lp_on && pos >= lp_lo && pos < lp_end;
		const bool live = (s[tr].state == ST_STREAM_PLAYING ||
				   s[tr].state == ST_STREAM_UNDERRUN);

		if (xdir < 0) {
			/* BACKWARD (st72). The group may take frames fis..0 of
			 * this sector, and it may ARRIVE ON its floor -- loop_start
			 * inside a loop, frame 0 otherwise -- but never pass it:
			 * at loop_start the wrap takes over, at frame 0 the tape
			 * simply stops under the hand. */
			const uint32_t floor = in_loop ? lp_lo : 0u;

			g_rk = fis_tr + 1u;
			if (g_rk > pos - floor) {
				g_rk = pos - floor;
			}
			/* A head that is not playing has no tape under it --
			 * parked at the end of the song it stands one PAST the
			 * last frame -- and backward is the one direction in
			 * which the bound above would not already say so. */
			if (!live) {
				g_rk = 0u;
			}
		} else {
			uint32_t left = (s[tr].frames > pos) ? (s[tr].frames - pos) : 0u;

			/* A HAND NEVER RUNS THE TAPE OFF ITS END (st72). The
			 * song's last frame is where a scratch stops; the end of
			 * the song is an event of ordinary playback, and it is
			 * left to ordinary playback (a loop that ends on the
			 * song's end still has to reach it to wrap). */
			if (hand && !in_loop && left > 0u) {
				left--;
			}
			g_rk = ST11_FRAMES_PER_SECTOR - fis_tr;
			if (g_rk > left) {
				g_rk = left;
			}
			if (in_loop && g_rk > lp_end - pos) {
				g_rk = lp_end - pos;
			}
		}
		/* HELD AT AN EDGE: nothing to consume, and the caller renders
		 * the run at a standstill -- from the one frame the cursor is
		 * on, which is why the bound is 1 and not 0. */
		if (g_rk == 0u && live && (hand || xdir < 0)) {
			*at_edge = true;
			g_rk = 1u;
		}
	}

	for (k = 0u; k < ST_XPORT_STEMS; k++) {
		const uint32_t pos_k = s[k].song_frame;
		uint32_t rk;

		if (s[k].foreign) {
			continue;       /* st83: st_mash_lane_bounds() fills this lane */
		}
		if (group && st_xport_ordinary(&s[k])) {
			fis[k]   = fis_tr;
			dirs[k]  = g_dir;
			run_k[k] = g_rk;
			if (g_rk < run) {
				run = g_rk;
			}
			continue;
		}
		if (!resident[k]) {
			fis[k]   = fis_tr;
			dirs[k]  = 1;
			run_k[k] = ST11_FRAMES_PER_SECTOR - fis_tr;
			continue;
		}
		fis[k] = pos_k - needed[k] * ST11_FRAMES_PER_SECTOR;
		if (s[k].reverse) {
			dirs[k] = -1;
			rk = fis[k] + 1u;
			if (rk > pos_k + 1u) {
				rk = pos_k + 1u;
			}
			if (lp_on && pos_k >= lp_lo && pos_k < lp_end &&
			    rk > pos_k - lp_lo + 1u) {
				rk = pos_k - lp_lo + 1u;
			}
		} else {
			const uint32_t left = (s[k].frames > pos_k) ? (s[k].frames - pos_k) : 0u;

			dirs[k] = 1;
			rk = ST11_FRAMES_PER_SECTOR - fis[k];
			if (rk > left) {
				rk = left;
			}
			if (lp_on && pos_k >= lp_lo && pos_k < lp_end && rk > lp_end - pos_k) {
				rk = lp_end - pos_k;
			}
		}
		run_k[k] = rk;
		if (rk < run) {
			run = rk;
		}
	}
	return run;
}

/* Land the transport ON the frame st_xport_wrap_arm() arms at, so the fade
 * is always a whole one. */
ST_XPORT_INLINE uint32_t st_xport_arm_clamp(uint32_t run, bool lp_on, uint8_t pend,
					     const st_stream_t *tr, uint32_t lp_lo,
					     uint32_t lp_end, uint32_t seam_src, int xdir)
{
	const uint32_t pos = tr->song_frame;

	if (xdir < 0) {
		/* the mirror: land exactly seam_src above loop_start */
		if (lp_on && pend == 0u && st_xport_ordinary(tr) && pos >= lp_lo &&
		    pos < lp_end && pos - lp_lo > seam_src) {
			const uint32_t to_arm = pos - lp_lo - seam_src;

			if (run > to_arm) {
				run = to_arm;
			}
		}
		return run;
	}
	if (lp_on && pend == 0u && st_xport_ordinary(tr) && pos >= lp_lo &&
	    pos < lp_end && pos + seam_src < lp_end) {
		const uint32_t to_arm = lp_end - seam_src - pos;

		if (run > to_arm) {
			run = to_arm;
		}
	}
	return run;
}

/*
 * COMMIT THE RUN. ONE advance for the whole ordinary group: the source
 * consumed and the fraction left by the MASTER lane, applied to every
 * ordinary stem whether it was resident or not. An independent (reversed)
 * stem advances by what its own lane consumed, residency-gated as always.
 *
 * Returns true if a head reached the end of the song.
 */
ST_XPORT_INLINE bool st_xport_commit(st_stream_t s[], uint32_t tr,
				      const uint32_t used[], const bool resident[],
				      uint32_t frac[], bool prev_valid[],
				      st_xport_diag_t *d, int xdir)
{
	const bool group = st_xport_ordinary(&s[tr]);
	const uint32_t g_used = used[tr];
	const uint32_t g_frac = frac[tr];
	bool eof = false;
	bool any_silent = false;
	uint32_t k;

	for (k = 0u; k < ST_XPORT_STEMS; k++) {
		st_stream_tick_t tk;

		if (s[k].foreign) {
			continue;       /* st83: st_mash_lane_commit() moves this lane */
		}
		if (group && st_xport_ordinary(&s[k])) {
			if (used[k] != g_used) {
				d->used_mismatch++;
			}
			/* st72: ONE RETREAT, as it is one advance. The same
			 * count, from the same lane, to every ordinary stem. */
			tk = (xdir < 0) ? st_stream_retreat_position(&s[k], g_used)
					: st_stream_advance_position(&s[k], g_used);
			frac[k] = g_frac;
			if (!resident[k]) {
				any_silent = true;
			}
		} else {
			tk = st_stream_advance_frames(&s[k], used[k]);
		}
		if (tk == ST_STREAM_TICK_ENDED) {
			eof = true;
		}
		if (tk == ST_STREAM_TICK_START_REACHED) {
			prev_valid[k] = false;
			frac[k]       = 0u;
		}
		if (!resident[k] && s[k].state != ST_STREAM_START_OF_SONG) {
			d->silent_runs[k]++;
			if (++d->silent_now[k] > d->silent_max[k]) {
				d->silent_max[k] = d->silent_now[k];
			}
		} else {
			d->silent_now[k] = 0u;
		}
	}
	d->runs++;
	if (any_silent) {
		d->degraded_runs++;
	}
	return eof;
}

/*
 * THE BACKSTOP. A reversed lane that has run off the front of the loop goes
 * to its last frame, on its own, as before. The ORDINARY stems wrap here
 * only AS A GROUP, only when the master is at or past the boundary, and only
 * when no seamed wrap is pending (st_xport_wrap_jump() owns that case). The
 * group restarts with one fraction. Returns true when the master wrapped.
 */
ST_XPORT_INLINE bool st_xport_backstop(st_stream_t s[], uint32_t tr, uint8_t pend,
					uint32_t lp_lo, uint32_t lp_end, uint32_t lp_hi,
					uint32_t frac[], bool prev_valid[],
					st_xport_diag_t *d)
{
	/* st72: THERE IS NO BACKWARD BACKSTOP, and that is deliberate. This
	 * exists for a boundary the seamed wrap could not have been armed
	 * for: loop_end moved behind the playhead by a resize, or a release
	 * whose fade was still running. Travelling backward the boundary is
	 * loop_start, which no resize moves, and st_xport_wrap_arm() arms at
	 * any distance from it down to zero -- so a group standing on
	 * loop_start with the tape moving is always taken by the seamed wrap,
	 * in the same run. A second path here was written, could not be
	 * reached, and masked a wrong target in the first (the mutation run
	 * showed each hiding the other); it was removed rather than kept. */
	const bool group_due = st_xport_ordinary(&s[tr]) && pend == 0u &&
			       s[tr].song_frame >= lp_end;
	bool master = false;
	uint32_t k;

	for (k = 0u; k < ST_XPORT_STEMS; k++) {
		bool wrapped = false;

		if (s[k].foreign) {
			continue;       /* st83: st_mash_lane_backstop() */
		}
		if (!st_xport_ordinary(&s[k])) {
			/* st82: THE WINDOW'S last frame, lp_hi - 1. Until st82
			 * this was lp_end - 1, the end of the period the MASTER
			 * was in: with the master out past a window just
			 * shortened, a reversed stem that wrapped went to a
			 * frame chosen by the master's playhead, outside the
			 * loop. */
			if (s[k].song_frame < lp_lo && lp_hi > lp_lo) {
				wrapped = st_stream_seek(&s[k], lp_hi - 1u);
				if (wrapped) {
					d->rev_wraps++;
				}
			}
		} else if (group_due) {
			wrapped = st_stream_seek(&s[k], lp_lo);
		}
		if (wrapped) {
			d->seeks++;
			prev_valid[k] = false;
			frac[k]       = 0u;
			if (k == tr) {
				master = true;
			}
		}
	}
	if (master) {
		d->backstops++;
	}
	return master;
}

/*
 * TURN THE GROUP ROUND WITHOUT LOSING ITS PLACE (st72).
 *
 * The resampler's cursor is (frame AT the cursor, fraction travelled towards
 * it from the frame BEHIND). "Behind" is in the direction of travel, so the
 * same audible point has a different spelling each way:
 *
 *     forward    x = P  - 1 + f        (behind is P - 1)
 *     backward   x = P' + 1 - f'       (behind is P' + 1)
 *
 * Turning round is therefore a change of spelling, not a movement:
 *
 *     f != 0     the other end of the SAME interval, and the complement of
 *                the fraction:   P' = P -/+ 1,  f' = 1 - f
 *     f == 0     the cursor is standing exactly on the frame behind it, so
 *                the interval on the far side:  P' = P -/+ 2,  f' = 0
 *
 * Both are their own inverse -- turn twice and (P, f) is bit for bit what it
 * was -- which is what "a thousand direction changes lose nothing" rests on.
 * Leaving the cursor where it is and merely reversing the walk would move
 * the audible point by up to two frames on every turn, always the same way.
 *
 * The carried "frame behind" is the wrong frame after a turn unless f == 0
 * (when it is exactly the frame the new spelling wants), so it is dropped and
 * re-primed from the tape: for the output frames it takes the cursor to reach
 * its next source frame the output holds that frame instead of gliding to it
 * -- less than one source frame of error, at the instant the velocity is
 * passing through zero -- and from there on it is exact again.
 *
 * AT AN EDGE the place cannot always be kept: the group stays inside the loop
 * it is in and inside the song, and gives up its fraction to do so.
 *
 * Every ordinary stem takes the master's new spelling. A reversed stem is
 * independent and is not turned.
 */
ST_XPORT_INLINE void st_xport_turn(st_stream_t s[], uint32_t tr, uint32_t frac[],
				    bool prev_valid[], int to_dir, bool lp_on,
				    uint32_t lp_lo, uint32_t lp_end, st_xport_diag_t *d)
{
	const uint32_t pos = s[tr].song_frame;
	const uint32_t f = frac[tr];
	const uint32_t step = (f != 0u) ? 1u : 2u;
	uint32_t lo = 0u;
	uint32_t hi, npos, nf, k;
	bool keep = (f == 0u);

	if (!st_xport_ordinary(&s[tr]) || s[tr].frames == 0u ||
	    (s[tr].state != ST_STREAM_PLAYING && s[tr].state != ST_STREAM_UNDERRUN)) {
		return;
	}
	hi = s[tr].frames - 1u;
	if (lp_on && pos >= lp_lo && pos < lp_end) {
		lo = lp_lo;
		if (lp_end - 1u < hi) {
			hi = lp_end - 1u;
		}
	}
	nf = (f != 0u) ? (ST_RS_ONE - f) : 0u;
	if (to_dir < 0) {
		if (pos >= lo + step) {
			npos = pos - step;
		} else {
			npos = lo;
			nf = 0u;
			keep = false;
		}
	} else {
		if (pos + step <= hi) {
			npos = pos + step;
		} else {
			npos = hi;
			nf = 0u;
			keep = false;
		}
	}
	for (k = 0u; k < ST_XPORT_STEMS; k++) {
		if (s[k].foreign) {
			continue;       /* st83: another song's lane -- st_mash.h */
		}
		if (!st_xport_ordinary(&s[k])) {
			continue;
		}
		st_stream_nudge(&s[k], npos);
		frac[k] = nf;
		if (!keep) {
			prev_valid[k] = false;
		}
	}
	d->turns++;
}

#endif /* STEMTAPE_PLAYER_TRANSPORT_H_ */
