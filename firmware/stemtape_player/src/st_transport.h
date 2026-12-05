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
} st_xport_diag_t;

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

/* The loop boundary the transport is heading for. Past loop_end (a loop
 * engaged or shortened behind the head) it is the next whole period, so
 * neither engaging nor resizing ever seeks.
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
					uint32_t refill)
{
	uint32_t ahead;

	if (st->reverse) {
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
					uint32_t frac, uint32_t rate_q16)
{
	const uint32_t pos = tr->song_frame;

	if (!lp_on || *pend != 0u || pos < lp_lo || pos >= lp_end ||
	    pos + seam_src < lp_end) {
		return false;
	}
	*jump_to = lp_lo;
	*pend    = kind;
	*seam_lo = lp_lo;
	*seam_hi = lp_end;
	st_seam_begin_in(seam, st_xport_out_to_boundary(lp_end - pos, frac, rate_q16));
	return true;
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
					const st_stream_t *tr, uint32_t seam_hi)
{
	if (pend == 0u) {
		return false;
	}
	return st_seam_jump_due(seam) ||
	       (st_xport_ordinary(tr) && tr->song_frame >= seam_hi);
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
					  uint32_t fis[], int8_t dirs[], uint32_t run_k[])
{
	const uint32_t fis_tr = s[tr].song_frame - needed[tr] * ST11_FRAMES_PER_SECTOR;
	const bool group = st_xport_ordinary(&s[tr]);
	uint32_t run = ST11_FRAMES_PER_SECTOR;
	uint32_t g_rk = 0u;
	uint32_t k;

	if (group) {
		const uint32_t pos = s[tr].song_frame;
		const uint32_t left = (s[tr].frames > pos) ? (s[tr].frames - pos) : 0u;

		g_rk = ST11_FRAMES_PER_SECTOR - fis_tr;
		if (g_rk > left) {
			g_rk = left;
		}
		if (lp_on && pos >= lp_lo && pos < lp_end && g_rk > lp_end - pos) {
			g_rk = lp_end - pos;
		}
	}

	for (k = 0u; k < ST_XPORT_STEMS; k++) {
		const uint32_t pos_k = s[k].song_frame;
		uint32_t rk;

		if (group && st_xport_ordinary(&s[k])) {
			fis[k]   = fis_tr;
			dirs[k]  = 1;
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
					     uint32_t lp_end, uint32_t seam_src)
{
	const uint32_t pos = tr->song_frame;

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
				      st_xport_diag_t *d)
{
	const bool group = st_xport_ordinary(&s[tr]);
	const uint32_t g_used = used[tr];
	const uint32_t g_frac = frac[tr];
	bool eof = false;
	bool any_silent = false;
	uint32_t k;

	for (k = 0u; k < ST_XPORT_STEMS; k++) {
		st_stream_tick_t tk;

		if (group && st_xport_ordinary(&s[k])) {
			if (used[k] != g_used) {
				d->used_mismatch++;
			}
			tk = st_stream_advance_position(&s[k], g_used);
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
					uint32_t lp_lo, uint32_t lp_end,
					uint32_t frac[], bool prev_valid[],
					st_xport_diag_t *d)
{
	const bool group_due = st_xport_ordinary(&s[tr]) && pend == 0u &&
			       s[tr].song_frame >= lp_end;
	bool master = false;
	uint32_t k;

	for (k = 0u; k < ST_XPORT_STEMS; k++) {
		bool wrapped = false;

		if (!st_xport_ordinary(&s[k])) {
			if (s[k].song_frame < lp_lo && lp_end > 0u) {
				wrapped = st_stream_seek(&s[k], lp_end - 1u);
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

#endif /* STEMTAPE_PLAYER_TRANSPORT_H_ */
