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
			while (R.ctl.loop.length_index == 3u && guard++ < 100u) {
				run_ms(8u);
				at = master();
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
