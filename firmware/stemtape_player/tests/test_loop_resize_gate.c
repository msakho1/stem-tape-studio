/*
 * test_loop_resize_gate.c -- A LOOP RESIZED WITH THE BUTTONS: EVERY PRESS
 * COUNTS ONCE, THE LOOP STAYS WHERE IT WAS PUT, AND THE AUDIO FOLLOWS (st71).
 *
 * From the st70 hardware session:
 *   - lengthening a loop sounded like the loop moving, and after resizing the
 *     original four-step indication could not be recovered;
 *   - lengthening a loop with a stem reversed produced a feedback-like sound
 *     and then playback stopped until PLAY was pressed.
 *
 * WHAT THIS GATE FOUND, AND HOLDS:
 *
 *   1. A Volume press that ended between the overlay's chord window (120 ms)
 *      and the dispatcher's own settle after it was dropped entirely: about
 *      130..160 ms with PLAY held, about 130..220 ms with FUNCTION held --
 *      the length of an ordinary deliberate press. In st68, st69 and st70
 *      alike (st_vol_route.h). Three presses down and three up could leave
 *      the loop on any division.
 *
 *   2. With the head past a shortened loop's end and less than one period of
 *      song left, the head ran to the end of the song and parked there
 *      INSIDE the active loop: four silent stems, transport "playing", until
 *      PLAY (st_transport.h, st_xport_loop_end()).
 *
 * WHAT IT DID NOT FIND: the feedback-like sound. With the whole production
 * transport under this gate and under a 6000-trial random resize / reverse /
 * pitch fuzz, no sequence repeats a fragment, renders a wrong sample or
 * separates the stems. docs/stem-tape-loop-st71.md says what that leaves.
 *
 * WHAT IS REAL AND WHAT IS MODELLED: exactly as test_reverse_compose_gate.c,
 * whose rig this file reuses -- the production control pass from raw rail
 * readings, driving test_transport_gate.c's machine (the real transport,
 * stream, mailbox, cursor and reverse code; a tape whose samples encode stem
 * and frame). Modelled: the rails, the streamer, the tape. Not here: the FX
 * rack's DSP (the overlay is open and effects are latched in the control
 * cases; what they do to samples is test_fx_gate.c's).
 */

#define RCG_NO_MAIN
#include "test_reverse_compose_gate.c"

#define A_VDOWN  737
#define A_VUP    1825

/* frames in each division at this gate's tempo, shortest first */
static uint32_t div_len(unsigned idx)
{
	return FPB * st_loop_lengths[idx].num / st_loop_lengths[idx].den;
}

static void vol_press(int level, uint32_t ms)
{
	R.ain1 = level;
	run_ms(ms);
	R.ain1 = A_IDLE;
	run_ms(220u);
}

/* Press toward division `want`, one press per step. Bounded: if presses are
 * being lost the gate must FAIL, not wait for ever. */
static bool step_to(unsigned want, uint32_t ms)
{
	unsigned tries = 0;

	while (R.ctl.loop.length_index != want && tries++ < 8u) {
		vol_press(want > R.ctl.loop.length_index ? A_VUP : A_VDOWN, ms);
	}
	return R.ctl.loop.length_index == want && tries <= 4u;
}

/* PLAY held to a loop, FUNCTION latches it, both released. Returns the
 * captured start. */
static uint32_t latch_loop_from_buttons(void)
{
	R.ain0 = T_PLAY;
	run_ms(700u);
	R.fn = true;
	run_ms(120u);
	R.fn = false;
	run_ms(80u);
	R.ain0 = T_IDLE;
	run_ms(200u);
	return R.ctl.loop.start_frame;
}

/* ------------------------------------------------------------------ */
/* 1. CONTROL: every press, of every length, is exactly one step       */
/* ------------------------------------------------------------------ */
static void case_every_press_length(void)
{
	static const char *const mode_name[] = { "FUNCTION held (latched)", "PLAY held (momentary)" };
	static const char *const fx_name[] = { "overlay shut", "overlay open",
					       "overlay open, echo latched",
					       "overlay open, filter held under PLAY" };
	unsigned mode, fx, lost = 0, doubled = 0, moved = 0, wrong_end = 0, combos = 0;
	uint32_t ms, first_lost = 0, first_doubled = 0;

	CASE("every Volume press from 80 ms to 900 ms is exactly one resize; three down "
	     "and three up returns to one bar, in place");
	for (mode = 0; mode < 2u; mode++) {
		/* the fourth FX state needs a Track held without FUNCTION, which
		 * only the PLAY-held loop allows */
		for (fx = 0; fx < (mode == 1u ? 4u : 3u); fx++) {
			for (ms = 80u; ms <= 900u; ms += (ms < 300u ? 10u : 100u)) {
				uint32_t s0, target0;
				uint8_t latch0, macro0[ST_FX_COUNT];
				unsigned i;

				rig_init(0);
				run_ms(900u);
				if (fx >= 1u) {
					fx_chord();
				}
				if (fx == 2u) {
					latch_gesture(ST_FX_ECHO);
				}
				if (mode == 0u) {
					s0 = latch_loop_from_buttons();
					R.fn = true;
					run_ms(150u);
				} else {
					R.ain0 = T_PLAY;
					run_ms(700u);
					s0 = R.ctl.loop.start_frame;
					if (fx == 3u) {
						/* PLAY + Track 1: 1866 on the ladder */
						R.ain0 = 1866;
						run_ms(150u);
						if ((R.fxo.momentary_mask & 0x1u) == 0u) {
							CHECK(false, "setup: the filter is not held "
							      "under PLAY");
						}
					}
				}
				if (R.ctl.loop.length_index != ST_LOOP_LEN_DEFAULT || !C.loop_active) {
					CHECK(false, "setup: %s, %s: no one-bar loop", mode_name[mode],
					      fx_name[fx]);
					continue;
				}
				latch0 = R.fxo.latch_mask;
				target0 = R.fxo.target_stem;
				memcpy(macro0, R.fxo.macro, sizeof(macro0));
				combos++;

				for (i = 0; i < 3u; i++) {
					const uint8_t before = R.ctl.loop.length_index;

					vol_press(A_VDOWN, ms);
					if (R.ctl.loop.length_index == before) {
						lost++;
						if (!first_lost) first_lost = ms;
					} else if (R.ctl.loop.length_index + 1u != before) {
						doubled++;
						if (!first_doubled) first_doubled = ms;
					}
				}
				for (i = 0; i < 3u; i++) {
					const uint8_t before = R.ctl.loop.length_index;

					vol_press(A_VUP, ms);
					if (R.ctl.loop.length_index == before) {
						lost++;
						if (!first_lost) first_lost = ms;
					} else if (R.ctl.loop.length_index != before + 1u) {
						doubled++;
						if (!first_doubled) first_doubled = ms;
					}
				}
				if (R.ctl.loop.start_frame != s0 || C.lp_lo != s0) {
					moved++;
				}
				if (R.ctl.loop.length_index != ST_LOOP_LEN_DEFAULT ||
				    C.lp_hi != s0 + div_len(ST_LOOP_LEN_DEFAULT)) {
					wrong_end++;
				}
				if (R.fxo.latch_mask != latch0 || R.fxo.target_stem != target0 ||
				    memcmp(macro0, R.fxo.macro, sizeof(macro0)) != 0) {
					CHECK(false, "%s, %s, %u ms: a resize press changed FX state "
					      "(latch 0x%x->0x%x target %u->%u)", mode_name[mode],
					      fx_name[fx], (unsigned)ms, latch0, R.fxo.latch_mask,
					      (unsigned)target0, (unsigned)R.fxo.target_stem);
				}
				if (R.half != 0 || R.play_taps != 0 || R.reverse_toggles != 0 ||
				    R.solo_seen != 0u) {
					CHECK(false, "%s, %s, %u ms: a resize press leaked (pitch %+d, "
					      "play taps %d, reverse %d, solo 0x%x)", mode_name[mode],
					      fx_name[fx], (unsigned)ms, R.half, R.play_taps,
					      R.reverse_toggles, R.solo_seen);
				}
			}
		}
	}
	CHECK(combos == 7u * 29u, "setup: %u combinations ran", combos);
	CHECK(lost == 0u, "%u presses did nothing (first at %u ms) -- st68..st70 lost every "
	      "press that ended between the chord window and the dispatcher's settle", lost,
	      (unsigned)first_lost);
	CHECK(doubled == 0u, "%u presses moved more than one division (first at %u ms)",
	      doubled, (unsigned)first_doubled);
	CHECK(moved == 0u, "the loop start moved in %u of %u sequences", moved, combos);
	CHECK(wrong_end == 0u, "%u of %u sequences did not end back on one bar at the original "
	      "position", wrong_end, combos);
}

/* Both ends clamp; a press beyond them is not a resize and is not anything
 * else either. */
static void case_ends_clamp(void)
{
	uint32_t s0;
	unsigned i;

	CASE("the four divisions, in order, and both ends clamp");
	rig_init(0);
	run_ms(900u);
	s0 = latch_loop_from_buttons();
	R.fn = true;
	run_ms(150u);
	CHECK(C.lp_lo == s0 && C.lp_hi == s0 + div_len(3u), "one bar to start with: [%u, %u)",
	      (unsigned)C.lp_lo, (unsigned)C.lp_hi);
	vol_press(A_VUP, 150u);
	CHECK(R.ctl.loop.length_index == 3u && C.lp_hi == s0 + div_len(3u),
	      "Vol+ at one bar: still one bar");
	for (i = 3u; i > 0u; i--) {
		vol_press(A_VDOWN, 150u);
		CHECK(R.ctl.loop.length_index == i - 1u && C.lp_lo == s0 &&
		      C.lp_hi == s0 + div_len(i - 1u),
		      "Vol-: division %u, [%u, %u) -- half the length, same start", i - 1u,
		      (unsigned)C.lp_lo, (unsigned)C.lp_hi);
	}
	vol_press(A_VDOWN, 150u);
	CHECK(R.ctl.loop.length_index == 0u && C.lp_hi == s0 + div_len(0u),
	      "Vol- at 1/8 bar: still 1/8 bar");
	for (i = 0u; i < 3u; i++) {
		vol_press(A_VUP, 150u);
		CHECK(R.ctl.loop.length_index == i + 1u && C.lp_lo == s0 &&
		      C.lp_hi == s0 + div_len(i + 1u),
		      "Vol+: division %u, [%u, %u) -- twice the length, same start", i + 1u,
		      (unsigned)C.lp_lo, (unsigned)C.lp_hi);
	}
	CHECK(R.half == 0 && R.play_taps == 0, "no pitch step and no transport tap");
	R.fn = false;
	run_ms(200u);
}

/* ------------------------------------------------------------------ */
/* 2. AUDIO: what is actually looping                                  */
/* ------------------------------------------------------------------ */

/* Watch the master across two wraps and report the span it covered. */
static bool measure_lap(uint32_t *lo_seen, uint32_t *hi_seen)
{
	uint32_t w0 = D.wraps + D.backstops, guard = 0;
	uint32_t lo = UINT32_MAX, hi = 0u;

	/* let the lap in progress when the window changed finish */
	while (D.wraps + D.backstops == w0 && guard++ < 6000u) {
		run_ms(4u);
	}
	w0 = D.wraps + D.backstops;
	guard = 0u;
	while (D.wraps + D.backstops < w0 + 2u && guard++ < 12000u) {
		const uint32_t m = master();

		if (m < lo) lo = m;
		if (m > hi) hi = m;
		step(1u);
		R.t_us += BLOCK_US;
		while (R.next_pass_us <= R.t_us) {
			control_pass();
		}
	}
	*lo_seen = lo;
	*hi_seen = hi;
	return D.wraps + D.backstops >= w0 + 2u;
}

static void check_window(const char *what, uint32_t s0, unsigned idx)
{
	const uint32_t len = div_len(idx);
	uint32_t lo, hi;
	const bool ok = measure_lap(&lo, &hi);

	CHECK(ok, "%s: division %u: the loop stopped wrapping", what, idx);
	if (!ok) {
		return;
	}
	/* one audio block at +5 semitones is about 342 source frames */
	CHECK(lo >= s0 && lo < s0 + 700u,
	      "%s: division %u: the loop starts at %u, it was put at %u", what, idx,
	      (unsigned)lo, (unsigned)s0);
	/* <=: between two blocks the head may be standing ON the boundary, about
	 * to wrap; it never renders the frame there (check_invariants) */
	CHECK(hi <= s0 + len && hi + 700u >= s0 + len,
	      "%s: division %u: the loop runs to %u, its end is %u (length %u)", what, idx,
	      (unsigned)hi, (unsigned)(s0 + len), (unsigned)len);
}

static void no_head_parked(const char *what)
{
	uint32_t k;

	for (k = 0; k < NS; k++) {
		CHECK(S[k].state != ST_STREAM_END_OF_SONG,
		      "%s: stem %u is parked at the END OF THE SONG inside a loop", what,
		      (unsigned)k);
	}
	CHECK(R.play_taps == 0, "%s: the transport was toggled %d time(s)", what, R.play_taps);
	CHECK(C.loop_active, "%s: the loop is no longer active", what);
}

static void case_audio_follows(int half, bool momentary)
{
	static const unsigned seq[] = { 2u, 1u, 0u, 1u, 2u, 3u, 2u, 3u };
	char what[64];
	uint32_t s0;
	unsigned i, idx = 3u;

	snprintf(what, sizeof(what), "%s loop, pitch %+d", momentary ? "momentary" : "latched", half);
	CASE(what);
	rig_init(half);
	run_ms(1500u);
	if (momentary) {
		R.ain0 = T_PLAY;
		run_ms(700u);
		s0 = R.ctl.loop.start_frame;
	} else {
		s0 = latch_loop_from_buttons();
		R.fn = true;
		run_ms(150u);
	}
	check_window(what, s0, 3u);
	for (i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
		vol_press(seq[i] > idx ? A_VUP : A_VDOWN, 100u + 40u * i);
		idx = seq[i];
		CHECK(R.ctl.loop.length_index == idx, "%s: step %u did not reach division %u", what,
		      i, idx);
		check_window(what, s0, idx);
		no_head_parked(what);
	}
	check_invariants(what);
	CHECK(O.laps > 8u && O.lap_long_max == 0u,
	      "%s: %u laps measured by the transport's own counter, longest overshoot %u "
	      "frames", what, (unsigned)O.laps, (unsigned)O.lap_long_max);
	if (momentary) {
		R.ain0 = T_IDLE;
	} else {
		R.fn = false;
		run_ms(100u);
		R.ain0 = T_PLAY;
		run_ms(160u);
		R.ain0 = T_IDLE;
	}
	run_ms(400u);
	CHECK(!C.loop_active, "%s: the loop did not release", what);
	check_all_audible(what);
	CHECK(R.half == half && R.play_taps == 0, "%s: pitch or transport changed", what);
}

/* ------------------------------------------------------------------ */
/* 3. WITH A STEM REVERSED                                             */
/* ------------------------------------------------------------------ */
static void case_resize_with_a_reversed_stem(int half, unsigned rev_stem, uint32_t rev_delay_ms)
{
	/* down to 1/8, then every expansion, then mixed */
	static const unsigned seq[] = { 2u, 1u, 0u, 1u, 2u, 3u, 1u, 3u, 0u, 3u };
	char what[80];
	uint32_t s0, guard;
	unsigned i, idx = 3u;

	snprintf(what, sizeof(what), "stem %u reversed %u ms into the lap, pitch %+d", rev_stem + 1u,
		 (unsigned)rev_delay_ms, half);
	CASE(what);
	rig_init(half);
	run_ms(1500u);
	s0 = latch_loop_from_buttons();
	guard = 0u;
	while (D.wraps < 1u && guard++ < 4000u) {
		run_ms(8u);
	}
	run_ms(rev_delay_ms);
	reverse_gesture(rev_stem);
	CHECK(S[rev_stem].reverse && n_reversed() == 1u, "%s: setup -- the stem is reversed",
	      what);
	R.fn = true;
	run_ms(150u);

	for (i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
		const bool longer = seq[i] > idx;
		const uint64_t stalled0 = O.stalled_blocks, blocks0 = O.blocks;
		const uint32_t rev0 = O.rev_checked, runs0 = D.runs;
		char w2[120];

		snprintf(w2, sizeof(w2), "%s, %s to division %u", what,
			 longer ? "LENGTHENED" : "shortened", seq[i]);
		CHECK(step_to(seq[i], 150u), "%s: the presses did not reach it (at %u)", w2,
		      (unsigned)R.ctl.loop.length_index);
		idx = R.ctl.loop.length_index;
		check_window(w2, s0, idx);
		run_ms(1200u);
		no_head_parked(w2);
		check_invariants(w2);
		CHECK(S[rev_stem].reverse, "%s: the stem is no longer reversed", w2);
		CHECK(S[rev_stem].state != ST_STREAM_START_OF_SONG,
		      "%s: the reversed stem ran out of the loop to the start of the song", w2);
		/* once it has wrapped inside the new window it stays inside it */
		CHECK(S[rev_stem].song_frame >= s0 && S[rev_stem].song_frame < s0 + div_len(3u),
		      "%s: the reversed stem is at %u, outside anything this loop has been "
		      "[%u, %u)", w2, (unsigned)S[rev_stem].song_frame, (unsigned)s0,
		      (unsigned)(s0 + div_len(3u)));
		CHECK(O.rev_checked > rev0, "%s: the reversed stem stopped sounding", w2);
		CHECK(forward_stems_together(), "%s: the forward stems separated", w2);
		/* nothing here may repeat a sliver of tape or grind the transport */
		CHECK((O.stalled_blocks - stalled0) * 10u <= (O.blocks - blocks0),
		      "%s: %u of %u blocks stalled", w2, (unsigned)(O.stalled_blocks - stalled0),
		      (unsigned)(O.blocks - blocks0));
		CHECK((D.runs - runs0) <= 8u * (uint32_t)(O.blocks - blocks0),
		      "%s: %u render runs over %u blocks", w2, (unsigned)(D.runs - runs0),
		      (unsigned)(O.blocks - blocks0));
	}
	R.fn = false;
	run_ms(200u);
	reverse_gesture(rev_stem);
	CHECK(n_reversed() == 0u && S[rev_stem].song_frame == master(),
	      "%s: release did not rejoin the master", what);
	run_ms(1200u);
	check_invariants(what);
	check_all_audible(what);
	CHECK(R.half == half && R.play_taps == 0 && C.loop_active,
	      "%s: pitch, transport or the loop changed", what);
}

/* ------------------------------------------------------------------ */
/* 4. THE EDGES OF THE SONG                                            */
/* ------------------------------------------------------------------ */
static void case_end_of_song(int half)
{
	char what[64];
	uint32_t s0, guard;
	unsigned attempt, beyond = 0;

	snprintf(what, sizeof(what), "a loop in the song's last bar, pitch %+d", half);
	CASE(what);
	for (attempt = 0; attempt < 6u; attempt++) {
		rig_init(half);
		/* PLAY goes down about 0.9 bar before the end: the one-bar
		 * window is clamped to the song end */
		guard = 0u;
		while (master() + (FPB * 4u * 9u) / 10u < SONG_FRAMES + attempt * 2500u &&
		       guard++ < 40000u) {
			run_ms(4u);
		}
		s0 = latch_loop_from_buttons();
		CHECK(C.loop_active && C.lp_hi == SONG_FRAMES && C.lp_lo == s0,
		      "%s #%u: setup -- the window is clamped to the song end [%u, %u)", what,
		      attempt, (unsigned)C.lp_lo, (unsigned)C.lp_hi);
		R.fn = true;
		run_ms(150u);
		/* shorten with the head in the part being cut off: the next
		 * whole period then lies beyond the song. Wait for the head to
		 * come round, then press so the resize lands just past the
		 * half-bar point. */
		{
			const uint32_t w0 = D.wraps + D.backstops;
			uint32_t at = 0u;

			guard = 0u;
			while (D.wraps + D.backstops == w0 && guard++ < 6000u) {
				run_ms(4u);
			}
			guard = 0u;
			while (master() + 2000u < s0 + FPB * 2u && guard++ < 6000u) {
				run_ms(4u);
			}
			R.ain1 = A_VDOWN;
			guard = 0u;
			/* (where the head was on the pass BEFORE the one the
			 * resize landed on: st82 brings it back at once) */
			while (R.ctl.loop.length_index == 3u && guard++ < 100u) {
				at = master();
				run_ms(8u);
			}
			R.ain1 = A_IDLE;
			CHECK(R.ctl.loop.length_index == 2u, "%s #%u: setup -- the press did not "
			      "resize", what, attempt);
			if (at >= C.lp_hi && at < SONG_FRAMES &&
			    C.lp_lo + 2u * (C.lp_hi - C.lp_lo) > SONG_FRAMES) {
				beyond++;
			}
		}
		run_ms(3000u);
		no_head_parked(what);
		CHECK(master() >= s0 && master() < C.lp_hi,
		      "%s #%u: the head is at %u, the loop is [%u, %u), the song ends at %u", what,
		      attempt, (unsigned)master(), (unsigned)C.lp_lo, (unsigned)C.lp_hi,
		      (unsigned)SONG_FRAMES);
		check_window(what, s0, 2u);
		vol_press(A_VUP, 150u);
		run_ms(2500u);
		no_head_parked(what);
		check_invariants(what);
		R.fn = false;
		run_ms(100u);
	}
	CHECK(beyond >= 4u, "%s: only %u of 6 attempts shortened the loop with the head beyond "
	      "its new end and less than a period of song left", what, beyond);
}

static void case_start_of_song(void)
{
	const char *what = "a loop that starts 0.2 s into the song, a stem reversed";
	static const unsigned seq[] = { 1u, 3u, 0u, 2u, 3u };
	uint32_t s0;
	unsigned i, idx = 3u;

	CASE(what);
	rig_init(0);
	run_ms(200u);
	s0 = latch_loop_from_buttons();
	CHECK(s0 < 12000u, "setup: the loop starts at frame %u", (unsigned)s0);
	reverse_gesture(2u);
	R.fn = true;
	run_ms(150u);
	for (i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
		CHECK(step_to(seq[i], 150u), "%s: the presses did not reach division %u", what,
		      seq[i]);
		idx = R.ctl.loop.length_index;
		run_ms(1500u);
		no_head_parked(what);
		CHECK(S[2].state != ST_STREAM_START_OF_SONG && S[2].song_frame >= s0,
		      "%s: the reversed stem left the loop for the start of the song (%u)", what,
		      (unsigned)S[2].song_frame);
		check_window(what, s0, idx);
	}
	check_invariants(what);
}

/* ------------------------------------------------------------------ */
/* 5. ONE STEM'S STORAGE SLOW                                          */
/* ------------------------------------------------------------------ */
static void case_asymmetric_storage(void)
{
	const char *what = "one stem's reads three times the worst case, a stem reversed";
	static const unsigned seq[] = { 1u, 3u, 0u, 3u, 2u, 3u };
	uint32_t s0;
	unsigned i, idx = 3u;

	CASE(what);
	rig_init(2);
	run_ms(1500u);
	s0 = latch_loop_from_buttons();
	reverse_gesture(3u);
	R.fn = true;
	run_ms(150u);
	for (i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
		ST.read_us[1] = 3u * ST_LAT_READ_WORST_US;
		CHECK(step_to(seq[i], 150u), "%s: the presses did not reach division %u", what,
		      seq[i]);
		idx = R.ctl.loop.length_index;
		run_ms(1500u);
		ST.read_us[1] = ST_LAT_READ_TYP_US;
		run_ms(600u);
		no_head_parked(what);
		check_window(what, s0, idx);
		CHECK(forward_stems_together(), "%s: the forward stems separated", what);
	}
	/* a slow stem may be silent while it is slow; it may not be wrong */
	CHECK(O.sample_bad == 0u && O.rev_bad == 0u && O.cross_bad == 0u && O.idx_bad == 0u &&
	      D.pos_repairs == 0u && D.frac_repairs == 0u && O.ring_violations == 0u,
	      "%s: a wrong sample or a separated stem (sample %u rev %u cross %u idx %u pos %u "
	      "frac %u ring %u)", what, (unsigned)O.sample_bad, (unsigned)O.rev_bad,
	      (unsigned)O.cross_bad, (unsigned)O.idx_bad, (unsigned)D.pos_repairs,
	      (unsigned)D.frac_repairs, (unsigned)O.ring_violations);
	check_all_audible(what);
}

static unsigned g_anchor_cases;

/* ------------------------------------------------------------------ */
/* 6. THE LOOP ANCHOR (st82): EXACT SOURCE FRAMES                      */
/* ------------------------------------------------------------------ */
/*
 * Hardware, st81: "resizing an active loop changes its musical position.
 * When shortening a loop and subsequently restoring its original length, the
 * resulting loop contains a different section of the song."
 *
 * Everything above this line passed on st81, and st81 did that. What those
 * cases ask is where the WINDOW is, and whether the head comes round inside
 * it eventually -- to within 700 frames. What was wrong was neither: the
 * window never moved, and for up to a whole new length after a loop was
 * shortened the transport played a slice of the song chosen by where the
 * PLAYHEAD was, outside the loop that had been asked for (st_transport.h, THE
 * LOOP ANCHOR).
 *
 * So these ask the other question, of every frame that is rendered: WHICH
 * SOURCE FRAME IS IT. The rig records the lowest and highest tape frame each
 * audible lane played and every frame it played from outside the window the
 * control thread has published, and where every loop jump started and landed
 * (test_transport_gate.c, obs_reset()).
 */

/* frames a resize may still render from outside the window: the fade of the
 * wrap that brings the group back, on every ordinary lane */
#define PULL_FRAMES (ST_SEAM_FRAMES * NS)

/* One whole lap of division `idx`, watched frame by frame. */
static void check_exact(const char *what, uint32_t s0, unsigned idx, bool unity)
{
	const uint32_t len = div_len(idx);
	uint32_t guard = 0u;

	/* from wherever the head is, to its second wrap from here: every frame
	 * of the window has then been played at least once, at any pitch */
	obs_reset();
	while (O.jump_n[0] < 2u && guard++ < 4000u) {
		run_ms(4u);
	}
	CHECK(C.loop_active && C.lp_lo == s0 && C.lp_hi == s0 + len,
	      "%s: division %u: the published window is [%u, %u), the anchor is %u and the "
	      "length %u", what, idx, (unsigned)C.lp_lo, (unsigned)C.lp_hi, (unsigned)s0,
	      (unsigned)len);
	CHECK(O.out_win[0] == 0u && O.out_win[1] == 0u,
	      "%s: division %u: %u forward and %u reversed frames were played from OUTSIDE "
	      "[%u, %u)", what, idx, (unsigned)O.out_win[0], (unsigned)O.out_win[1],
	      (unsigned)s0, (unsigned)(s0 + len));
	if (unity) {
		CHECK(O.src_lo[0] == s0 && O.src_hi[0] == s0 + len - 1u,
		      "%s: division %u: THE LOOP PLAYED SOURCE FRAMES %u .. %u; it is %u .. %u",
		      what, idx, (unsigned)O.src_lo[0], (unsigned)O.src_hi[0], (unsigned)s0,
		      (unsigned)(s0 + len - 1u));
		CHECK(O.jump_n[0] >= 1u && O.jump_from_lo[0] == s0 + len &&
		      O.jump_from_hi[0] == s0 + len,
		      "%s: division %u: %u wraps, taken from %u .. %u; the end is %u", what, idx,
		      (unsigned)O.jump_n[0], (unsigned)O.jump_from_lo[0],
		      (unsigned)O.jump_from_hi[0], (unsigned)(s0 + len));
	} else {
		/* off unity the cursor steps more than a frame at a time */
		CHECK(O.src_lo[0] >= s0 && O.src_lo[0] <= s0 + 2u &&
		      O.src_hi[0] <= s0 + len - 1u && O.src_hi[0] + 3u >= s0 + len,
		      "%s: division %u: the loop played source frames %u .. %u; it is %u .. %u",
		      what, idx, (unsigned)O.src_lo[0], (unsigned)O.src_hi[0], (unsigned)s0,
		      (unsigned)(s0 + len - 1u));
	}
	CHECK(O.jump_n[0] >= 1u && O.jump_to_lo[0] == s0 && O.jump_to_hi[0] == s0,
	      "%s: division %u: a wrap landed on %u .. %u; the anchor is %u", what, idx,
	      (unsigned)O.jump_to_lo[0], (unsigned)O.jump_to_hi[0], (unsigned)s0);
	CHECK(O.jump_n[1] == 0u, "%s: division %u: the head was brought back %u times with "
	      "nothing resized", what, idx, (unsigned)O.jump_n[1]);
	if (n_reversed() != 0u) {
		/* (a reversed lane is silent for a moment after its own wrap,
		 * so it is held to the window, not to every frame of it) */
		CHECK(O.src_n[1] != 0u && O.src_lo[1] >= s0 && O.src_hi[1] <= s0 + len - 1u,
		      "%s: division %u: the reversed stem played source frames %u .. %u "
		      "(%u of them); the loop is %u .. %u", what, idx, (unsigned)O.src_lo[1],
		      (unsigned)O.src_hi[1], (unsigned)O.src_n[1], (unsigned)s0,
		      (unsigned)(s0 + len - 1u));
	}
	CHECK(forward_stems_together(), "%s: division %u: the forward stems separated", what,
	      idx);
}

/* To the first wrap of the loop that is running, then `phase_ms` on. */
static void to_phase(uint32_t phase_ms)
{
	const uint32_t w0 = D.wraps + D.backstops;
	uint32_t guard = 0u;

	while (D.wraps + D.backstops == w0 && guard++ < 6000u) {
		run_ms(4u);
	}
	run_ms(phase_ms);
}

/* 1 bar -> 1/2 -> 1/4 -> 1/8 -> 1/4 -> 1/2 -> 1 bar, from `phase_ms` into the
 * lap. `settle`: stop at every step and watch a whole lap of it. Otherwise the
 * presses follow one another as a hand makes them, and only the end is
 * watched -- with everything in between counted. */
static void case_reported_sequence(int half, bool momentary, int rev_stem, uint32_t phase_ms,
				   bool settle)
{
	static const unsigned seq[] = { 2u, 1u, 0u, 1u, 2u, 3u };
	char what[112];
	uint32_t s0, pulls0, outside, pulls;
	unsigned i, shortenings = 0;

	snprintf(what, sizeof(what), "1 bar to 1/8 and back, %s, pitch %+d, %s, %u ms into the lap%s",
		 momentary ? "momentary" : "latched", half,
		 rev_stem < 0 ? "all forward" : "a stem reversed", (unsigned)phase_ms,
		 settle ? ", every step watched" : ", pressed straight through");
	if (g_anchor_cases++ == 0u || (!settle && phase_ms == 0u) || rev_stem >= 0) {
		CASE(what);
	}
	rig_init(half);
	run_ms(1500u);
	if (momentary) {
		R.ain0 = T_PLAY;
		run_ms(700u);
		s0 = R.ctl.loop.start_frame;
	} else {
		s0 = latch_loop_from_buttons();
	}
	if (rev_stem >= 0) {
		/* (reverse needs FUNCTION, so only a latched loop can have it) */
		to_phase(300u);
		reverse_gesture((unsigned)rev_stem);
		CHECK(S[rev_stem].reverse && n_reversed() == 1u, "%s: setup -- reversed", what);
	}
	to_phase(phase_ms);
	if (!momentary) {
		R.fn = true;
		run_ms(150u);
	}
	CHECK(C.lp_lo == s0 && C.lp_hi == s0 + div_len(3u), "%s: setup -- one bar at %u", what,
	      (unsigned)s0);
	obs_reset();
	pulls0 = D.resize_pulls;
	outside = 0u;
	for (i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
		const bool shorter = seq[i] < R.ctl.loop.length_index;
		const uint32_t p0 = D.resize_pulls;

		vol_press(shorter ? A_VDOWN : A_VUP, settle ? 150u : 120u);
		CHECK(R.ctl.loop.length_index == seq[i], "%s: step %u did not reach division %u",
		      what, i, seq[i]);
		/* THE ANCHOR, in the window itself */
		CHECK(C.lp_lo == s0 && C.lp_hi == s0 + div_len(seq[i]),
		      "%s: step %u: the window is [%u, %u); the anchor is %u", what, i,
		      (unsigned)C.lp_lo, (unsigned)C.lp_hi, (unsigned)s0);
		/* LENGTHENING MOVES NOTHING */
		CHECK(shorter || D.resize_pulls == p0,
		      "%s: step %u LENGTHENED the loop and the head was moved", what, i);
		/* ...and by now -- 220 ms after the button came up -- every head
		 * is inside it */
		CHECK(master() >= s0 && master() < s0 + div_len(seq[i]),
		      "%s: step %u: the head is at %u, the loop is [%u, %u)", what, i,
		      (unsigned)master(), (unsigned)s0, (unsigned)(s0 + div_len(seq[i])));
		outside += O.out_win[0] + O.out_win[1];
		shortenings += shorter ? 1u : 0u;
		if (settle) {
			check_exact(what, s0, seq[i], half == 0);
		}
		obs_reset();
	}
	pulls = D.resize_pulls - pulls0;
	/* WHAT WAS HEARD FROM OUTSIDE THE LOOP, start to finish: at most one
	 * fade for each shortening -- the one that brings the head back, or the
	 * rest of a lap's own, already running when the press landed. st81
	 * played tens of thousands of frames from out there. */
	CHECK(outside <= shortenings * PULL_FRAMES && (pulls != 0u || outside <= PULL_FRAMES),
	      "%s: %u FRAMES WERE PLAYED FROM OUTSIDE THE LOOP while it was resized (%u "
	      "shortenings, the head brought back %u times: at most %u)", what,
	      (unsigned)outside, shortenings, (unsigned)pulls,
	      (unsigned)(shortenings * PULL_FRAMES));
	CHECK(pulls <= 3u, "%s: three shortenings, and the head was brought back %u times",
	      what, (unsigned)pulls);
	/* AND RESTORED: the bar it started as, frame for frame */
	check_exact(what, s0, 3u, half == 0);
	check_exact(what, s0, 3u, half == 0);
	check_invariants(what);
	no_head_parked(what);
	if (momentary) {
		R.ain0 = T_IDLE;
	} else {
		R.fn = false;
	}
	run_ms(300u);
	CHECK(R.half == half && R.play_taps == 0, "%s: pitch or transport changed", what);
}

/* THE TRANSPORT'S RULE, WITH NO BUTTONS: the window written as main.c's
 * stem_ctl_apply() writes it, the tape going either way. */
static void anchor_machine(int half, uint32_t start_ms)
{
	rig_init(half);
	ST.avail_us = 400000u;                 /* storage is not the subject */
	step((start_ms * 1000u) / BLOCK_US);
}

static void case_every_phase_forward(int half)
{
	char what[96];
	unsigned from, to, moved = 0, stayed = 0;
	uint32_t ph;

	snprintf(what, sizeof(what), "a loop shortened at every phase, tape forward, pitch %+d",
		 half);
	CASE(what);
	for (from = 1u; from < ST_LOOP_LEN_COUNT; from++) {
		for (to = 0u; to < from; to++) {
			for (ph = 0u; ph < div_len(from); ph += 1877u) {
				uint32_t s0, guard = 0u, pos, pulls0;
				const bool beyond = ph >= div_len(to) + 600u;

				/* (within a fade of the old end the lap's own wrap is
				 * already running, and brings the head back itself) */
				if (ph + 600u >= div_len(from)) {
					continue;
				}

				anchor_machine(half, 900u);
				s0 = master() - 400u;
				loop_on(s0, s0 + div_len(from));
				/* once round, so this is no longer the lap it was
				 * entered on, then to the phase */
				while (D.wraps == 0u && guard++ < 4000u) {
					step(1u);
				}
				guard = 0u;
				while (master() < s0 + ph && guard++ < 4000u) {
					step(1u);
				}
				if (!beyond && master() + 600u >= s0 + div_len(to)) {
					continue;       /* too near the new end to call */
				}
				pos = master();
				pulls0 = D.resize_pulls;
				obs_reset();
				C.lp_hi = s0 + div_len(to);          /* THE RESIZE */
				step(2u);
				if (beyond) {
					moved++;
					CHECK(D.resize_pulls == pulls0 + 1u && O.jump_n[1] == 1u,
					      "%s: %u -> %u at +%u: the head was past the new end "
					      "and was brought back %u times", what, from, to,
					      (unsigned)(pos - s0),
					      (unsigned)(D.resize_pulls - pulls0));
					/* TO THE ANCHOR. Not to a frame worked out from
					 * where the playhead was. */
					CHECK(O.jump_to_lo[1] == s0 && O.jump_to_hi[1] == s0,
					      "%s: %u -> %u at +%u: it landed on %u; the anchor "
					      "is %u", what, from, to, (unsigned)(pos - s0),
					      (unsigned)O.jump_to_lo[1], (unsigned)s0);
					/* one fade from where it was, and no further */
					CHECK(O.jump_from_hi[1] <= pos + st_rs_src_for_out(
						      ST_SEAM_FRAMES, C.rate_q16) + 2u,
					      "%s: %u -> %u at +%u: it went on to +%u first",
					      what, from, to, (unsigned)(pos - s0),
					      (unsigned)(O.jump_from_hi[1] - s0));
					CHECK(O.out_win[0] <= PULL_FRAMES,
					      "%s: %u -> %u at +%u: %u frames from outside the "
					      "window", what, from, to, (unsigned)(pos - s0),
					      (unsigned)O.out_win[0]);
				} else {
					stayed++;
					CHECK(D.resize_pulls == pulls0 && O.jump_n[1] == 0u &&
					      O.out_win[0] == 0u,
					      "%s: %u -> %u at +%u: the head was INSIDE the new "
					      "window and was moved", what, from, to,
					      (unsigned)(pos - s0));
				}
				CHECK(master() >= s0 && master() < s0 + div_len(to),
				      "%s: %u -> %u at +%u: two blocks later the head is at +%d",
				      what, from, to, (unsigned)(pos - s0), (int)(master() - s0));
				/* and from here it is that loop and nothing else */
				obs_reset();
				step(div_len(to) / (BLK_FRAMES / 2u) + 8u);
				CHECK(O.out_win[0] == 0u && O.jump_n[1] == 0u &&
				      O.jump_to_lo[0] == s0 && O.jump_to_hi[0] == s0 &&
				      O.src_lo[0] >= s0 && O.src_hi[0] <= s0 + div_len(to) - 1u,
				      "%s: %u -> %u at +%u: after it, frames %u .. %u, wraps to "
				      "%u .. %u", what, from, to, (unsigned)(pos - s0),
				      (unsigned)O.src_lo[0], (unsigned)O.src_hi[0],
				      (unsigned)O.jump_to_lo[0], (unsigned)O.jump_to_hi[0]);
				/* BACK TO WHAT IT WAS: the same frames it had */
				C.lp_hi = s0 + div_len(from);
				obs_reset();
				step(div_len(from) / (BLK_FRAMES / 2u) + 8u);
				CHECK(D.resize_pulls == pulls0 + (beyond ? 1u : 0u) &&
				      O.out_win[0] == 0u && O.src_lo[0] >= s0 &&
				      O.src_lo[0] <= s0 + 2u && O.src_hi[0] <= s0 + div_len(from) - 1u &&
				      O.src_hi[0] + 3u >= s0 + div_len(from) &&
				      O.jump_to_lo[0] == s0 && O.jump_to_hi[0] == s0,
				      "%s: %u -> %u -> %u at +%u: RESTORED, it plays frames %u .. "
				      "%u; it was %u .. %u", what, from, to, from,
				      (unsigned)(pos - s0), (unsigned)O.src_lo[0],
				      (unsigned)O.src_hi[0], (unsigned)s0,
				      (unsigned)(s0 + div_len(from) - 1u));
				check_invariants(what);
			}
		}
	}
	CHECK(moved >= 40u && stayed >= 20u, "%s: only %u phases past the new end and %u "
	      "inside it were tried", what, moved, stayed);
}

static void case_every_phase_backward(void)
{
	const char *what = "a loop resized at every phase, tape BACKWARD under a hand";
	unsigned from, to, tried = 0;
	uint32_t ph;

	CASE(what);
	for (from = 1u; from < ST_LOOP_LEN_COUNT; from++) {
		for (to = 0u; to < from; to++) {
			for (ph = 500u; ph < div_len(from); ph += 3301u) {
				uint32_t s0, guard = 0u, pos, pulls0;

				anchor_machine(0, 3000u);
				s0 = master() - div_len(from) + 200u;
				loop_on(s0, s0 + div_len(from));
				C.scr_cmd = ST_SCR_CMD_ON | ST_SCR_CMD_BACK;
				step(40u);
				/* down to the phase, going backward */
				while (D.back_wraps == 0u && guard++ < 6000u) {
					step(1u);
				}
				guard = 0u;
				while (master() > s0 + ph && guard++ < 6000u) {
					step(1u);
				}
				pos = master();
				pulls0 = D.resize_pulls;
				C.lp_hi = s0 + div_len(to);          /* THE RESIZE */
				/* A tape going backward above the new end is walking
				 * INTO the window through its last frame, which is
				 * where a backward lap begins: it is not moved. */
				obs_reset();
				guard = 0u;
				while (master() >= s0 + div_len(to) && guard++ < 6000u) {
					step(1u);
				}
				CHECK(D.resize_pulls == pulls0 && O.jump_n[0] == 0u && O.jump_n[1] == 0u,
				      "%s: %u -> %u at +%u: the tape was moved on its way back in",
				      what, from, to, (unsigned)(pos - s0));
				obs_reset();
				step(div_len(to) / (BLK_FRAMES / 4u) + 40u);
				/* EVERY BACKWARD WRAP: from the anchor, to the window's
				 * last frame -- the real window's */
				CHECK(O.jump_n[0] >= 1u && O.jump_to_lo[0] == s0 + div_len(to) - 1u &&
				      O.jump_to_hi[0] == s0 + div_len(to) - 1u,
				      "%s: %u -> %u at +%u: backward wraps landed on %u .. %u; "
				      "the window's last frame is %u", what, from, to,
				      (unsigned)(pos - s0), (unsigned)O.jump_to_lo[0],
				      (unsigned)O.jump_to_hi[0], (unsigned)(s0 + div_len(to) - 1u));
				CHECK(O.out_win[0] == 0u && O.src_lo[0] >= s0 &&
				      O.src_hi[0] <= s0 + div_len(to) - 1u,
				      "%s: %u -> %u at +%u: it played frames %u .. %u (%u from "
				      "outside)", what, from, to, (unsigned)(pos - s0),
				      (unsigned)O.src_lo[0], (unsigned)O.src_hi[0],
				      (unsigned)O.out_win[0]);
				/* and restored, still going backward */
				C.lp_hi = s0 + div_len(from);
				obs_reset();
				step(div_len(from) / (BLK_FRAMES / 4u) + 40u);
				CHECK(D.resize_pulls == pulls0 && O.jump_n[0] >= 1u &&
				      O.jump_to_lo[0] == s0 + div_len(from) - 1u &&
				      O.jump_to_hi[0] == s0 + div_len(from) - 1u &&
				      O.out_win[0] == 0u && O.src_lo[0] >= s0 &&
				      O.src_hi[0] == s0 + div_len(from) - 1u,
				      "%s: %u -> %u -> %u at +%u: RESTORED, backward wraps land on "
				      "%u .. %u and it plays up to %u; the last frame is %u", what,
				      from, to, from, (unsigned)(pos - s0),
				      (unsigned)O.jump_to_lo[0], (unsigned)O.jump_to_hi[0],
				      (unsigned)O.src_hi[0], (unsigned)(s0 + div_len(from) - 1u));
				/* let go: forward again, inside the same loop */
				C.scr_cmd = 0u;
				obs_reset();
				step(div_len(from) / (BLK_FRAMES / 2u) + 60u);
				CHECK(O.jump_n[0] >= 1u && O.jump_to_lo[0] == s0 &&
				      O.jump_to_hi[0] == s0 && O.out_win[0] == 0u,
				      "%s: %u -> %u -> %u at +%u: released, forward wraps land on "
				      "%u .. %u; the anchor is %u", what, from, to, from,
				      (unsigned)(pos - s0), (unsigned)O.jump_to_lo[0],
				      (unsigned)O.jump_to_hi[0], (unsigned)s0);
				check_invariants(what);
				tried++;
			}
		}
	}
	CHECK(tried >= 60u, "%s: only %u phases were tried", what, tried);
}

/* ENTERING A LOOP STILL MOVES NOTHING. The division is shorter than the hold,
 * so the head is past the window's end when the loop engages -- and it is
 * left to finish, on the next whole length from the anchor. Only a RESIZE
 * brings a head back. */
static void case_entry_lap_untouched(void)
{
	const char *what = "a loop entered with the head already past its end";
	uint32_t s0, len, guard;

	CASE(what);
	anchor_machine(0, 900u);
	len = div_len(0u);
	s0 = master() - 21600u;                         /* a 450 ms hold ago */
	obs_reset();
	loop_on(s0, s0 + len);
	guard = 0u;
	while (O.jump_n[0] + O.jump_n[1] == 0u && guard++ < 4000u) {
		step(1u);
	}
	CHECK(D.resize_pulls == 0u && O.jump_n[1] == 0u,
	      "%s: ENGAGING THE LOOP MOVED THE HEAD (%u times)", what, (unsigned)D.resize_pulls);
	CHECK(O.jump_n[0] == 1u && O.jump_from_lo[0] == s0 + 2u * len && O.jump_to_lo[0] == s0,
	      "%s: its first wrap was from +%u to +%u; the next whole length is +%u", what,
	      (unsigned)(O.jump_from_lo[0] - s0), (unsigned)(O.jump_to_lo[0] - s0),
	      (unsigned)(2u * len));
	CHECK(O.out_win[0] >= 2000u * NS, "%s: (and it did play on past the window: %u frames)",
	      what, (unsigned)O.out_win[0]);
	/* ...the same, and then RESIZED before that first wrap: to a length the
	 * head is still past the end of. Now it is brought back. */
	anchor_machine(0, 900u);
	s0 = master() - 21600u;
	loop_on(s0, s0 + len);
	step(4u);
	CHECK(D.resize_pulls == 0u && master() > s0 + len, "%s: setup -- on its entry lap", what);
	obs_reset();
	C.lp_hi = s0 + len + 2000u;                     /* longer, and still behind the head */
	step(2u);
	CHECK(D.resize_pulls == 1u && O.jump_n[1] == 1u && O.jump_to_lo[1] == s0 &&
	      master() >= s0 && master() < s0 + len + 2000u,
	      "%s, then resized: brought back %u times, to +%d; the head is at +%d", what,
	      (unsigned)D.resize_pulls, (int)(O.jump_to_lo[1] - s0), (int)(master() - s0));
	/* A NEW LOOP IS A NEW LOOP: after that one, another entered the same way
	 * is left alone again */
	loop_off();
	step(200u);
	s0 = master() - 21600u;
	obs_reset();
	loop_on(s0, s0 + len);
	guard = 0u;
	while (O.jump_n[0] + O.jump_n[1] == 0u && guard++ < 4000u) {
		step(1u);
	}
	CHECK(D.resize_pulls == 1u && O.jump_n[1] == 0u && O.jump_from_lo[0] == s0 + 2u * len,
	      "%s, the next loop: its head was moved on entry (first wrap from +%u)", what,
	      (unsigned)(O.jump_from_lo[0] - s0));
	check_invariants(what);
	/* ...AND AN ENTRY LAP WHOSE NEXT WHOLE LENGTH LIES BEYOND THE SONG ends at
	 * the song's last frame (st71): the head wraps there and is not parked.
	 * Since st82 this is the only lap that can run to such a boundary. */
	{
		uint32_t at_end;

		anchor_machine(0, 100u);
		guard = 0u;
		while (master() + len + 3000u < SONG_FRAMES && guard++ < 60000u) {
			step(1u);
		}
		at_end = (SONG_FRAMES - len) - 3000u;           /* 1.25 lengths before the end */
		guard = 0u;
		while (master() < at_end + len + 2000u && guard++ < 60000u) {
			step(1u);
		}
		obs_reset();
		loop_on(at_end, at_end + len);                  /* the head is 2000+ past its end */
		CHECK(master() >= at_end + len && at_end + 2u * len > SONG_FRAMES,
		      "%s, at the end of the song: setup -- head at +%d of a %u-frame window, "
		      "%u frames of song after its start", what, (int)(master() - at_end),
		      (unsigned)len, (unsigned)(SONG_FRAMES - at_end));
		guard = 0u;
		while (O.jump_n[0] + D.backstops == 0u && guard++ < 4000u) {
			step(1u);
		}
		step(40u);
		CHECK(D.resize_pulls == 0u && master() >= at_end && master() < at_end + len,
		      "%s, at the end of the song: the head is at %u; the loop is [%u, %u) and "
		      "the song ends at %u", what, (unsigned)master(), (unsigned)at_end,
		      (unsigned)(at_end + len), (unsigned)SONG_FRAMES);
		{
			uint32_t k;

			for (k = 0; k < NS; k++) {
				CHECK(S[k].state != ST_STREAM_END_OF_SONG,
				      "%s, at the end of the song: stem %u is PARKED at the end of "
				      "the song inside the loop", what, (unsigned)k);
			}
		}
		loop_off();
	}
	check_invariants(what);
}

/* A REVERSED STEM'S OWN WRAP goes to the WINDOW's last frame. Until st82 it
 * went to the end of the period the MASTER was in -- which, on a loop's entry
 * lap with a short division, is a whole length beyond the window. */
static void case_reversed_wrap_target(void)
{
	const char *what = "a reversed stem wraps while the master is still on its entry lap";
	uint32_t s0, rev_before = 0u;

	CASE(what);
	/* the division left at 1/8 bar by an earlier loop */
	rig_init(0);
	run_ms(900u);
	(void)latch_loop_from_buttons();
	R.fn = true;
	run_ms(150u);
	CHECK(step_to(0u, 150u), "%s: setup -- 1/8 bar", what);
	R.fn = false;
	run_ms(100u);
	R.ain0 = T_PLAY;
	run_ms(160u);
	R.ain0 = T_IDLE;
	run_ms(600u);
	CHECK(!C.loop_active && R.ctl.loop.length_index == 0u, "%s: setup -- loop released", what);
	reverse_gesture(1u);
	CHECK(S[1].reverse, "%s: setup -- stem 2 reversed", what);
	run_ms(300u);
	/* a new loop: the master is 450 ms past its start when it engages, the
	 * reversed stem is far below it and is sent into the window at once */
	obs_reset();
	R.ain0 = T_PLAY;
	{
		uint32_t guard = 0u;

		while (!C.loop_active && guard++ < 200u) {
			rev_before = S[1].song_frame;   /* where it was just before */
			run_ms(4u);
		}
	}
	s0 = R.ctl.loop.start_frame;
	CHECK(C.loop_active && C.lp_lo == s0 && C.lp_hi == s0 + div_len(0u) &&
	      master() >= C.lp_hi && rev_before < s0,
	      "%s: setup -- engaged with the master past the end (+%d) and the reversed stem "
	      "below the start (%d)", what, (int)(master() - s0), (int)(rev_before - s0));
	obs_reset();
	run_ms(12u);
	CHECK(D.rev_wraps >= 1u && S[1].song_frame < s0 + div_len(0u) && S[1].song_frame >= s0,
	      "%s: THE REVERSED STEM WAS SENT TO %u; the window is [%u, %u)", what,
	      (unsigned)S[1].song_frame, (unsigned)s0, (unsigned)(s0 + div_len(0u)));
	run_ms(700u);
	CHECK(O.out_win[1] == 0u && O.src_hi[1] <= s0 + div_len(0u) - 1u,
	      "%s: the reversed stem played %u frames from outside the window (up to %u)", what,
	      (unsigned)O.out_win[1], (unsigned)O.src_hi[1]);
	R.ain0 = T_IDLE;
	run_ms(300u);
	check_invariants(what);
}

/* ANY ORDER, ANY MOMENT. */
static void case_anchor_fuzz(void)
{
	const char *what = "random resizes at random moments, stems reversed and restored";
	static const int halves[] = { 0, 0, 5, -7, 2 };
	uint32_t seed = 0xA5C0FFEEu;
	unsigned trial, resizes = 0, pulls_all = 0;

	CASE(what);
	for (trial = 0; trial < 60u; trial++) {
		const int half = halves[trial % 5u];
		uint32_t s0, outside = 0u, pulls0;
		unsigned n, idx = 3u, shortenings = 0;
		int rev = -1;

		rig_init(half);
		run_ms(600u + (seed >> 20) % 900u);
		s0 = latch_loop_from_buttons();
		to_phase((seed >> 8) % 1500u);
		R.fn = true;
		run_ms(150u);
		pulls0 = D.resize_pulls;
		obs_reset();
		for (n = 0; n < 10u; n++) {
			unsigned want;

			seed = seed * 1664525u + 1013904223u;
			if ((seed >> 28) == 0u && rev < 0) {
				R.fn = false;
				run_ms(120u);
				rev = (int)((seed >> 12) & 3u);
				reverse_gesture((unsigned)rev);
				R.fn = true;
				run_ms(150u);
			}
			want = (seed >> 16) % ST_LOOP_LEN_COUNT;
			if (want == idx) {
				want = (idx + 1u) % ST_LOOP_LEN_COUNT;
			}
			CHECK(step_to(want, 100u + (seed >> 22) % 200u), "%s #%u: the presses "
			      "did not reach division %u", what, trial, want);
			if (R.ctl.loop.length_index < idx) {
				shortenings += idx - R.ctl.loop.length_index;
			}
			idx = R.ctl.loop.length_index;
			resizes++;
			CHECK(C.lp_lo == s0 && C.lp_hi == s0 + div_len(idx),
			      "%s #%u: the window is [%u, %u); the anchor is %u", what, trial,
			      (unsigned)C.lp_lo, (unsigned)C.lp_hi, (unsigned)s0);
			outside += O.out_win[0] + O.out_win[1];
			obs_reset();
			run_ms(40u + (seed >> 6) % 900u);
			CHECK(O.out_win[0] == 0u && O.out_win[1] == 0u && O.jump_n[1] == 0u &&
			      O.src_lo[0] >= s0 && O.src_hi[0] <= s0 + div_len(idx) - 1u &&
			      (O.jump_n[0] == 0u || (O.jump_to_lo[0] == s0 && O.jump_to_hi[0] == s0)),
			      "%s #%u: at division %u it played frames %u .. %u (%u+%u from "
			      "outside), wraps to %u .. %u; the loop is %u .. %u", what, trial, idx,
			      (unsigned)O.src_lo[0], (unsigned)O.src_hi[0], (unsigned)O.out_win[0],
			      (unsigned)O.out_win[1], (unsigned)O.jump_to_lo[0],
			      (unsigned)O.jump_to_hi[0], (unsigned)s0,
			      (unsigned)(s0 + div_len(idx) - 1u));
			obs_reset();
		}
		CHECK(outside <= shortenings * PULL_FRAMES,
		      "%s #%u: %u frames from outside the loop in %u shortenings (the head "
		      "brought back %u times)", what, trial, (unsigned)outside, shortenings,
		      (unsigned)(D.resize_pulls - pulls0));
		pulls_all += D.resize_pulls - pulls0;
		CHECK(step_to(3u, 150u), "%s #%u: back to one bar", what, trial);
		check_exact(what, s0, 3u, half == 0);
		check_invariants(what);
		R.fn = false;
		run_ms(100u);
	}
	printf("    %u resizes in 60 trials; the head was past the new end and brought back %u "
	       "times\n", resizes, pulls_all);
	CHECK(pulls_all >= 40u, "%s: only %u resizes found the head past the new end", what,
	      pulls_all);
}

int main(void)
{
	static const int halves[] = { 0, 2, -7, 5 };
	unsigned h;

	printf("== loop resizing from the buttons, into the rendered audio ==\n");
	case_every_press_length();
	case_ends_clamp();
	for (h = 0; h < 4u; h++) {
		case_audio_follows(halves[h], false);
		case_audio_follows(halves[h], true);
	}
	for (h = 0; h < 4u; h++) {
		case_resize_with_a_reversed_stem(halves[h], h, 0u);
		case_resize_with_a_reversed_stem(halves[h], (h + 2u) & 3u, 700u);
		case_resize_with_a_reversed_stem(halves[h], (h + 1u) & 3u, 1500u);
	}
	case_end_of_song(0);
	case_end_of_song(5);
	case_start_of_song();
	case_asymmetric_storage();

	/* st82: the loop anchor */
	{
		static const uint32_t phases[] = { 0u, 130u, 260u, 390u, 520u, 650u, 780u, 910u,
						   1040u, 1170u, 1300u, 1430u, 1560u, 1690u,
						   1820u, 1950u };
		unsigned p;

		for (p = 0; p < sizeof(phases) / sizeof(phases[0]); p++) {
			case_reported_sequence(0, false, -1, phases[p], true);
			case_reported_sequence(0, true, -1, phases[p], true);
		}
		for (h = 0; h < 4u; h++) {
			for (p = 0; p < sizeof(phases) / sizeof(phases[0]); p++) {
				case_reported_sequence(halves[h], false, -1, phases[p], false);
				case_reported_sequence(halves[h], true, -1, phases[p], false);
			}
		}
		for (p = 0; p < sizeof(phases) / sizeof(phases[0]); p += 3u) {
			case_reported_sequence(0, false, (int)(p & 3u), phases[p], true);
			case_reported_sequence(5, false, (int)((p + 1u) & 3u), phases[p], false);
		}
	}
	for (h = 0; h < 4u; h++) {
		case_every_phase_forward(halves[h]);
	}
	case_every_phase_backward();
	case_entry_lap_untouched();
	case_reversed_wrap_target();
	case_anchor_fuzz();

	printf("\n");
	if (g_failures != 0) {
		printf("LOOP RESIZE GATE FAILED (%d cases, %d checks, %d failures)\n", g_cases,
		       g_checks, g_failures);
		return 1;
	}
	printf("LOOP RESIZE GATE PASSED (%d cases, %d checks, 0 failures)\n", g_cases, g_checks);
	printf("most render runs in any one block, all cases: %u\n", (unsigned)g_runs_max_seen);
	printf("NOTE: the production control pass driving the production transport, against "
	       "MODELLED rails,\n      streamer and tape. Positions and rendered samples are "
	       "checked; nothing is heard.\n");
	return 0;
}
