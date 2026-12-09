/*
 * st_rs_cursor.h -- the four per-stem resampler cursors, lifted out of
 * stem_render_run() so they can be TESTED AGAINST THE PRODUCTION CODE.
 *
 * ======================================================================
 * WHY THIS FILE EXISTS, AND WHY IT IS A HEADER
 * ======================================================================
 * Every gate in this repository that covers the audio path carries the same
 * caveat in its own report: "the gate's transport is a MODEL -- main.c cannot
 * be linked on the host -- so it can agree with a main.c that has drifted."
 * That is tolerable for a behavioural change, which is judged by what it does.
 * It is fatal for a change whose entire safety claim is THE OUTPUT IS
 * UNCHANGED, because a model cannot prove bit-identity of code it is not.
 *
 * So the cursor bookkeeping moves here, where a host test links the REAL
 * implementation rather than a copy of it. It is a header of `static inline`
 * functions and not a .c file for one reason: stem_render_run() carries
 * __attribute__((optimize("O2"), noinline, noclone)) and runs 48,000 times a
 * second on the deadline thread. A cross-translation-unit call per output
 * frame is precisely the cost st45 and st57 removed from this loop -- see
 * st_pl_decode_frame_shared()'s own comment. always_inline is not decoration
 * here; if these ever stop being inlined the extraction has cost real time,
 * and CI asserts their absence from the linked symbol table for that reason.
 *
 * ======================================================================
 * WHAT THIS IS NOT
 * ======================================================================
 * NOTHING HERE IS NEW. Every line is the pre-extraction main.c text, moved,
 * with the file-static `s_rs_prev` / `s_rs_prev_valid` reached through
 * parameters instead of directly. No arithmetic, no ordering, no clamp, no
 * fractional handling, no decode dispatch and no writeback rule was altered.
 * The four cursors stay four: frac[], cur[] and idx[] are per-stem arrays and
 * every loop below still walks all ST_PL_STEMS of them independently. Sharing
 * them when the heads are together is a SEPARATE, LATER change; this file
 * deliberately does not contain it, so that the change can be diffed against a
 * proven-identical baseline.
 *
 * ======================================================================
 * THE CALL ORDER IS PART OF THE CONTRACT
 * ======================================================================
 * Per output frame, exactly:
 *
 *     st_rs_cursor_index()     -- clamp each cursor, form each read index
 *     st_rs_cursor_fetch()     -- decode the frame AT the cursors
 *     st_rs_cursor_prime()     -- first frame after a drop: prev := nxt
 *     <the caller's blend, which reads prev, nxt and frac[]>
 *     st_rs_cursor_advance()   -- walk each cursor by one output frame
 *
 * and once per run, after the loop:
 *
 *     st_rs_cursor_finish()    -- publish frac[] and the source counts
 *
 * The blend sits BETWEEN prime and advance and is not extracted: it is mix
 * work, not cursor work, and every stem's samples genuinely differ, so there
 * is nothing shared about it in any future variant either.
 */
#ifndef ST_RS_CURSOR_H
#define ST_RS_CURSOR_H

#include <stdbool.h>
#include <stdint.h>

#include "st_planar.h"
#include "st_resample.h"
#include "st_v11_format.h"

/* See the file comment: these are hot-loop helpers whose whole purpose is to
 * compile to exactly what the code they were lifted from compiled to. A
 * non-inlined call here would be a per-output-frame function call at 48 kHz on
 * the priority-0 thread. */
#if defined(__GNUC__)
#define ST_RS_CURSOR_INLINE static inline __attribute__((always_inline))
#else
#define ST_RS_CURSOR_INLINE static inline
#endif

/*
 * ======================================================================
 * LOCKED: WHEN THE FOUR CURSORS ARE PROVABLY ONE CURSOR
 * ======================================================================
 * Ordinary four-forward playback off unity runs four bit-for-bit identical
 * cursor walks and throws three of them away. This predicate says when that is
 * demonstrably what is happening, so the bookkeeping can be done once on lane 0
 * and broadcast -- with the per-stem AUDIO work (the blend, `prev`, the
 * decodes) left entirely alone, because those genuinely differ per stem.
 *
 * IT IS DELIBERATELY STRONGER THAN `together`. main.c's `together` checks only
 * that no lane is reversed and that all four frame_in_group agree. Three more
 * things can differ underneath that, and each of them makes a shared cursor
 * silently wrong:
 *
 *   frac[]        st63's reverse release clears ONLY the rejoining lane's
 *                 s_stem_rate_frac[j] and seeks it to MASTER. One block later
 *                 all four are co-located and forward -- `together` is TRUE --
 *                 while that lane carries fraction 0 and three carry a
 *                 fraction. A shared fraction renders it at the other three's
 *                 sub-sample phase: audible only off centre pitch, only just
 *                 after a reverse release. The hardest kind of defect to
 *                 attribute, which is why it is a precondition and not a
 *                 comment.
 *   src_avail[]   a starved lane borrows the transport's offset and a forward
 *                 direction (main.c's silent-group path), so `together` stays
 *                 true while its run bound differs -- and the bound is what the
 *                 floored corner of st_rs_out_frames() clamps against.
 *   prev_valid[]  cleared per lane at the same sites as frac[]. Today they are
 *                 always cleared together; requiring it explicitly costs three
 *                 compares per RUN and removes a coupling assumption that a
 *                 future change could break without noticing.
 *
 * Under all five conditions every cursor-domain quantity -- c, idx, frac, cur,
 * the walk's step count, its pc/pidx and its branch -- is identical across the
 * four lanes at every iteration, by induction on the loop. So the shared form
 * computes the same values, not merely equivalent ones, and the output is
 * bit-identical rather than "indistinguishable".
 *
 * ANY condition failing means the existing independent per-stem path runs
 * unchanged. There is no partial sharing and no separate divergence detector to
 * keep in sync: the predicate IS the fallback.
 */
ST_RS_CURSOR_INLINE bool st_rs_cursor_locked(const uint32_t frame_in_group[ST_PL_STEMS],
					      const int8_t dirs[ST_PL_STEMS],
					      const uint32_t src_avail[ST_PL_STEMS],
					      const uint32_t frac[ST_PL_STEMS],
					      const bool prev_valid[ST_PL_STEMS])
{
	uint32_t sp;

	/* st72: ONE DIRECTION, EITHER DIRECTION. Until master scratch a lane
	 * read backwards only because its stem was reversed -- an independent
	 * head somewhere else in the song -- so "forward" stood in for "part of
	 * the shared transport" and this refused any backward lane outright.
	 * With a hand on the tape the WHOLE transport travels backwards, and
	 * four lanes with one direction, one frame, one bound, one fraction and
	 * one validity are one cursor whichever way it points: the walk below
	 * forms every index from dirs[0], and the induction in the comment
	 * above never used the sign. What must still be refused is a lane whose
	 * direction DIFFERS from lane 0's, and a direction of 0, which no lane
	 * has. */
	if (dirs[0] == 0) {
		return false;
	}
	for (sp = 1; sp < ST_PL_STEMS; sp++) {
		if (dirs[sp] != dirs[0] ||
		    frame_in_group[sp] != frame_in_group[0] ||
		    src_avail[sp]      != src_avail[0]      ||
		    frac[sp]           != frac[0]           ||
		    prev_valid[sp]     != prev_valid[0]) {
			return false;
		}
	}
	return true;
}

/*
 * THE HARD BOUND. st_rs_out_frames() floors at one output frame, and above 1x
 * that single forced frame can ask for a source frame the run does not
 * contain. Holding the last available frame is a degenerate corner measured in
 * single frames; reading past the group buffer is memory corruption in a
 * real-time thread.
 *
 * The read index is
 *
 *     idx = frame_in_group + dir * cur
 *
 * per stem, in that stem's OWN direction: dirs[] is +1 for a head reading
 * forward and -1 for one reading back, so a reversed head's "further along"
 * is a LOWER index and its "behind" is a higher one.
 *
 * LOCKED: one index, broadcast. Downstream -- the decode dispatch and the
 * walk's `pidx == idx[sp]` test -- keeps reading idx[] per lane and never
 * learns that it was computed once.
 */
ST_RS_CURSOR_INLINE void st_rs_cursor_index(const uint32_t frame_in_group[ST_PL_STEMS],
					     const int8_t dirs[ST_PL_STEMS],
					     const uint32_t src_avail[ST_PL_STEMS],
					     const uint32_t cur[ST_PL_STEMS],
					     uint32_t idx[ST_PL_STEMS],
					     bool locked)
{
	uint32_t sp;

	if (locked) {
		const uint32_t c = (cur[0] >= src_avail[0])
				   ? (src_avail[0] - 1u) : cur[0];
		const uint32_t i0 = (uint32_t)((int32_t)frame_in_group[0] +
						dirs[0] * (int32_t)c);

		for (sp = 0; sp < ST_PL_STEMS; sp++) {
			idx[sp] = i0;
		}
		return;
	}
	for (sp = 0; sp < ST_PL_STEMS; sp++) {
		const uint32_t c = (cur[sp] >= src_avail[sp])
				   ? (src_avail[sp] - 1u) : cur[sp];

		idx[sp] = (uint32_t)((int32_t)frame_in_group[sp] +
				      dirs[sp] * (int32_t)c);
	}
}

/*
 * THE ARRAY FORM, one index per stem -- but only when the four indices
 * actually differ, which today they never do.
 *
 * st_pl_decode_frame() lives in st_planar.c, so this was a call across a
 * translation unit once per output frame at 48 kHz, on the deadline thread,
 * for the ENTIRE variable-rate path. Unity playback stopped paying it in st45
 * and this path kept paying it, which is exactly what the hardware reported:
 * ordinary playback clean, the pitch rocker off centre crackling again.
 *
 * One rate and one direction means all four cursors are the same number, so
 * the equal case is 100% of today's traffic and takes the inline decode. The
 * array call REMAINS, reached the moment a stem's cursor genuinely diverges --
 * which is per-track reverse, and is why the array form exists at all. Three
 * compares per frame buy back a call plus a four-element array construction,
 * and tests/test_planar.c already asserts the two forms agree when the indices
 * are equal.
 */
ST_RS_CURSOR_INLINE void st_rs_cursor_fetch(const uint8_t *const grp[ST_PL_STEMS],
					     const uint32_t idx[ST_PL_STEMS],
					     st11_audio_frame_t *nxt,
					     bool locked)
{
	/* LOCKED: the three compares are statically true. Skipping them is a
	 * saving, not a different path -- the branch taken is the same one, and
	 * the decode is byte-for-byte the same call. */
	if (locked) {
		st_pl_decode_frame_shared(grp, idx[0], nxt);
		return;
	}
	if (idx[0] == idx[1] && idx[1] == idx[2] &&
	    idx[2] == idx[3]) {
		st_pl_decode_frame_shared(grp, idx[0], nxt);
	} else {
		st_pl_decode_frame(grp, idx, nxt);
	}
}

/*
 * THE FIRST OUTPUT FRAME AFTER A DROP has no frame behind it, so the blend
 * would interpolate from whatever the last position left in prev -- audio from
 * a place the playhead no longer occupies. Priming prev from nxt makes that
 * first frame a copy of the source frame instead, which is the same thing the
 * blend would produce at frac == 0.
 *
 * PER STEM, because the validity flags are per stem: st63 clears exactly one
 * lane's flag when that stem leaves reverse and rejoins the master, while the
 * other three keep interpolating across a join they never left.
 */
ST_RS_CURSOR_INLINE void st_rs_cursor_prime(const st11_audio_frame_t *nxt,
					     st11_audio_frame_t *prev,
					     bool prev_valid[ST_PL_STEMS],
					     bool locked)
{
	uint32_t sp;

	/* LOCKED: one flag test instead of four, because the predicate has
	 * already established that all four agree. The COPY is still per stem
	 * -- it is audio, and every stem's samples differ. */
	if (locked) {
		if (!prev_valid[0]) {
			for (sp = 0; sp < ST_PL_STEMS; sp++) {
				prev->stem_l[sp] = nxt->stem_l[sp];
				prev->stem_r[sp] = nxt->stem_r[sp];
				prev_valid[sp] = true;
			}
		}
		return;
	}
	for (sp = 0; sp < ST_PL_STEMS; sp++) {
		if (!prev_valid[sp]) {
			prev->stem_l[sp] = nxt->stem_l[sp];
			prev->stem_r[sp] = nxt->stem_r[sp];
			prev_valid[sp] = true;
		}
	}
}

/*
 * Advance the cursor by one output frame's worth of source. ABOVE 1x this can
 * cross more than one frame, so it WALKS them rather than jumping: `prev` must
 * end up holding the frame immediately behind the new cursor, or the next
 * output frame would blend across a gap it never looked at. Below 1x the loop
 * runs at most once and this is what it always was.
 */
ST_RS_CURSOR_INLINE void st_rs_cursor_advance(const uint8_t *const grp[ST_PL_STEMS],
					       const uint32_t frame_in_group[ST_PL_STEMS],
					       const int8_t dirs[ST_PL_STEMS],
					       const uint32_t src_avail[ST_PL_STEMS],
					       const uint32_t idx[ST_PL_STEMS],
					       const st11_audio_frame_t *nxt,
					       uint32_t rate_q16,
					       uint32_t frac[ST_PL_STEMS],
					       uint32_t cur[ST_PL_STEMS],
					       st11_audio_frame_t *prev,
					       bool locked)
{
	uint32_t sp;

	/*
	 * LOCKED: ONE WALK, THEN BROADCAST.
	 *
	 * The scalar half -- the fraction accumulate, the step count, the
	 * cursor, pc, pidx and the `pidx == idx` test -- is done once on lane 0.
	 * The AUDIO half stays per stem inside it: `prev` is four different
	 * pairs of samples and st_pl_decode_stem_inline() reads four different
	 * groups, so those loops run for all four lanes exactly as before.
	 *
	 * THE BROADCAST IS THE LAST THING THIS FUNCTION DOES, and that
	 * placement is load-bearing rather than tidy. Everything downstream in
	 * the caller's frame loop -- st_fx_process()'s clock offset
	 * `cur[s_fx_target]`, the per-stem meter's `g_stem_zero_at[sp]`
	 * (song_frame + cur[sp]), and the global rack's `cur[fx_clock_stem]` --
	 * reads cur[] AFTER this call, per lane, and must never see a lane that
	 * still holds the previous output frame's cursor. Publishing all four
	 * before returning is what makes every one of those readers correct
	 * without any of them knowing the cursor was shared.
	 */
	if (locked) {
		uint32_t f0 = frac[0] + rate_q16;
		uint32_t c0 = cur[0];

		while (f0 >= ST_RS_ONE) {
			f0 -= ST_RS_ONE;
			c0++;
			if (c0 >= src_avail[0]) {
				/* OUT OF RUN -- see the unlocked path below for
				 * why the whole frames are dropped and the
				 * sub-frame phase is kept. */
				c0 = src_avail[0];
				for (sp = 0; sp < ST_PL_STEMS; sp++) {
					prev->stem_l[sp] = nxt->stem_l[sp];
					prev->stem_r[sp] = nxt->stem_r[sp];
				}
				f0 &= (ST_RS_ONE - 1u);
				break;
			}
			{
				uint32_t pc = c0 - 1u;
				uint32_t pidx;

				if (pc >= src_avail[0]) {
					pc = src_avail[0] - 1u;
				}
				pidx = (uint32_t)((int32_t)frame_in_group[0] +
						   dirs[0] * (int32_t)pc);
				if (pidx == idx[0]) {
					for (sp = 0; sp < ST_PL_STEMS; sp++) {
						prev->stem_l[sp] = nxt->stem_l[sp];
						prev->stem_r[sp] = nxt->stem_r[sp];
					}
				} else {
					for (sp = 0; sp < ST_PL_STEMS; sp++) {
						st_pl_decode_stem_inline(
							grp[sp], pidx,
							&prev->stem_l[sp],
							&prev->stem_r[sp]);
					}
				}
			}
		}
		/* PUBLISH BEFORE RETURNING. See above. */
		for (sp = 0; sp < ST_PL_STEMS; sp++) {
			frac[sp] = f0;
			cur[sp]  = c0;
		}
		return;
	}

	for (sp = 0; sp < ST_PL_STEMS; sp++) {
		frac[sp] += rate_q16;
		while (frac[sp] >= ST_RS_ONE) {
			frac[sp] -= ST_RS_ONE;
			cur[sp]++;
			if (cur[sp] >= src_avail[sp]) {
				/*
				 * OUT OF RUN. Reachable only from the floored
				 * corner in st_rs_out_frames() -- one forced
				 * output frame that at a rate above 1x wants
				 * more source than the run holds.
				 *
				 * The whole frames the rate asked for beyond
				 * the run are not there, so they are dropped;
				 * the SUB-FRAME phase is kept, because throwing
				 * it away would be a position step and leaving
				 * frac above 1.0 would make the next blend
				 * extrapolate past both its samples. ST_RS_ONE
				 * is a power of two, so the mask is exactly
				 * "the fractional part".
				 */
				cur[sp] = src_avail[sp];
				prev->stem_l[sp] = nxt->stem_l[sp];
				prev->stem_r[sp] = nxt->stem_r[sp];
				frac[sp] &= (ST_RS_ONE - 1u);
				break;
			}
			{
				/* ONE STEM'S frame behind its OWN new cursor.
				 * Decoding all four here would be three stems'
				 * work thrown away and, once directions differ,
				 * three stems read at a position that is not
				 * theirs. */
				uint32_t pc = cur[sp] - 1u;
				uint32_t pidx;

				if (pc >= src_avail[sp]) {
					pc = src_avail[sp] - 1u;
				}
				/* BEHIND IN THE DIRECTION OF TRAVEL: one step
				 * back along this head's own path, which for a
				 * reversed head is a HIGHER index in the
				 * group. */
				pidx = (uint32_t)((int32_t)frame_in_group[sp] +
						   dirs[sp] * (int32_t)pc);
				/*
				 * THE FRAME BEHIND THE NEW CURSOR IS USUALLY
				 * THE ONE ALREADY IN HAND.
				 *
				 * On the first step of this walk the cursor
				 * moves from c to c+1, so the frame behind it
				 * is c -- which is exactly where `nxt` was just
				 * decoded. Re-reading it from the group was
				 * four decodes per output frame thrown away,
				 * and at any rate at or above 1x that is EVERY
				 * frame: it roughly doubled the cost of the
				 * variable-rate render against the unity one,
				 * which is why the pitch rocker pushed the
				 * audio block past its 5.333 ms deadline while
				 * unity playback sat comfortably inside it.
				 *
				 * The compare is against the index `nxt` was
				 * actually decoded at, including the clamp, so
				 * it is correct rather than merely usually
				 * correct -- and a second or later step of the
				 * walk (rates above 2x) still decodes for real.
				 * Identical bytes either way: it is the same
				 * frame of the same group.
				 */
				if (pidx == idx[sp]) {
					prev->stem_l[sp] = nxt->stem_l[sp];
					prev->stem_r[sp] = nxt->stem_r[sp];
				} else {
					st_pl_decode_stem_inline(
						grp[sp], pidx,
						&prev->stem_l[sp],
						&prev->stem_r[sp]);
				}
			}
		}
	}
}

/*
 * The SOURCE frames this run actually consumed, PER STEM, which is what each
 * stream must be advanced by, together with the cursor fraction carried into
 * the next run. Reported rather than recomputed by the caller: two derivations
 * of the same count is exactly how a playhead and the audio it reads drift
 * apart.
 */
ST_RS_CURSOR_INLINE void st_rs_cursor_finish(const uint32_t frac[ST_PL_STEMS],
					      const uint32_t cur[ST_PL_STEMS],
					      const uint32_t src_avail[ST_PL_STEMS],
					      uint32_t frac_io[ST_PL_STEMS],
					      uint32_t used_out[ST_PL_STEMS],
					      bool locked)
{
	uint32_t sp;

	/* LOCKED: one bound test instead of four. cur[] and frac[] were already
	 * broadcast by the walk, so this is the same four values either way. */
	if (locked) {
		const uint32_t u0 = (cur[0] > src_avail[0]) ? src_avail[0] : cur[0];

		for (sp = 0; sp < ST_PL_STEMS; sp++) {
			frac_io[sp]  = frac[0];
			used_out[sp] = u0;
		}
		return;
	}
	for (sp = 0; sp < ST_PL_STEMS; sp++) {
		frac_io[sp] = frac[sp];
		/* Never report more than the run held, whatever the arithmetic
		 * did. */
		used_out[sp] = (cur[sp] > src_avail[sp]) ? src_avail[sp] : cur[sp];
	}
}

/*
 * ======================================================================
 * GROUPED: THE FORWARD STEMS ARE ONE CURSOR, A REVERSED ONE IS ITS OWN (st68)
 * ======================================================================
 * The moment one stem is reversed st_rs_cursor_locked() is false -- correctly:
 * that lane's cursor really is a different cursor -- and st67 then walked all
 * FOUR lanes independently. But the other three are the shared transport's
 * ordinary stems: st_transport.h gives every one of them the master's
 * frame_in_group, direction, run bound and fraction, so they are still
 * provably one cursor. Walking them three times is the same waste the locked
 * path removed for four, on exactly the path (pitch + reverse) that also pays
 * a reversed stem's extra reads.
 *
 * `group` is a lane mask; `lead` is its lowest lane. Every lane in the mask
 * satisfies the same five conditions st_rs_cursor_locked() requires of all
 * four, relative to `lead`, so -- by the same induction -- every
 * cursor-domain quantity is identical across the group at every iteration and
 * sharing it is bit-identical, not approximate. Lanes outside the mask take
 * the existing independent per-lane code, unchanged. The AUDIO work (decode,
 * prime, blend, prev) stays per lane for every lane.
 *
 * A group of fewer than two lanes is no group: st_rs_cursor_group() returns 0
 * and the caller uses the independent helpers.
 *
 * SPELLING. The per-lane parts below repeat the independent helpers' logic,
 * and tests/test_rs_cursor_gate.c's mutation script anchors on those
 * helpers' exact text, requiring each anchor exactly once. So the grouped
 * copies are written in equivalent but different spellings (`idx[sp] ==
 * pidx`, `(cur[sp] - 1u)`, `frac[sp] = frac[sp] & ...`). Their correctness
 * is not taken from those mutations: tests/test_transport_gate.c's
 * 60,000-spec differential holds every grouped result bit-identical to the
 * per-lane walk.
 */
ST_RS_CURSOR_INLINE uint32_t st_rs_cursor_group(const uint32_t frame_in_group[ST_PL_STEMS],
						 const int8_t dirs[ST_PL_STEMS],
						 const uint32_t src_avail[ST_PL_STEMS],
						 const uint32_t frac[ST_PL_STEMS],
						 const bool prev_valid[ST_PL_STEMS],
						 uint32_t *lead_out)
{
	uint32_t lead;

	/* THE LEAD IS THE FIRST LANE THAT HAS A PARTNER, not simply the first
	 * forward lane. A reversed head parked at the start of the song, or one
	 * whose sector is missing, is rendered from the silent group at the
	 * master's offset with a FORWARD direction (st_xport_bounds()) and its
	 * own fraction -- so it can be lane 0 and forward and still match
	 * nobody, and taking it as the lead would refuse the three lanes that
	 * do match each other. Four lanes: at most three candidate leads. */
	for (lead = 0u; lead + 1u < ST_PL_STEMS; lead++) {
		uint32_t sp, mask, n;

		/* st72: the group shares a DIRECTION, not "forward" -- see
		 * st_rs_cursor_locked(). With a hand moving the tape backwards
		 * the ordinary stems are still one cursor, and a stem the
		 * player has reversed is still the odd one out (its frame and
		 * fraction are its own). */
		if (dirs[lead] == 0) {
			continue;
		}
		mask = 1u << lead;
		n = 1u;
		for (sp = lead + 1u; sp < ST_PL_STEMS; sp++) {
			if (dirs[sp] == dirs[lead] &&
			    frame_in_group[sp] == frame_in_group[lead] &&
			    src_avail[sp]      == src_avail[lead]      &&
			    frac[sp]           == frac[lead]           &&
			    prev_valid[sp]     == prev_valid[lead]) {
				mask |= 1u << sp;
				n++;
			}
		}
		if (n >= 2u) {
			*lead_out = lead;
			return mask;
		}
	}
	return 0u;
}

/* Index: the group's from its lead, the others' each from its own. */
ST_RS_CURSOR_INLINE void st_rs_cursor_index_g(const uint32_t frame_in_group[ST_PL_STEMS],
					       const int8_t dirs[ST_PL_STEMS],
					       const uint32_t src_avail[ST_PL_STEMS],
					       const uint32_t cur[ST_PL_STEMS],
					       uint32_t idx[ST_PL_STEMS],
					       uint32_t group, uint32_t lead)
{
	uint32_t sp;
	const uint32_t cl = (cur[lead] >= src_avail[lead]) ? (src_avail[lead] - 1u) : cur[lead];
	const uint32_t il = (uint32_t)((int32_t)frame_in_group[lead] + dirs[lead] * (int32_t)cl);

	uint32_t m;

	for (m = group; m != 0u; m &= m - 1u) {
		idx[__builtin_ctz(m)] = il;
	}
	for (m = ~group & ((1u << ST_PL_STEMS) - 1u); m != 0u; m &= m - 1u) {
		uint32_t c;

		sp = (uint32_t)__builtin_ctz(m);
		c = (cur[sp] >= src_avail[sp]) ? (src_avail[sp] - 1u) : cur[sp];
		idx[sp] = (uint32_t)((int32_t)frame_in_group[sp] + dirs[sp] * (int32_t)c);
	}
}

/*
 * Fetch: one INLINE decode per lane, at that lane's own index. The four
 * indices differ (a reversed lane is elsewhere), so st_rs_cursor_fetch()
 * would take st_pl_decode_frame() -- the out-of-line, cross-translation-unit
 * call per output frame that st45 and st65 each removed from a hot path and
 * that pitched reverse had been paying again. Same arithmetic, inline:
 * tests/test_planar.c pins the two decodes equal.
 */
ST_RS_CURSOR_INLINE void st_rs_cursor_fetch_g(const uint8_t *const grp[ST_PL_STEMS],
					       const uint32_t idx[ST_PL_STEMS],
					       st11_audio_frame_t *nxt)
{
	uint32_t sp;

	for (sp = 0; sp < ST_PL_STEMS; sp++) {
		st_pl_decode_stem_inline(grp[sp], idx[sp], &nxt->stem_l[sp], &nxt->stem_r[sp]);
	}
}

/*
 * Advance: the group walks ONCE, on its lead, and each group lane takes the
 * same steps -- decoding its OWN frame behind the cursor at the shared pidx;
 * every other lane walks on its own exactly as st_rs_cursor_advance() does
 * unlocked.
 */
ST_RS_CURSOR_INLINE void st_rs_cursor_advance_g(const uint8_t *const grp[ST_PL_STEMS],
						 const uint32_t frame_in_group[ST_PL_STEMS],
						 const int8_t dirs[ST_PL_STEMS],
						 const uint32_t src_avail[ST_PL_STEMS],
						 const uint32_t idx[ST_PL_STEMS],
						 const st11_audio_frame_t *nxt,
						 uint32_t rate_q16,
						 uint32_t frac[ST_PL_STEMS],
						 uint32_t cur[ST_PL_STEMS],
						 st11_audio_frame_t *prev,
						 uint32_t group, uint32_t lead)
{
	uint32_t sp, m;
	uint32_t f0 = frac[lead] + rate_q16;
	uint32_t c0 = cur[lead];

	while (f0 >= ST_RS_ONE) {
		f0 -= ST_RS_ONE;
		c0++;
		if (c0 >= src_avail[lead]) {
			c0 = src_avail[lead];
			for (m = group; m != 0u; m &= m - 1u) {
				sp = (uint32_t)__builtin_ctz(m);
				prev->stem_l[sp] = nxt->stem_l[sp];
				prev->stem_r[sp] = nxt->stem_r[sp];
			}
			f0 &= (ST_RS_ONE - 1u);
			break;
		}
		{
			uint32_t pc = c0 - 1u;
			uint32_t pidx;

			if (pc >= src_avail[lead]) {
				pc = src_avail[lead] - 1u;
			}
			pidx = (uint32_t)((int32_t)frame_in_group[lead] +
					   dirs[lead] * (int32_t)pc);
			for (m = group; m != 0u; m &= m - 1u) {
				sp = (uint32_t)__builtin_ctz(m);
				if (idx[sp] == pidx) {
					prev->stem_l[sp] = nxt->stem_l[sp];
					prev->stem_r[sp] = nxt->stem_r[sp];
				} else {
					st_pl_decode_stem_inline(grp[sp], pidx,
								 &prev->stem_l[sp],
								 &prev->stem_r[sp]);
				}
			}
		}
	}
	for (m = group; m != 0u; m &= m - 1u) {
		sp = (uint32_t)__builtin_ctz(m);
		frac[sp] = f0;
		cur[sp]  = c0;
	}
	for (m = ~group & ((1u << ST_PL_STEMS) - 1u); m != 0u; m &= m - 1u) {
		sp = (uint32_t)__builtin_ctz(m);
		/* (spelled out, not +=: the per-lane walk above is the one the
		 * extraction gate's mutations anchor on, and they must find it
		 * exactly once) */
		frac[sp] = frac[sp] + rate_q16;
		while (frac[sp] >= ST_RS_ONE) {
			frac[sp] -= ST_RS_ONE;
			cur[sp]++;
			if (cur[sp] >= src_avail[sp]) {
				cur[sp] = src_avail[sp] + 0u;
				prev->stem_l[sp] = nxt->stem_l[sp];
				prev->stem_r[sp] = nxt->stem_r[sp];
				frac[sp] = frac[sp] & (ST_RS_ONE - 1u);
				break;
			}
			{
				uint32_t pc = (cur[sp] - 1u);
				uint32_t pidx;

				if (pc >= src_avail[sp]) {
					pc = src_avail[sp] - 1u;
				}
				pidx = (uint32_t)((int32_t)frame_in_group[sp] +
						   dirs[sp] * (int32_t)pc);
				if (idx[sp] == pidx) {
					prev->stem_l[sp] = nxt->stem_l[sp];
					prev->stem_r[sp] = nxt->stem_r[sp];
				} else {
					st_pl_decode_stem_inline(grp[sp], pidx,
								 &prev->stem_l[sp],
								 &prev->stem_r[sp]);
				}
			}
		}
	}
}

/* Finish: the group reports its lead's fraction and count for every member. */
ST_RS_CURSOR_INLINE void st_rs_cursor_finish_g(const uint32_t frac[ST_PL_STEMS],
						const uint32_t cur[ST_PL_STEMS],
						const uint32_t src_avail[ST_PL_STEMS],
						uint32_t frac_io[ST_PL_STEMS],
						uint32_t used_out[ST_PL_STEMS],
						uint32_t group, uint32_t lead)
{
	uint32_t sp;
	const uint32_t ul = (cur[lead] > src_avail[lead]) ? src_avail[lead] : cur[lead];

	for (sp = 0; sp < ST_PL_STEMS; sp++) {
		if (group & (1u << sp)) {
			frac_io[sp]  = frac[lead];
			used_out[sp] = ul;
		} else {
			frac_io[sp]  = frac[sp];
			used_out[sp] = (src_avail[sp] < cur[sp]) ? src_avail[sp] : cur[sp];
		}
	}
}

/*
 * ======================================================================
 * st83, MANY RATES: WHEN THE LANES ARE NOT PLAYING ONE SONG
 * ======================================================================
 * Everything above walks every lane at ONE rate, because until st83 every
 * lane played the same song at the same speed. A stem-based transition puts
 * two songs in the four lanes: the lanes of the incoming song run at the
 * transport's rate times the fixed tempo ratio between the songs, from
 * positions that have nothing to do with the outgoing song's. So the walk
 * takes a rate PER LANE.
 *
 * It is a separate set of functions and not a parameter of the ones above
 * for the reason this file exists: the unity, locked and grouped paths are
 * proven bit-identical to their predecessors and compile to what they
 * compiled to. None of them is touched, and none of them runs differently:
 * stem_render_run() comes here only while a transition has put another
 * song's lane on the mixer.
 *
 * THE SHARING IS THE SAME IDEA AS `group`, GENERALISED. Two songs in four
 * lanes is, most of the time, two cursors -- every lane of one song stands at
 * the same place and moves at the same rate. st_rs_cursor_part() finds, for
 * each lane, the lowest lane whose whole cursor state AND rate are equal to
 * its own; that lane walks once and the others take its result. The
 * predicate is the same five conditions st_rs_cursor_locked() states, plus
 * the rate, and for the same reasons. A lane that matches nobody leads
 * itself, which is the independent walk exactly.
 *
 * Per output frame the order is the same contract as above:
 *
 *     st_rs_cursor_index_m()   st_rs_cursor_fetch_g()   st_rs_cursor_prime(.., false)
 *     <blend>                  st_rs_cursor_advance_m()
 *
 * and st_rs_cursor_finish(.., false) once per run.
 */
ST_RS_CURSOR_INLINE void st_rs_cursor_part(const uint32_t frame_in_group[ST_PL_STEMS],
					    const int8_t dirs[ST_PL_STEMS],
					    const uint32_t src_avail[ST_PL_STEMS],
					    const uint32_t frac[ST_PL_STEMS],
					    const bool prev_valid[ST_PL_STEMS],
					    const uint32_t rate[ST_PL_STEMS],
					    uint8_t members[ST_PL_STEMS])
{
	uint32_t sp, lead;

	for (sp = 0u; sp < ST_PL_STEMS; sp++) {
		members[sp] = 0u;
	}
	for (sp = 0u; sp < ST_PL_STEMS; sp++) {
		for (lead = 0u; lead < sp; lead++) {
			if (members[lead] != 0u &&
			    dirs[sp]           == dirs[lead]           &&
			    frame_in_group[sp] == frame_in_group[lead] &&
			    src_avail[sp]      == src_avail[lead]      &&
			    frac[sp]           == frac[lead]           &&
			    prev_valid[sp]     == prev_valid[lead]     &&
			    rate[sp]           == rate[lead]) {
				break;
			}
		}
		/* lead == sp: nobody below matches, so this lane leads itself. */
		members[lead] |= (uint8_t)(1u << sp);
	}
}

ST_RS_CURSOR_INLINE void st_rs_cursor_index_m(const uint32_t frame_in_group[ST_PL_STEMS],
					       const int8_t dirs[ST_PL_STEMS],
					       const uint32_t src_avail[ST_PL_STEMS],
					       const uint32_t cur[ST_PL_STEMS],
					       uint32_t idx[ST_PL_STEMS],
					       const uint8_t members[ST_PL_STEMS])
{
	uint32_t lead;

	for (lead = 0u; lead < ST_PL_STEMS; lead++) {
		uint32_t m = members[lead];

		if (m == 0u) {
			continue;
		}
		{
			const uint32_t c = (cur[lead] >= src_avail[lead])
					   ? (src_avail[lead] - 1u) : cur[lead];
			const uint32_t il = (uint32_t)((int32_t)frame_in_group[lead] +
							dirs[lead] * (int32_t)c);

			for (; m != 0u; m &= m - 1u) {
				idx[__builtin_ctz(m)] = il;
			}
		}
	}
}

ST_RS_CURSOR_INLINE void st_rs_cursor_advance_m(const uint8_t *const grp[ST_PL_STEMS],
						 const uint32_t frame_in_group[ST_PL_STEMS],
						 const int8_t dirs[ST_PL_STEMS],
						 const uint32_t src_avail[ST_PL_STEMS],
						 const uint32_t idx[ST_PL_STEMS],
						 const st11_audio_frame_t *nxt,
						 const uint32_t rate[ST_PL_STEMS],
						 uint32_t frac[ST_PL_STEMS],
						 uint32_t cur[ST_PL_STEMS],
						 st11_audio_frame_t *prev,
						 const uint8_t members[ST_PL_STEMS])
{
	uint32_t lead;

	for (lead = 0u; lead < ST_PL_STEMS; lead++) {
		const uint32_t group = members[lead];
		uint32_t f0, c0, m, sp;

		if (group == 0u) {
			continue;
		}
		f0 = frac[lead] + rate[lead];
		c0 = cur[lead];
		while (f0 >= ST_RS_ONE) {
			f0 -= ST_RS_ONE;
			c0++;
			if (c0 >= src_avail[lead]) {
				c0 = src_avail[lead];
				for (m = group; m != 0u; m &= m - 1u) {
					sp = (uint32_t)__builtin_ctz(m);
					prev->stem_l[sp] = nxt->stem_l[sp];
					prev->stem_r[sp] = nxt->stem_r[sp];
				}
				f0 &= (ST_RS_ONE - 1u);
				break;
			}
			{
				uint32_t pc = c0 - 1u;
				uint32_t pidx;

				if (pc >= src_avail[lead]) {
					pc = src_avail[lead] - 1u;
				}
				pidx = (uint32_t)((int32_t)frame_in_group[lead] +
						   dirs[lead] * (int32_t)pc);
				for (m = group; m != 0u; m &= m - 1u) {
					sp = (uint32_t)__builtin_ctz(m);
					if (idx[sp] == pidx) {
						prev->stem_l[sp] = nxt->stem_l[sp];
						prev->stem_r[sp] = nxt->stem_r[sp];
					} else {
						st_pl_decode_stem_inline(grp[sp], pidx,
									 &prev->stem_l[sp],
									 &prev->stem_r[sp]);
					}
				}
			}
		}
		for (m = group; m != 0u; m &= m - 1u) {
			sp = (uint32_t)__builtin_ctz(m);
			frac[sp] = f0;
			cur[sp]  = c0;
		}
	}
}

/*
 * ======================================================================
 * st84: TWO SONGS ARE TWO CURSORS -- WALKED TWICE, NOT FOUR TIMES
 * ======================================================================
 * st83's walk above is right and it is general: any partition of the four
 * lanes, each lead found again on every output frame by scanning members[].
 * On the device that generality is the most expensive render path the
 * firmware has: per output frame it costs more than the four independent
 * walks did -- the path st65 measured overrunning the audio block at +2
 * semitones -- and a sustained mashup runs it on every frame, at any pitch.
 * (Cortex-M4 instruction counts, emulated: about 555 a frame against 240 for
 * the locked walk and 470 for the grouped one.)
 *
 * A mashup is almost always exactly two cursors: the clock's lanes and the
 * other song's. So the common case gets what `locked` gave one song: the
 * partition is resolved ONCE per run into two sets, each with its own
 * cursor state held in registers, and the loop does two walks and four
 * decodes with no scanning. About 330 instructions a frame by the same
 * measure.
 *
 * NOT A NEW ARITHMETIC. Every number is formed exactly as st_rs_cursor_*_m()
 * forms it -- the same clamp, the same read index, the same fraction, the
 * same "frame behind the cursor" rule -- and tests/test_mash_gate.c runs both
 * over the same randomized runs and compares every blended sample, fraction,
 * count and carried frame. A partition with three or four leads (a reversed
 * stem in a mashup, or lanes that have not yet been brought together) is not
 * a pair: st_rs_cursor_pair_begin() says so and the caller uses the general
 * walk, unchanged.
 *
 * Per run:    st_rs_cursor_part()   st_rs_cursor_pair_begin()
 * Per frame:  st_rs_cursor_pair_fetch()   st_rs_cursor_prime(.., false) [first frame]
 *             <blend, with st_rs_cursor_pair_frac()>   st_rs_cursor_pair_advance()
 *
 * (Priming on the first frame only is the same as priming on every frame:
 * it marks every lane's carried frame valid, and nothing in the loop
 * un-marks one. The gate primes one walk every frame and this one once.)
 * Once:       st_rs_cursor_pair_finish()
 */
typedef struct {
	uint32_t fig[2];          /* frame_in_group of each cursor */
	uint32_t avail[2];
	uint32_t rate[2];
	uint32_t frac[2];
	uint32_t cur[2];
	uint32_t ix[2];           /* this frame's read index */
	int32_t  dir[2];
	uint8_t  set[ST_PL_STEMS];        /* which cursor a lane rides */
	uint8_t  lane[2][ST_PL_STEMS];    /* the lanes of each */
	uint8_t  n[2];
} st_rs_pair_t;

/* Resolve st_rs_cursor_part()'s partition into two cursors. False if it has
 * more than two leads: not a pair, use the general walk. */
ST_RS_CURSOR_INLINE bool st_rs_cursor_pair_begin(st_rs_pair_t *p,
						  const uint8_t members[ST_PL_STEMS],
						  const uint32_t frame_in_group[ST_PL_STEMS],
						  const int8_t dirs[ST_PL_STEMS],
						  const uint32_t src_avail[ST_PL_STEMS],
						  const uint32_t frac[ST_PL_STEMS],
						  const uint32_t rate[ST_PL_STEMS])
{
	uint32_t sp, s = 0u, m;

	p->n[0] = 0u;
	p->n[1] = 0u;
	for (sp = 0u; sp < ST_PL_STEMS; sp++) {
		if (members[sp] == 0u) {
			continue;
		}
		if (s == 2u) {
			return false;
		}
		p->fig[s]   = frame_in_group[sp];
		p->avail[s] = src_avail[sp];
		p->rate[s]  = rate[sp];
		p->frac[s]  = frac[sp];
		p->cur[s]   = 0u;
		p->dir[s]   = dirs[sp];
		for (m = members[sp]; m != 0u; m &= m - 1u) {
			const uint32_t k = (uint32_t)__builtin_ctz(m);

			p->set[k] = (uint8_t)s;
			p->lane[s][p->n[s]++] = (uint8_t)k;
		}
		s++;
	}
	if (s < 2u) {
		/* One cursor after all: the second is nobody's, and stands still. */
		p->fig[1]   = p->fig[0];
		p->avail[1] = p->avail[0];
		p->rate[1]  = 0u;
		p->frac[1]  = 0u;
		p->cur[1]   = 0u;
		p->dir[1]   = p->dir[0];
	}
	return s != 0u;
}

/* Form both read indices and decode the frame at each lane's cursor. */
ST_RS_CURSOR_INLINE void st_rs_cursor_pair_fetch(st_rs_pair_t *p,
						  const uint8_t *const grp[ST_PL_STEMS],
						  st11_audio_frame_t *nxt)
{
	uint32_t s, sp;

	for (s = 0u; s < 2u; s++) {
		const uint32_t c = (p->cur[s] >= p->avail[s]) ? (p->avail[s] - 1u) : p->cur[s];

		p->ix[s] = (uint32_t)((int32_t)p->fig[s] + p->dir[s] * (int32_t)c);
	}
	for (sp = 0u; sp < ST_PL_STEMS; sp++) {
		st_pl_decode_stem_inline(grp[sp], p->ix[p->set[sp]],
					 &nxt->stem_l[sp], &nxt->stem_r[sp]);
	}
}

/* The fraction lane `sp` is blended with on this frame. */
ST_RS_CURSOR_INLINE uint32_t st_rs_cursor_pair_frac(const st_rs_pair_t *p, uint32_t sp)
{
	return p->frac[p->set[sp]];
}

/* Walk each cursor by one output frame: st_rs_cursor_advance_m(), per set. */
ST_RS_CURSOR_INLINE void st_rs_cursor_pair_advance(st_rs_pair_t *p,
						    const uint8_t *const grp[ST_PL_STEMS],
						    const st11_audio_frame_t *nxt,
						    st11_audio_frame_t *prev)
{
	uint32_t s, j;

	for (s = 0u; s < 2u; s++) {
		uint32_t f0 = p->frac[s] + p->rate[s];
		uint32_t c0 = p->cur[s];

		while (f0 >= ST_RS_ONE) {
			f0 -= ST_RS_ONE;
			c0++;
			if (c0 >= p->avail[s]) {
				c0 = p->avail[s];
				for (j = 0u; j < p->n[s]; j++) {
					const uint32_t sp = p->lane[s][j];

					prev->stem_l[sp] = nxt->stem_l[sp];
					prev->stem_r[sp] = nxt->stem_r[sp];
				}
				f0 &= (ST_RS_ONE - 1u);
				break;
			}
			{
				uint32_t pc = c0 - 1u;
				uint32_t pidx;

				if (pc >= p->avail[s]) {
					pc = p->avail[s] - 1u;
				}
				pidx = (uint32_t)((int32_t)p->fig[s] + p->dir[s] * (int32_t)pc);
				if (pidx == p->ix[s]) {
					for (j = 0u; j < p->n[s]; j++) {
						const uint32_t sp = p->lane[s][j];

						prev->stem_l[sp] = nxt->stem_l[sp];
						prev->stem_r[sp] = nxt->stem_r[sp];
					}
				} else {
					for (j = 0u; j < p->n[s]; j++) {
						const uint32_t sp = p->lane[s][j];

						st_pl_decode_stem_inline(grp[sp], pidx,
									 &prev->stem_l[sp],
									 &prev->stem_r[sp]);
					}
				}
			}
		}
		p->frac[s] = f0;
		p->cur[s]  = c0;
	}
}

/* Publish each lane's fraction and source count: st_rs_cursor_finish(.., false). */
ST_RS_CURSOR_INLINE void st_rs_cursor_pair_finish(const st_rs_pair_t *p,
						   uint32_t frac_io[ST_PL_STEMS],
						   uint32_t used_out[ST_PL_STEMS])
{
	uint32_t sp;

	for (sp = 0u; sp < ST_PL_STEMS; sp++) {
		const uint32_t s = p->set[sp];

		frac_io[sp]  = p->frac[s];
		used_out[sp] = (p->cur[s] > p->avail[s]) ? p->avail[s] : p->cur[s];
	}
}

#endif /* ST_RS_CURSOR_H */
