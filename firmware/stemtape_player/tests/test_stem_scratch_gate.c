/*
 * test_stem_scratch_gate.c -- INDEPENDENT STEM SCRATCH, on the production
 * code (st77).
 *
 * WHAT IS REAL AND WHAT IS MODELLED -- the line test_transport_gate.c draws:
 *
 *   REAL PRODUCTION CODE
 *     st_stem_scr.h       the fader gesture, the volume takeover, the voice,
 *                         and the three rules the transport's glue is given
 *     st_scratch.h        master scratch, which outranks it
 *     st_ctl_pass.h       the one control pass
 *     st_transport.h, st_stem_stream.c, st_stem_bufmbox.c, st_rs_cursor.h,
 *     st_seam.h, st_ctl.c, st_fx_ctl.c, st_loop.c, st_ladder.c, st_pitch.c
 *     st_pwr_hold.c       the power hold, fed the pass's one fader reading
 *
 *   TRANSCRIBED from main.c (pinned by the wiring checks)
 *     audio_block()       test_transport_gate.c's
 *     control_pass()      test_reverse_compose_gate.c's, with the fader, the
 *                         volume poll and the power service where main()
 *                         has them (RCG_SSCR)
 *
 *   MODELLED
 *     the streamer, the loop pin, the tape, time, and THE FADERS: a number
 *     per fader and optional jitter on every reading. The rail's real noise
 *     is unmeasured (postmortem M3); nothing here measures it.
 *
 * A green run says the LOGIC detaches one stem, moves it with the fader over
 * its own source audio, leaves the other three exactly where ordinary
 * playback has them, and puts it back at the master's frame and fraction
 * without a seek. It says nothing about how it sounds or feels.
 */

#include "st_sector_v11.h"

static void ssg_observe(const st11_audio_frame_t *dec, const st11_audio_frame_t *out,
			 const bool resident[]);

#define RCG_NO_MAIN
#define RCG_SSCR
#define TG_SSCR_OBSERVE(dec, out, res) ssg_observe((dec), (out), (res))
#include "test_reverse_compose_gate.c"

#define SSG_SONG 900000u
#define A_VDOWN  737

/* ---------------------------------------------------------- observations */

static struct {
	/* per output frame */
	uint64_t frames, voice_frames;
	uint32_t others_touched;    /* a stem the feature has no business with changed */
	uint32_t voice_bad_r;       /* the scratched stem's R was not ITS marker x gain */
	uint32_t voice_bad_l;       /* its L was not the tape under the voice's head */
	uint32_t voice_checked;
	uint32_t ring_bad;          /* the voice held a buffer that was not its sector */
	int32_t  click_max[NS];     /* largest frame-to-frame step in each stem's R */
	int32_t  prev_r[NS];
	bool     have_prev;
	uint64_t sounding[NS];      /* frames each stem's output was not zero */
	/* per block */
	uint64_t blocks, voice_blocks, capped, missed;
	uint32_t two_lanes;         /* blocks with the voice on a stem not commanded */
	uint32_t apart, frac_apart; /* an ordinary stem off the master at a block edge */
	int32_t  v_peak[2];         /* [0] forward [1] backward, Q8 frames a block */
	uint32_t turns;
	int      last_dir;
	uint32_t rejoin_now[NS], rejoin_max[NS];
	uint32_t absent_blocks[NS];
	uint32_t pos_min, pos_max;  /* the voice's head */
	uint32_t rest_moved;        /* blocks the head moved with no speed */
	uint32_t out_of_bounds;
} V;

static void v_reset(void)
{
	memset(&V, 0, sizeof(V));
	V.pos_min = UINT32_MAX;
}

static void ssg_observe(const st11_audio_frame_t *dec, const st11_audio_frame_t *out,
			 const bool resident[])
{
	uint32_t k;

	(void)resident;
	V.frames++;
	if (SSCR.lane != ST_SSCR_NONE) {
		V.voice_frames++;
	}
	for (k = 0; k < NS; k++) {
		const bool mine = (int)SSCR.lane == (int)k;
		const bool tail = SSCR.tail_gain > 0 && (int)SSCR.tail_lane == (int)k;
		/* (in_mask is cleared on the frame the ramp completes, and that
		 * frame is still scaled: 254/256) */
		const bool fading = dec->stem_r[k] != out->stem_r[k] ||
				    dec->stem_l[k] != out->stem_l[k];

		if (!mine && !tail && (SSCR.in_mask & (1u << k)) == 0u && fading &&
		    out->stem_r[k] != (int32_t)(((int64_t)dec->stem_r[k] * 254) >> 8)) {
			V.others_touched++;
		}
		if (mine && SSCR.held_sector != ST_SSCR_NO_SECTOR &&
		    (st_atomic_get(&MB[k].held_sector) != (int32_t)SSCR.held_sector ||
		     RING_TAG[k][SSCR.held_slot] != (int32_t)SSCR.held_sector)) {
			V.ring_bad++;
		}
		if (mine && !tail && SSCR.primed) {
			const int32_t want_r = (int32_t)(((int64_t)tape_r(k) * SSCR.gain) >> 8);

			V.voice_checked++;
			if (out->stem_r[k] != want_r) {
				V.voice_bad_r++;
			}
			if (SSCR.gain == 256 && (SSCR.pos % TAPE_MOD) < TAPE_MOD - 3u) {
				const int32_t a = tape_l(SSCR.pos);
				const int32_t b = tape_l(SSCR.pos + 1u);
				const int32_t want_l =
					a + (int32_t)(((int64_t)(b - a) * (int32_t)SSCR.frac) >> 16);

				if (out->stem_l[k] != want_l) {
					V.voice_bad_l++;
				}
			}
		}
		if (V.have_prev) {
			int32_t d = out->stem_r[k] - V.prev_r[k];

			if (d < 0) {
				d = -d;
			}
			if (d > V.click_max[k]) {
				V.click_max[k] = d;
			}
		}
		V.prev_r[k] = out->stem_r[k];
		if (out->stem_r[k] != 0) {
			V.sounding[k]++;
		}
	}
	V.have_prev = true;
}

static void per_block(void)
{
	const uint32_t absent = st_sscr_absent(&SSCR);
	uint32_t k;

	V.blocks++;
	if (SSCR.lane != ST_SSCR_NONE) {
		const int dir = (SSCR.step_q16 > 0) ? 1 : (SSCR.step_q16 < 0) ? -1 : 0;

		V.voice_blocks++;
		if (SSCR.capped) {
			V.capped++;
		}
		if (SSCR.missed) {
			V.missed++;
		}
		if (SSCR.step_q16 > V.v_peak[0]) {
			V.v_peak[0] = SSCR.step_q16;
		}
		if (-SSCR.step_q16 > V.v_peak[1]) {
			V.v_peak[1] = -SSCR.step_q16;
		}
		if (dir != 0) {
			if (V.last_dir != 0 && dir != V.last_dir) {
				V.turns++;
			}
			V.last_dir = dir;
		}
		if (SSCR.pos < V.pos_min) {
			V.pos_min = SSCR.pos;
		}
		if (SSCR.pos > V.pos_max) {
			V.pos_max = SSCR.pos;
		}
		if ((int32_t)SSCR.pos < SSCR.lo || (int32_t)SSCR.pos > SSCR.hi ||
		    SSCR.pos + 1u >= SONG_FRAMES) {
			V.out_of_bounds++;
		}
		if ((C.sscr_cmd & ST_SSCR_CMD_ON) != 0u &&
		    (int)((C.sscr_cmd & ST_SSCR_CMD_STEM_MASK) >> ST_SSCR_CMD_STEM_SHIFT) !=
		    (int)SSCR.lane) {
			V.two_lanes++;
		}
	}
	for (k = 0; k < NS; k++) {
		if ((absent & (1u << k)) != 0u) {
			V.absent_blocks[k]++;
		}
		if ((SSCR.rejoin_mask & (1u << k)) != 0u) {
			if (++V.rejoin_now[k] > V.rejoin_max[k]) {
				V.rejoin_max[k] = V.rejoin_now[k];
			}
		} else {
			V.rejoin_now[k] = 0u;
		}
		if (!S[k].reverse && !S[TRANSPORT].reverse) {
			if (S[k].song_frame != S[TRANSPORT].song_frame) {
				V.apart++;
			}
			if (FRAC[k] != FRAC[TRANSPORT]) {
				V.frac_apart++;
			}
		}
	}
}

/* Audio and control, interleaved in time, observed block by block. */
static void go(uint32_t ms)
{
	const uint64_t end = R.t_us + (uint64_t)ms * 1000u;

	while (R.t_us < end) {
		while (R.next_pass_us <= R.t_us) {
			control_pass();
		}
		step(1u);
		R.t_us += BLOCK_US;
		per_block();
	}
}

/* Fader `k` to `to`, in a straight line over `ms`, the machine running. */
static void fader_to(unsigned k, int to, uint32_t ms)
{
	const int from = R.fader[k];
	const uint64_t t0 = R.t_us;
	const uint64_t dur = (uint64_t)ms * 1000u;

	while (R.t_us - t0 < dur) {
		const uint64_t el = R.t_us - t0;

		R.fader[k] = from + (int)(((int64_t)(to - from) * (int64_t)el) / (int64_t)dur);
		while (R.next_pass_us <= R.t_us) {
			control_pass();
		}
		step(1u);
		R.t_us += BLOCK_US;
		per_block();
	}
	R.fader[k] = to;
}

static void machine(int half, uint32_t start_ms)
{
	rig_init(half);
	machine_init(SSG_SONG);
	set_rate(rate_for_half(half));
	v_reset();
	go(start_ms);
}

/* FUNCTION down, then fader `k` moved by `delta` over `ms`: a stem taken. */
static void take(unsigned k, int delta, uint32_t ms)
{
	R.fn = true;
	go(60u);
	fader_to(k, R.fader[k] + delta, ms);
}

static void let_go(void)
{
	R.fn = false;
	go(40u);
}

static uint32_t others_silent_max(unsigned k)
{
	uint32_t j, m = 0u;

	for (j = 0; j < NS; j++) {
		if (j != k && O.silent_blocks_max[j] > m) {
			m = O.silent_blocks_max[j];
		}
	}
	return m;
}

/* The three stems nobody touched are exactly ordinary playback's. */
static void check_others(const char *what, unsigned k)
{
	check_invariants(what);
	CHECK(O.stalled_blocks == 0u, "%s: the transport stalled for %u block(s)", what,
	      (unsigned)O.stalled_blocks);
	CHECK(others_silent_max(k) == 0u, "%s: a stem that was not scratched went silent for "
	      "%u block(s)", what, (unsigned)others_silent_max(k));
	CHECK(V.others_touched == 0u, "%s: %u output frames of a stem that was not under the "
	      "hand were altered", what, (unsigned)V.others_touched);
	CHECK(V.apart == 0u && V.frac_apart == 0u, "%s: an ordinary stem was off the master's "
	      "frame (%u) or fraction (%u) at a block edge", what, (unsigned)V.apart,
	      (unsigned)V.frac_apart);
	CHECK(D.seeks == 0u || C.loop_active || D.wraps > 0u || D.backstops > 0u,
	      "%s: %u seek(s) with no loop to account for them", what, (unsigned)D.seeks);
	/* AN ABSENT STEM IS NOT STARVING: with nothing stalled, no stream has
	 * recorded an underrun episode -- the counter the device's storage
	 * health is read from says what it would say without the scratch */
	if (O.stalled_blocks == 0u) {
		const unsigned u = (unsigned)(S[0].underrun_count + S[1].underrun_count +
					      S[2].underrun_count + S[3].underrun_count);

		CHECK(u == 0u, "%s: %u underrun episode(s) recorded with nothing late", what, u);
	}
}

static void check_voice(const char *what)
{
	CHECK(V.voice_bad_r == 0u, "%s: %u frames of the scratched stem were not that stem's "
	      "own audio at the voice's gain (of %u)", what, (unsigned)V.voice_bad_r,
	      (unsigned)V.voice_checked);
	CHECK(V.voice_bad_l == 0u, "%s: %u frames of the scratched stem were not the tape "
	      "under the voice's head", what, (unsigned)V.voice_bad_l);
	CHECK(V.out_of_bounds == 0u, "%s: the voice's head stood outside where it may %u "
	      "time(s)", what, (unsigned)V.out_of_bounds);
	CHECK(V.two_lanes == 0u, "%s: the voice was on a stem other than the one commanded "
	      "for %u block(s)", what, (unsigned)V.two_lanes);
	CHECK(V.ring_bad == 0u, "%s: %u frames were decoded from a ring buffer the voice did "
	      "not hold, or that did not hold its sector", what, (unsigned)V.ring_bad);
}

/* ====================================================================== */
/* A. THE GESTURE                                                          */
/* ====================================================================== */

static void case_function_alone(void)
{
	uint16_t vol0[4];
	unsigned k, reads0, passes0;
	uint32_t m0;

	CASE("FUNCTION held and no fader moved: nothing is taken, nothing is read twice, "
	     "and the rail's jitter is not a hand");
	machine(0, 1000u);
	memcpy(vol0, R.vol_q8, sizeof(vol0));
	R.fader_noise = 12;
	m0 = master();
	reads0 = R.fader_reads;
	passes0 = R.passes;
	R.fn = true;
	go(3000u);
	CHECK(!R.sso.session && R.sscr_engages == 0 && C.sscr_cmd == 0u,
	      "three seconds of +/-12 counts of jitter took a stem (engages=%d)",
	      R.sscr_engages);
	CHECK(st_sscr_absent(&SSCR) == 0u && V.voice_blocks == 0u,
	      "the audio thread detached a stem with no hand on a fader");
	CHECK(R.fader_reads - reads0 == R.passes - passes0,
	      "%u fader conversions in %u FUNCTION passes: want exactly one a pass",
	      R.fader_reads - reads0, R.passes - passes0);
	CHECK(R.sscr.noise_max > 0u && R.sscr.noise_max <= 24u,
	      "the gesture recorded %u counts of sub-threshold travel (jitter was +/-12)",
	      (unsigned)R.sscr.noise_max);
	CHECK(master() - m0 >= 3000u * 48u - 512u, "the song did not simply play on");
	R.fn = false;
	R.fader_noise = 0;
	go(200u);
	for (k = 0; k < 4u; k++) {
		CHECK(R.vol_q8[k] >= vol0[k] - 1 && R.vol_q8[k] <= vol0[k] + 1,
		      "stem %u's volume moved from %u to %u", k, (unsigned)vol0[k],
		      (unsigned)R.vol_q8[k]);
	}
	check_others("FUNCTION alone", 99u);

	/* ONE READING far away and back: a spike, not a hand */
	machine(0, 500u);
	R.fn = true;
	go(200u);
	for (k = 0; k < 40u; k++) {
		const unsigned f = k & 3u;
		const int keep = R.fader[f];

		/* exactly one pass sees it */
		while (R.next_pass_us > R.t_us) {
			step(1u);
			R.t_us += BLOCK_US;
			per_block();
		}
		R.fader[R.fader_rr] = keep + 600;
		control_pass();
		R.fader[0] = R.fader[1] = R.fader[2] = R.fader[3] = 1850;
		go(60u);
	}
	CHECK(R.sscr_engages == 0 && V.voice_blocks == 0u,
	      "a single reading 600 counts away took a stem %d time(s): two consecutive "
	      "readings of that fader are needed", R.sscr_engages);
	R.fn = false;
	go(100u);

	/* A FADER MOVED WITH FUNCTION UP is a volume change. The next FUNCTION
	 * press measures from where the fader is THEN, not from where an
	 * earlier press left it. */
	machine(0, 500u);
	R.fn = true;
	go(300u);
	R.fn = false;
	go(100u);
	R.fader[2] = 2700;
	go(200u);
	CHECK(R.vol_q8[2] == 2700u * 256u / 3700u, "an ordinary volume change did not happen");
	R.fn = true;
	go(600u);
	CHECK(R.sscr_engages == 0 && V.voice_blocks == 0u, "a fader moved between two "
	      "FUNCTION presses took a stem on the second (engages=%d)", R.sscr_engages);
	R.fn = false;
	go(100u);
}

static void case_take_and_direction(void)
{
	uint32_t m0, p0, engage_ms, t0;
	int raw0;
	unsigned reads0, passes0;
	int64_t moved;

	CASE("a fader moved under FUNCTION takes ITS stem: up is forward, down is backward, "
	     "by the distance the fader travelled");
	machine(0, 1000u);
	m0 = master();
	R.fn = true;
	go(60u);
	reads0 = R.fader_reads;
	passes0 = R.passes;
	t0 = (uint32_t)(R.t_us / 1000u);
	engage_ms = 0u;
	p0 = 0u;
	{
		const int from = R.fader[2];
		const uint64_t s0 = R.t_us;

		while (R.t_us - s0 < 200000u) {
			R.fader[2] = from + (int)((R.t_us - s0) * 600u / 200000u);
			while (R.next_pass_us <= R.t_us) {
				control_pass();
			}
			step(1u);
			R.t_us += BLOCK_US;
			per_block();
			if (engage_ms == 0u && R.sso.session) {
				engage_ms = (uint32_t)(R.t_us / 1000u) - t0;
			}
			if (p0 == 0u && (int)SSCR.lane == 2) {
				/* the block that took it up, from the master's frame
				 * as that block began */
				p0 = master() - 256u;
				CHECK((uint32_t)SSCR.anchor == p0, "the stem was taken up at "
				      "frame %d; the master was at %u", (int)SSCR.anchor,
				      (unsigned)p0);
			}
		}
		R.fader[2] = from + 600;
	}
	CHECK(R.sso.session && R.sso.stem == 2 && R.sscr_engages == 1,
	      "fader 2 moved 600 counts under FUNCTION: session=%d stem=%d engages=%d",
	      (int)R.sso.session, (int)R.sso.stem, R.sscr_engages);
	/* 48 counts at 3 counts a ms is 16 ms; then its turn in four passes and
	 * one more reading */
	CHECK(engage_ms > 0u && engage_ms <= 90u, "the stem was taken %u ms after the fader "
	      "began to move (want within 90)", (unsigned)engage_ms);
	CHECK((int)SSCR.lane == 2, "the audio thread has stem %d under the hand", (int)SSCR.lane);
	raw0 = R.sscr.filt0;
	go(300u);
	CHECK(p0 != 0u, "the audio thread never took the stem up");
	moved = (int64_t)SSCR.pos - (int64_t)p0;
	CHECK(moved > 0, "UP left the stem %lld frames from where it was taken", (long long)moved);
	CHECK(R.sso.disp >= (R.fader[2] - raw0) - ST_SSCR_HYST_COUNTS &&
	      R.sso.disp <= (R.fader[2] - raw0),
	      "the gesture reports %d counts of travel; the fader moved %d since it was taken",
	      (int)R.sso.disp, R.fader[2] - raw0);
	{
		/* where it was taken up + the travel, at 6.5 frames a count */
		const int64_t want = (int64_t)SSCR.anchor +
				     ((int64_t)(R.sso.disp - SSCR.disp0) *
				      ST_SSCR_FRAMES_PER_COUNT_Q8) / 256;

		CHECK((int64_t)SSCR.pos >= want - 2 && (int64_t)SSCR.pos <= want + 2,
		      "the stem stands at %u; the fader says %lld", (unsigned)SSCR.pos,
		      (long long)want);
		CHECK(SSCR.v_q8 == 0 && SSCR.step_q16 == 0, "300 ms after the fader stopped the "
		      "stem is still moving (v=%d)", (int)SSCR.v_q8);
	}
	CHECK(V.v_peak[0] > 0 && V.v_peak[1] == 0, "UP moved the stem backward at some point "
	      "(peak fwd=%d back=%d)", (int)V.v_peak[0], (int)V.v_peak[1]);
	{
		const uint32_t before = SSCR.pos;

		fader_to(2, R.fader[2] - 900, 250u);
		go(300u);
		CHECK(SSCR.pos < before && before - SSCR.pos >= 880u * 13u / 2u - 80u &&
		      before - SSCR.pos <= 900u * 13u / 2u + 8u,
		      "900 counts DOWN took the stem from %u to %u (want about %u back)",
		      (unsigned)before, (unsigned)SSCR.pos, 900u * 13u / 2u);
		CHECK(V.v_peak[1] > 0, "DOWN never moved the stem backward");
	}
	CHECK(R.fader_reads - reads0 == R.passes - passes0 && R.fader_reads_pass_max <= 1u,
	      "%u fader conversions in %u passes with a stem under the hand (most in one "
	      "pass: %u): want exactly one a pass",
	      R.fader_reads - reads0, R.passes - passes0, R.fader_reads_pass_max);
	CHECK(master() - m0 == (uint32_t)(V.blocks - (1000u * 1000u / BLOCK_US + 1u)) * 256u ||
	      O.stalled_blocks == 0u, "the master did not play straight through");
	check_voice("take and direction");
	check_others("take and direction", 2u);
	let_go();
}

static void case_stationary(void)
{
	uint32_t pos0, reads0, k;
	uint64_t sound0;

	CASE("a fader held still: the stem's playhead is still, the stem is silent, and its "
	     "ring reads nothing");
	machine(0, 1000u);
	take(1, 500, 150u);
	go(400u);
	pos0 = SSCR.pos;
	reads0 = ST.reads_stem[1];
	sound0 = V.sounding[1];
	go(2000u);
	CHECK(R.fader_reads_pass_max <= 1u, "a pass made %u fader conversions",
	      R.fader_reads_pass_max);
	CHECK(R.sso.session && (int)SSCR.lane == 1, "the session did not outlast two seconds "
	      "of stillness");
	CHECK(SSCR.pos == pos0 && SSCR.frac == 0u ? true : SSCR.pos == pos0,
	      "the playhead drifted from %u to %u under a still fader", (unsigned)pos0,
	      (unsigned)SSCR.pos);
	CHECK(SSCR.v_q8 == 0 && SSCR.gain == 0, "at rest: v=%d gain=%d (want 0, 0)",
	      (int)SSCR.v_q8, (int)SSCR.gain);
	CHECK(V.sounding[1] == sound0, "the stem under a still hand sounded for %u frames",
	      (unsigned)(V.sounding[1] - sound0));
	CHECK(ST.reads_stem[1] == reads0, "a stem at rest cost %u read(s)",
	      (unsigned)(ST.reads_stem[1] - reads0));
	/* ...and with the rail jittering under the hand: the backlash takes up
	 * the jitter's own width once, and from then on nothing moves */
	R.fader_noise = 6;
	go(600u);
	CHECK(SSCR.pos >= pos0 - 6u * 7u && SSCR.pos <= pos0 + 6u * 7u,
	      "jitter of +/-6 counts moved a still stem from %u to %u: more than its own width",
	      (unsigned)pos0, (unsigned)SSCR.pos);
	pos0 = SSCR.pos;
	go(3000u);
	CHECK(SSCR.pos == pos0 && SSCR.v_q8 == 0, "+/-6 counts of jitter kept moving a still "
	      "stem: %u to %u", (unsigned)pos0, (unsigned)SSCR.pos);
	R.fader_noise = 0;
	for (k = 0; k < NS; k++) {
		if (k != 1u) {
			CHECK(V.sounding[k] + 4096u >= V.frames, "stem %u was not playing "
			      "throughout (%llu of %llu frames)", (unsigned)k,
			      (unsigned long long)V.sounding[k], (unsigned long long)V.frames);
		}
	}
	check_voice("stationary");
	check_others("stationary", 1u);
	let_go();
}

static void case_rhythm_and_speed(void)
{
	uint32_t i;
	int32_t slow_peak, fast_peak;

	CASE("rapid alternating strokes are alternating strokes; a faster hand is a faster "
	     "record, up to twice its own speed");
	machine(0, 1000u);
	take(0, 300, 60u);
	go(100u);
	v_reset();
	R.owner_reads = 0u;
	R.session_passes = 0u;
	for (i = 0; i < 8u; i++) {
		fader_to(0, R.fader[0] - 300, 60u);
		fader_to(0, R.fader[0] + 300, 60u);
	}
	CHECK(R.owner_reads + 2u >= R.session_passes && R.session_passes > 80u,
	      "with the hand moving, its fader was read on %u of %u passes: want every one",
	      R.owner_reads, R.session_passes);
	go(200u);
	CHECK(V.turns >= 14u && V.turns <= 18u, "16 strokes made %u changes of direction",
	      (unsigned)V.turns);
	CHECK(V.v_peak[0] > 100 * 256 && V.v_peak[1] > 100 * 256,
	      "300 counts in 60 ms each way peaked at %d forward, %d back (Q8 frames a block; "
	      "the hand is at 173)", (int)V.v_peak[0] / 256, (int)V.v_peak[1] / 256);
	check_voice("rapid strokes");
	check_others("rapid strokes", 0u);

	/* speed follows the hand */
	v_reset();
	fader_to(0, R.fader[0] + 400, 400u);     /* 1000 counts/s: 0.14x */
	go(150u);
	slow_peak = V.v_peak[0];
	v_reset();
	fader_to(0, R.fader[0] - 400, 400u);
	go(150u);
	v_reset();
	fader_to(0, R.fader[0] + 400, 60u);      /* 6667 counts/s: 0.9x */
	go(150u);
	fast_peak = V.v_peak[0];
	CHECK(slow_peak > 20 * 256 && slow_peak < 60 * 256,
	      "400 counts in 400 ms peaked at %d frames a block (the hand is at 35)",
	      (int)slow_peak / 256);
	CHECK(fast_peak > 3 * slow_peak, "the same distance in 60 ms peaked at %d frames a "
	      "block against %d: not faster", (int)fast_peak / 256, (int)slow_peak / 256);

	/* a hand faster than the record may go: it slips, and stops when the hand does */
	v_reset();
	{
		const uint32_t from = SSCR.pos;

		fader_to(0, R.fader[0] + 1400, 40u);    /* 9100 frames in 7.5 blocks: 4.7x */
		CHECK(V.v_peak[0] <= ST_SSCR_STEP_MAX * 256, "the record went %d frames a "
		      "block: above twice its speed", (int)V.v_peak[0] / 256);
		go(200u);
		CHECK(SSCR.v_q8 == 0, "200 ms after a hand that outran the record stopped, the "
		      "record is still moving (v=%d)", (int)SSCR.v_q8);
		/* what it could not keep up with is given up, not played later */
		CHECK(SSCR.pos - from >= 3000u && SSCR.pos - from <= 7400u,
		      "a 9100-frame stroke at 4.7x moved the record %u frames (want what 2x "
		      "allows and the lag it may carry: 3000 to 7400)",
		      (unsigned)(SSCR.pos - from));
	}
	check_voice("speed");
	check_others("speed", 0u);
	let_go();

	/* THE TOP SPEED IS THE RECORD'S, not storage's: with every read
	 * instant, a hand at five times the record's speed gets exactly twice */
	machine(0, 1000u);
	ST.avail_us = 400000u;
	R.fader[3] = 300;
	go(100u);
	take(3, 300, 60u);
	go(100u);
	v_reset();
	fader_to(3, 3500, 80u);                 /* 18850 frames in 15 blocks */
	CHECK(V.v_peak[0] == ST_SSCR_STEP_MAX * 256, "with storage instant the record peaked "
	      "at %d frames a block (want exactly %d)", (int)V.v_peak[0] / 256,
	      ST_SSCR_STEP_MAX);
	CHECK(V.capped == 0u, "instant storage held the record back in %llu block(s)",
	      (unsigned long long)V.capped);
	go(200u);
	check_voice("top speed");
	check_others("top speed", 3u);
	let_go();
}

/* ====================================================================== */
/* B. RELEASE                                                              */
/* ====================================================================== */

static void release_case(int half, const char *what)
{
	uint32_t seeks0, blocks, k;
	uint64_t aud0[NS];

	machine(half, 1000u);
	take(3, 700, 120u);
	fader_to(3, R.fader[3] - 1500, 200u);
	go(100u);
	CHECK((int)SSCR.lane == 3 && SSCR.pos != master(), "%s: no stem away from the master "
	      "to release", what);
	seeks0 = D.seeks;
	R.fn = false;
	for (blocks = 0; blocks < 200u && (st_sscr_absent(&SSCR) != 0u || SSCR.in_mask != 0u ||
					   blocks < 2u); blocks++) {
		go(5u);
	}
	CHECK(st_sscr_absent(&SSCR) == 0u && (int)SSCR.lane == ST_SSCR_NONE,
	      "%s: FUNCTION up and the stem is still not back (absent=%u)", what,
	      (unsigned)st_sscr_absent(&SSCR));
	CHECK(V.rejoin_max[3] <= 6u, "%s: the stem was silent for %u blocks coming back "
	      "(want 6 or fewer: one urgent read)", what, (unsigned)V.rejoin_max[3]);
	CHECK(S[3].song_frame == master() && FRAC[3] == FRAC[TRANSPORT],
	      "%s: it came back at frame %u fraction %u; the master is at %u, %u", what,
	      (unsigned)S[3].song_frame, (unsigned)FRAC[3], (unsigned)master(),
	      (unsigned)FRAC[TRANSPORT]);
	CHECK(D.seeks == seeks0, "%s: releasing cost %u seek(s): nothing is to be moved", what,
	      (unsigned)(D.seeks - seeks0));
	for (k = 0; k < NS; k++) {
		aud0[k] = O.audible[k];
	}
	go(500u);
	for (k = 0; k < NS; k++) {
		CHECK(O.audible[k] - aud0[k] == O.audible[0] - aud0[0] && O.audible[k] > aud0[k],
		      "%s: after the release stem %u was audible for %llu frames, stem 0 for "
		      "%llu", what, (unsigned)k, (unsigned long long)(O.audible[k] - aud0[k]),
		      (unsigned long long)(O.audible[0] - aud0[0]));
	}
	CHECK(R.sscr_releases == 1, "%s: %d release edge(s)", what, R.sscr_releases);
	check_voice(what);
	check_others(what, 3u);
}

static void case_release(void)
{
	CASE("FUNCTION up: the stem is back at the master's frame AND fraction, without a "
	     "seek, and the other three were never touched -- at every pitch");
	release_case(0, "release at 1x");
	release_case(5, "release at +5");
	release_case(-7, "release at -7");
	release_case(12, "release at +12");
}

static void case_declick(void)
{
	uint32_t k;

	CASE("no edge is a cut: taking a stem, resting it, moving it and letting it go are "
	     "ramps");
	machine(0, 1000u);
	ST.pin_enabled = false;
	v_reset();
	take(1, 400, 80u);
	go(150u);
	fader_to(1, R.fader[1] - 600, 90u);
	fader_to(1, R.fader[1] + 500, 90u);
	R.fn = false;                   /* let go in mid-air */
	go(300u);
	take(1, -300, 60u);
	go(200u);
	let_go();
	go(200u);
	for (k = 0; k < NS; k++) {
		/* the tape's R is a constant per stem, so its only steps are the
		 * ramps': 2/256 of it a frame, twice that where two cross */
		const int32_t bound = (k == 1u) ? (2 * (int32_t)tape_r(k) * 2 * ST_SSCR_RAMP_STEP) / 256 + 4
						: 0;

		CHECK(V.click_max[k] <= bound, "stem %u's output stepped by %d in one frame "
		      "(want %d or less)", (unsigned)k, (int)V.click_max[k], (int)bound);
	}
	CHECK(V.voice_blocks > 0u && st_sscr_absent(&SSCR) == 0u, "the stem was not taken and "
	      "returned");
	check_others("de-click", 1u);
}

/* ====================================================================== */
/* C. VOLUME                                                               */
/* ====================================================================== */

static void case_volume(void)
{
	uint16_t v2, v0;

	CASE("the fader is the record while FUNCTION is down, and its stem's volume is where "
	     "it was until the fader comes back to it");
	machine(0, 1000u);
	R.fader[2] = 2600;
	R.fader[0] = 900;
	go(200u);
	v2 = R.vol_q8[2];
	v0 = R.vol_q8[0];
	CHECK(v2 == 2600u * 256u / 3700u, "ordinary play: fader 2 at 2600 gives volume %u",
	      (unsigned)v2);
	take(2, -1200, 200u);           /* scratched down to 1400 */
	go(100u);
	CHECK(R.vol_q8[2] == v2, "the scratch changed the stem's volume: %u -> %u",
	      (unsigned)v2, (unsigned)R.vol_q8[2]);
	let_go();
	go(300u);
	CHECK(R.vol_q8[2] == v2, "FUNCTION up with the fader 1200 counts away: the volume "
	      "jumped from %u to %u", (unsigned)v2, (unsigned)R.vol_q8[2]);
	CHECK((R.sscr.hold_mask & 4u) != 0u, "the stem is not waiting for its fader");
	/* another stem's fader is an ordinary fader */
	R.fader[0] = 1500;
	go(100u);
	CHECK(R.vol_q8[0] != v0 && R.vol_q8[0] == 1500u * 256u / 3700u,
	      "fader 0 was never scratched and no longer sets its volume (%u)",
	      (unsigned)R.vol_q8[0]);
	/* moved further AWAY: still held */
	fader_to(2, 1000, 200u);
	go(100u);
	CHECK(R.vol_q8[2] == v2, "moving further from the held volume changed it (%u)",
	      (unsigned)R.vol_q8[2]);
	/* brought back up THROUGH it: picked up where the two meet, not before */
	fader_to(2, 2400, 300u);
	go(60u);
	CHECK(R.vol_q8[2] == v2, "the volume moved (%u) before the fader reached it",
	      (unsigned)R.vol_q8[2]);
	fader_to(2, 2900, 200u);
	go(100u);
	CHECK((R.sscr.hold_mask & 4u) == 0u && R.vol_q8[2] == 2900u * 256u / 3700u,
	      "the fader passed its stem's volume and did not pick it up (hold=%u vol=%u)",
	      (unsigned)R.sscr.hold_mask, (unsigned)R.vol_q8[2]);
	/* ...and it never stepped by more than the pick-up window on the way */
	check_others("volume", 2u);

	/* a fast hand that crosses between two readings still picks it up */
	machine(0, 500u);
	R.fader[1] = 2000;
	go(200u);
	v2 = R.vol_q8[1];
	take(1, 900, 150u);
	let_go();
	CHECK(R.vol_q8[1] == v2, "held volume lost");
	R.fader[1] = 600;               /* from above to far below, in one go */
	go(120u);
	CHECK((R.sscr.hold_mask & 2u) == 0u && R.vol_q8[1] == 600u * 256u / 3700u,
	      "a fader that crossed its stem's volume between two readings was not picked up "
	      "(vol=%u)", (unsigned)R.vol_q8[1]);
}

/* ====================================================================== */
/* D. OWNERSHIP                                                            */
/* ====================================================================== */

static void case_switch(void)
{
	uint32_t seeks0;

	CASE("one stem at a time: a second fader takes over only from a hand that has "
	     "stopped, and the first stem is back with the master first");
	machine(0, 1000u);
	take(1, 500, 100u);
	/* the owner still moving: a second fader is not heard */
	{
		const int f1 = R.fader[1], f3 = R.fader[3];
		const uint64_t s0 = R.t_us;

		while (R.t_us - s0 < 600000u) {
			const uint64_t el = R.t_us - s0;
			const int tri = (int)((el / 1000u) % 200u);

			R.fader[1] = f1 + ((tri < 100) ? tri * 4 : (200 - tri) * 4);
			R.fader[3] = f3 + (int)(el * 500u / 600000u);
			while (R.next_pass_us <= R.t_us) {
				control_pass();
			}
			step(1u);
			R.t_us += BLOCK_US;
			per_block();
		}
	}
	CHECK(R.sso.session && R.sso.stem == 1 && R.sscr_switches == 0,
	      "a second fader took the hand from one still moving (stem=%d switches=%d)",
	      (int)R.sso.stem, R.sscr_switches);
	/* the owner at rest, then the other fader */
	go(250u);
	seeks0 = D.seeks;
	fader_to(3, R.fader[3] + 500, 150u);
	go(150u);
	CHECK(R.sso.session && R.sso.stem == 3 && R.sscr_switches == 1,
	      "fader 3 moved with fader 1 at rest: stem=%d switches=%d", (int)R.sso.stem,
	      R.sscr_switches);
	CHECK((int)SSCR.lane == 3 && (st_sscr_absent(&SSCR) & 2u) == 0u,
	      "stem 3 is under the hand (%d) and stem 1 is %s", (int)SSCR.lane,
	      (st_sscr_absent(&SSCR) & 2u) ? "still away" : "back");
	CHECK(S[1].song_frame == master() && FRAC[1] == FRAC[TRANSPORT] && D.seeks == seeks0,
	      "stem 1 came back at %u (master %u) with %u seek(s)", (unsigned)S[1].song_frame,
	      (unsigned)master(), (unsigned)(D.seeks - seeks0));
	CHECK((R.sscr.hold_mask & 2u) != 0u, "stem 1's volume is not waiting for its fader");
	CHECK(V.rejoin_max[1] <= 6u, "stem 1 took %u blocks to come back",
	      (unsigned)V.rejoin_max[1]);
	check_voice("switch");
	let_go();
	CHECK(st_sscr_absent(&SSCR) == 0u, "everything is back");
	CHECK(V.absent_blocks[0] == 0u && V.absent_blocks[2] == 0u,
	      "a stem whose fader never moved was detached");
	check_invariants("switch");
	CHECK(O.stalled_blocks == 0u && O.silent_blocks_max[0] == 0u &&
	      O.silent_blocks_max[2] == 0u, "an untouched stem stalled or went silent");
}

static void case_master_scratch_wins(void)
{
	uint32_t stall0;

	CASE("master scratch outranks it: the rocker lets the stem go, all four move as one "
	     "tape under the hand, and no fader takes a stem while it does");
	machine(0, 1000u);
	take(2, 600, 120u);
	go(80u);
	CHECK((int)SSCR.lane == 2, "no stem under the hand to begin with");
	stall0 = (uint32_t)O.stalled_blocks;
	R.ain1 = A_RUP;                         /* FUNCTION is already down */
	go(300u);
	CHECK(R.so.session && !R.sso.session && C.sscr_cmd == 0u,
	      "the rocker under FUNCTION: master session=%d stem session=%d",
	      (int)R.so.session, (int)R.sso.session);
	CHECK((int)SSCR.lane == ST_SSCR_NONE && st_sscr_absent(&SSCR) == 0u,
	      "a stem is still detached (%u) under a master scratch",
	      (unsigned)st_sscr_absent(&SSCR));
	CHECK(SCR.active, "the master scratch did not take the tape");
	/* a fader moved while the master hand is on: nothing */
	fader_to(0, R.fader[0] + 700, 150u);
	R.ain1 = A_RDOWN;
	go(200u);
	fader_to(0, R.fader[0] - 700, 150u);
	CHECK(R.sscr_engages == 1 && (int)SSCR.lane == ST_SSCR_NONE,
	      "a fader took a stem during a master scratch (engages=%d)", R.sscr_engages);
	R.ain1 = A_IDLE;
	go(200u);
	R.fn = false;
	go(300u);
	CHECK(!SCR.active && st_sscr_absent(&SSCR) == 0u, "not everything was let go");
	CHECK(O.stalled_blocks - stall0 <= 6u, "handing the tape from one hand to the other "
	      "stalled it for %u blocks", (unsigned)(O.stalled_blocks - stall0));
	check_invariants("master scratch over a stem scratch");
	CHECK(forward_stems_together(), "the four stems are not one tape afterwards");
	check_voice("master scratch wins");

	/* THE AUDIO THREAD'S OWN HALF. The two words are published one after
	 * the other, so a block can see the master's hand before the fader's
	 * word has gone: with BOTH on, no stem is detached. */
	machine(0, 1000u);
	take(1, 500, 100u);
	CHECK((int)SSCR.lane == 1 && (C.sscr_cmd & ST_SSCR_CMD_ON) != 0u, "no stem under the hand");
	C.scr_cmd = ST_SCR_CMD_ON;              /* a master hand, resting; no control pass runs */
	step(1u);
	CHECK((int)SSCR.lane == ST_SSCR_NONE, "a block that saw the master's hand left stem "
	      "%d detached", (int)SSCR.lane);
	step(20u);
	CHECK((int)SSCR.lane == ST_SSCR_NONE && SCR.active, "the stem was taken again under "
	      "the master's hand");
	C.scr_cmd = 0u;
	R.fn = false;
	go(300u);
	CHECK(st_sscr_absent(&SSCR) == 0u && forward_stems_together(), "not recovered");
	check_invariants("both words on");
}

static void case_reverse(void)
{
	uint32_t m0;

	CASE("reverse: a reversed stem is never detached, another stem scratches beside it, "
	     "and reversing the stem under the hand lets it go");
	machine(0, 1000u);
	reverse_gesture(0);
	go(200u);
	CHECK(S[0].reverse, "stem 0 is not reversed");
	/* the reversed stem's own fader */
	take(0, 700, 150u);
	go(100u);
	CHECK(!R.sso.session && V.voice_blocks == 0u && R.sscr_engages == 0,
	      "the reversed stem was taken by its fader (engages=%d)", R.sscr_engages);
	R.fn = false;
	go(100u);
	/* a forward stem, beside it */
	m0 = master();
	take(2, 500, 120u);
	fader_to(2, R.fader[2] - 800, 200u);
	go(100u);
	CHECK((int)SSCR.lane == 2 && S[0].reverse && O.rev_bad == 0u,
	      "stem 2 under the hand beside a reversed stem: lane=%d rev_bad=%u",
	      (int)SSCR.lane, (unsigned)O.rev_bad);
	CHECK(master() > m0, "the master stopped");
	let_go();
	go(200u);
	CHECK(st_sscr_absent(&SSCR) == 0u && S[2].song_frame == master() && S[0].reverse,
	      "after the release: absent=%u stem2=%u master=%u", (unsigned)st_sscr_absent(&SSCR),
	      (unsigned)S[2].song_frame, (unsigned)master());
	check_voice("beside a reversed stem");
	CHECK(O.stalled_blocks == 0u && O.silent_blocks_max[1] == 0u &&
	      O.silent_blocks_max[3] == 0u, "a forward stem that was not touched went silent");
	check_invariants("beside a reversed stem");

	/* THE AUDIO THREAD'S OWN HALF: commanded to take a reversed stem (a
	 * word published before the reverse reached the gesture), it does not */
	C.sscr_cmd = ST_SSCR_CMD_ON | (0u << ST_SSCR_CMD_STEM_SHIFT) | (0x55u << ST_SSCR_CMD_SEQ_SHIFT);
	step(6u);
	CHECK((int)SSCR.lane == ST_SSCR_NONE && S[0].reverse && O.rev_bad == 0u,
	      "the voice took a reversed stem when told to (lane=%d)", (int)SSCR.lane);
	C.sscr_cmd = 0u;
	go(100u);

	/* the stem under the hand is reversed: FUNCTION + Track x2 */
	machine(0, 1000u);
	take(1, 500, 120u);
	go(60u);
	CHECK((int)SSCR.lane == 1, "no stem under the hand");
	trk_tap(1);
	CHECK(!R.sso.session, "a Track button down did not end the stem scratch");
	trk_tap(1);
	R.fn = false;
	go(200u);
	CHECK(S[1].reverse && st_sscr_absent(&SSCR) == 0u && (int)SSCR.lane == ST_SSCR_NONE,
	      "reverse on the stem under the hand: reversed=%d absent=%u", (int)S[1].reverse,
	      (unsigned)st_sscr_absent(&SSCR));
	CHECK(O.rev_bad == 0u && n_reversed() == 1u, "the reversed stem's audio is not its "
	      "tape (%u), or %u stems are reversed", (unsigned)O.rev_bad, n_reversed());
	check_invariants("reverse on the stem under the hand");
}

/* ====================================================================== */
/* E. LOOPS, PITCH, FX                                                     */
/* ====================================================================== */

static uint32_t latch_loop(void)
{
	R.ain0 = T_PLAY;
	go(700u);
	R.fn = true;
	go(120u);
	R.fn = false;
	go(80u);
	R.ain0 = T_IDLE;
	go(200u);
	return R.ctl.loop.start_frame;
}

static void loop_case(int half, const char *what)
{
	uint32_t lo, hi, laps0, stall0, k;

	machine(half, 1000u);
	(void)latch_loop();
	CHECK(C.loop_active && C.lp_hi > C.lp_lo, "%s: no latched loop", what);
	lo = C.lp_lo;
	hi = C.lp_hi;
	go(300u);
	laps0 = O.laps;
	/* (engaging a loop loads its pin, and in this storage model that costs
	 * the ring a few blocks -- before any fader has moved, and the same in
	 * the scratch gate. What is counted here starts after it.) */
	stall0 = (uint32_t)O.stalled_blocks;
	v_reset();
	take(2, 400, 100u);
	/* pushed far past both ends of the loop */
	fader_to(2, 3600, 400u);
	go(150u);
	CHECK((int)SSCR.lane == 2, "%s: no stem under the hand in the loop", what);
	CHECK(SSCR.pos <= hi - 2u && V.pos_max <= hi - 2u,
	      "%s: the stem went to %u; the loop ends at %u", what, (unsigned)V.pos_max,
	      (unsigned)hi);
	fader_to(2, 100, 500u);
	go(150u);
	CHECK(V.pos_min >= lo, "%s: the stem went to %u; the loop starts at %u", what,
	      (unsigned)V.pos_min, (unsigned)lo);
	/* pushing at an end gathers nothing: the first movement back is heard */
	{
		const uint32_t at = SSCR.pos;

		fader_to(2, 300, 80u);
		go(120u);
		CHECK(SSCR.pos > at + 600u, "%s: after standing at the loop's start, 200 counts "
		      "up moved the stem %u frames", what, (unsigned)(SSCR.pos - at));
	}
	/* strokes for as long as two laps of the master take */
	for (k = 0; k < 40u && O.laps - laps0 < 2u; k++) {
		fader_to(2, R.fader[2] + 700, 90u);
		fader_to(2, R.fader[2] - 700, 90u);
	}
	CHECK(O.laps - laps0 >= 2u && O.laps_exact == O.laps,
	      "%s: the master's loop under a stem scratch: %u laps, %u exact", what,
	      (unsigned)(O.laps - laps0), (unsigned)O.laps_exact);
	CHECK(V.pos_min >= lo && V.pos_max <= hi - 2u, "%s: the stem left the loop: "
	      "[%u,%u] against [%u,%u)", what, (unsigned)V.pos_min, (unsigned)V.pos_max,
	      (unsigned)lo, (unsigned)hi);
	let_go();
	go(200u);
	CHECK(st_sscr_absent(&SSCR) == 0u && S[2].song_frame == master() &&
	      FRAC[2] == FRAC[TRANSPORT] && master() >= lo && master() < hi,
	      "%s: released inside the loop: absent=%u stem=%u master=%u loop=[%u,%u)", what,
	      (unsigned)st_sscr_absent(&SSCR), (unsigned)S[2].song_frame, (unsigned)master(),
	      (unsigned)lo, (unsigned)hi);
	for (k = 0; k < NS; k++) {
		CHECK(k == 2u || O.silent_blocks_max[k] == 0u, "%s: stem %u went silent for %u "
		      "block(s)", what, (unsigned)k, (unsigned)O.silent_blocks_max[k]);
	}
	check_voice(what);
	check_invariants(what);
	CHECK(O.stalled_blocks == stall0, "%s: the transport stalled %u block(s) with a stem "
	      "under the hand", what, (unsigned)(O.stalled_blocks - stall0));
	CHECK(V.apart == 0u && V.frac_apart == 0u, "%s: stems apart at a block edge", what);
	/* the loop's own release is what it was: the lap in flight plays out
	 * and the song goes on past the end */
	R.ain0 = T_PLAY;
	go(100u);
	R.ain0 = T_IDLE;
	for (k = 0; k < 60u && master() <= hi; k++) {
		go(100u);
	}
	CHECK(!C.loop_active && master() > hi, "%s: the loop did not release as it does "
	      "(active=%d master=%u end=%u)", what, (int)C.loop_active, (unsigned)master(),
	      (unsigned)hi);
	check_invariants(what);
}

static void case_loops(void)
{
	CASE("inside a latched loop the stem stays inside it, the master laps exactly, and "
	     "release puts the stem at the master's place in the loop -- at three pitches");
	loop_case(0, "loop at 1x");
	loop_case(4, "loop at +4");
	loop_case(-5, "loop at -5");

	/* A SHORT LOOP, shorter than the fader's travel: the stem is stopped
	 * by both of its ends, and stands on them */
	{
		uint32_t lo, hi, laps0;

		machine(0, 1000u);
		lo = master() + 3000u;
		hi = lo + 9000u;
		loop_on(lo, hi);
		go(600u);
		CHECK(master() >= lo && master() < hi, "the master is not in the short loop");
		laps0 = O.laps;
		v_reset();
		R.fader[1] = 1800;
		take(1, 300, 60u);
		fader_to(1, 3600, 300u);
		go(150u);
		CHECK((int)SSCR.lane == 1 && V.pos_max <= hi - 2u && SSCR.pos >= hi - 8u,
		      "pushed past the end of a 9000-frame loop: the stem went to %u and stands "
		      "at %u; the loop is [%u,%u)", (unsigned)V.pos_max, (unsigned)SSCR.pos,
		      (unsigned)lo, (unsigned)hi);
		fader_to(1, 200, 400u);
		go(150u);
		CHECK(V.pos_min >= lo && SSCR.pos == lo, "pulled past the start: the stem went "
		      "to %u and stands at %u; the loop starts at %u", (unsigned)V.pos_min,
		      (unsigned)SSCR.pos, (unsigned)lo);
		CHECK(O.laps - laps0 >= 4u && O.laps_exact == O.laps, "the master's short loop: "
		      "%u laps, %u exact", (unsigned)(O.laps - laps0), (unsigned)O.laps_exact);
		let_go();
		go(200u);
		CHECK(st_sscr_absent(&SSCR) == 0u && S[1].song_frame == master() &&
		      master() >= lo && master() < hi, "released in the short loop: stem at %u, "
		      "master at %u", (unsigned)S[1].song_frame, (unsigned)master());
		check_voice("short loop");
		check_invariants("short loop");
		CHECK(others_silent_max(1u) == 0u, "another stem went silent in the short loop");
		loop_off();
		go(300u);
		CHECK(master() > hi, "the short loop did not release");
	}
}

static void case_momentary_loop(void)
{
	uint32_t hi;

	CASE("a momentary loop engaged and released while a stem is under the hand");
	machine(0, 1000u);
	take(0, 500, 120u);
	go(60u);
	R.ain0 = T_PLAY;                /* a Track/PLAY press ends the stem scratch... */
	go(700u);
	CHECK(!R.sso.session && st_sscr_absent(&SSCR) == 0u,
	      "PLAY held under FUNCTION: stem session=%d absent=%u", (int)R.sso.session,
	      (unsigned)st_sscr_absent(&SSCR));
	R.fn = false;
	go(400u);
	hi = C.lp_hi;
	R.ain0 = T_IDLE;
	go(600u);
	(void)hi;
	check_invariants("momentary loop");
	CHECK(forward_stems_together(), "the stems are not together after the loop");
	check_voice("momentary loop");
}

static void case_fx(void)
{
	uint8_t latch0, act0;
	int moves0;

	CASE("FX mode open: a stem scratch arms as it does outside it, and changes no latch, "
	     "no target and no effect");
	machine(0, 1000u);
	fx_chord();
	CHECK(R.fxo.fx_open, "the overlay did not open");
	latch_gesture(1);
	latch0 = R.fxo.latch_mask;
	act0 = R.fxo.active_mask;
	moves0 = R.target_moves;
	take(3, 600, 120u);
	fader_to(3, R.fader[3] - 900, 200u);
	go(100u);
	CHECK(R.sso.session && (int)SSCR.lane == 3, "no stem scratch with the overlay open "
	      "(session=%d lane=%d)", (int)R.sso.session, (int)SSCR.lane);
	let_go();
	go(200u);
	CHECK(R.fxo.latch_mask == latch0 && R.fxo.active_mask == act0 && R.target_moves == moves0 &&
	      R.fxo.fx_open, "the stem scratch changed the overlay: latched %u->%u active %u->%u "
	      "target moves %d->%d open=%d", (unsigned)latch0, (unsigned)R.fxo.latch_mask,
	      (unsigned)act0, (unsigned)R.fxo.active_mask, moves0, R.target_moves,
	      (int)R.fxo.fx_open);
	CHECK(st_sscr_absent(&SSCR) == 0u, "the stem did not come back");
	check_voice("FX mode");
	check_others("FX mode", 3u);
}

/* ====================================================================== */
/* F. STORAGE                                                              */
/* ====================================================================== */

static void case_storage(void)
{
	uint32_t i, k, reads0[NS], ms;

	CASE("storage: a stem scratched as fast as it will go, for ten seconds, never costs "
	     "the other three a block -- and a stem whose storage is late simply waits");
	machine(0, 1000u);
	take(1, 300, 60u);
	for (k = 0; k < NS; k++) {
		reads0[k] = ST.reads_stem[k];
	}
	ms = (uint32_t)(R.t_us / 1000u);
	for (i = 0; i < 25u; i++) {
		fader_to(1, 3500, 180u);        /* ~2.5x: more than the record will do */
		fader_to(1, 200, 180u);
	}
	ms = (uint32_t)(R.t_us / 1000u) - ms;
	CHECK(V.v_peak[0] > 300 * 256 && V.v_peak[1] > 300 * 256,
	      "the hand never got the record above %d / %d frames a block",
	      (int)V.v_peak[0] / 256, (int)V.v_peak[1] / 256);
	CHECK(O.stalled_blocks == 0u && others_silent_max(1u) == 0u,
	      "nine seconds of hard scratching on one stem: %u stalled block(s), %u silent "
	      "block(s) on another stem", (unsigned)O.stalled_blocks,
	      (unsigned)others_silent_max(1u));
	for (k = 0; k < NS; k++) {
		const uint32_t n = ST.reads_stem[k] - reads0[k];

		if (k == 1u) {
			/* at most a batch every 3 blocks, were it at 2x throughout */
			CHECK(n <= ms * 1000u / BLOCK_US / 3u + 8u, "the scratched stem cost %u "
			      "reads in %u ms", (unsigned)n, (unsigned)ms);
		} else {
			/* a batch every 1530 frames, and nothing more */
			CHECK(n <= ms * 48u / 1530u + 3u, "stem %u cost %u reads in %u ms: more "
			      "than ordinary playback's", (unsigned)k, (unsigned)n, (unsigned)ms);
		}
	}
	printf("    hard scratch: %u ms, voice capped %llu of %llu blocks, missed %llu; reads "
	       "%u/%u/%u/%u\n", (unsigned)ms, (unsigned long long)V.capped,
	       (unsigned long long)V.voice_blocks, (unsigned long long)V.missed,
	       (unsigned)(ST.reads_stem[0] - reads0[0]), (unsigned)(ST.reads_stem[1] - reads0[1]),
	       (unsigned)(ST.reads_stem[2] - reads0[2]), (unsigned)(ST.reads_stem[3] - reads0[3]));
	CHECK(V.missed <= V.voice_blocks / 50u, "the voice ran off its own tape in %llu of "
	      "%llu blocks: the runway cap is not holding", (unsigned long long)V.missed,
	      (unsigned long long)V.voice_blocks);
	check_voice("hard scratch");
	check_others("hard scratch", 1u);
	let_go();
	go(200u);
	CHECK(st_sscr_absent(&SSCR) == 0u && S[1].song_frame == master(), "not back afterwards");

	/* the scratched stem's storage goes away entirely */
	machine(0, 1000u);
	take(2, 400, 100u);
	go(100u);
	ST.blackout_us[2] = 3000000;
	v_reset();
	fader_to(2, 3400, 600u);
	fader_to(2, 300, 600u);
	CHECK(V.capped > 0u, "with no storage behind it the voice was never held back");
	CHECK(O.stalled_blocks == 0u && others_silent_max(2u) == 0u,
	      "one stem's storage failing under the hand: %u stalled, %u silent on another",
	      (unsigned)O.stalled_blocks, (unsigned)others_silent_max(2u));
	check_voice("storage gone under the hand");
	check_others("storage gone under the hand", 2u);
	/* released while it is still away: the stem waits, the song does not */
	R.fn = false;
	go(300u);
	CHECK(O.stalled_blocks == 0u && others_silent_max(2u) == 0u,
	      "a stem that cannot come back yet held the others up (%u stalled)",
	      (unsigned)O.stalled_blocks);
	CHECK(S[2].song_frame == master() && FRAC[2] == FRAC[TRANSPORT],
	      "the waiting stem is not with the master (%u, %u)", (unsigned)S[2].song_frame,
	      (unsigned)master());
	go(3200u);
	CHECK(st_sscr_absent(&SSCR) == 0u, "storage is back and the stem is not");
	check_invariants("storage gone under the hand");

	/* ANOTHER stem's storage is late while one is scratched: that is the
	 * transport's ordinary starvation, with its ordinary bounded stall --
	 * the stem under the hand neither hides it nor adds to it */
	machine(0, 1000u);
	take(0, 400, 100u);
	go(100u);
	ST.blackout_us[3] = 400000;
	go(1500u);
	CHECK(O.stalled_blocks <= ST_XPORT_STALL_PATIENCE_BLOCKS + 1u,
	      "a late stem beside a scratched one stalled the song for %u blocks (patience "
	      "is %u)", (unsigned)O.stalled_blocks, (unsigned)ST_XPORT_STALL_PATIENCE_BLOCKS);
	CHECK(O.silent_blocks_max[1] == 0u && O.silent_blocks_max[2] == 0u,
	      "a stem with its storage intact went silent");
	check_invariants("another stem late");
	let_go();

	/* EVERY other stem's storage gone: the song waits, as it always has --
	 * the scratched stem does not carry it on alone, in silence */
	machine(0, 1000u);
	take(0, 400, 100u);
	go(100u);
	{
		const uint32_t m0 = master();

		ST.blackout_us[1] = ST.blackout_us[2] = ST.blackout_us[3] = 600000;
		go(500u);
		CHECK(master() - m0 < 3200u, "with nothing else in memory the song ran on %u "
		      "frames in silence", (unsigned)(master() - m0));
	}
	go(1500u);
	let_go();
	go(300u);
	CHECK(st_sscr_absent(&SSCR) == 0u && forward_stems_together(), "not recovered");
	check_invariants("all other storage gone");
}

/* ====================================================================== */
/* G. POWER AND CONTROL SAFETY                                             */
/* ====================================================================== */

static void case_power(void)
{
	uint32_t t0;

	CASE("the power hold: a fader at rest under FUNCTION powers off at 5.000 s with a "
	     "stem under the hand or not; a moving one never does");
	/* FUNCTION alone, jittering rail */
	machine(0, 500u);
	R.fader_noise = 6;
	R.fn = true;
	t0 = (uint32_t)(R.t_us / 1000u);
	go(5600u);
	CHECK(R.pw_off && R.pw_off_ms - t0 >= ST_PWR_OFF_MS &&
	      R.pw_off_ms - t0 <= ST_PWR_OFF_MS + 32u,
	      "FUNCTION alone: off=%d after %u ms (want %u)", (int)R.pw_off,
	      (unsigned)(R.pw_off_ms - t0), (unsigned)ST_PWR_OFF_MS);

	/* a stem under the hand, the hand at rest */
	machine(0, 500u);
	R.fader_noise = 6;
	take(1, 500, 120u);
	t0 = (uint32_t)(R.t_us / 1000u);
	go(5600u);
	CHECK(R.sso.session, "the session closed by itself");
	CHECK(R.pw_off && R.pw_off_ms - t0 >= ST_PWR_OFF_MS - 16u &&
	      R.pw_off_ms - t0 <= ST_PWR_OFF_MS + ST_PWR_FADER_ACTIVE_MS + 40u,
	      "a stem under a resting hand: off=%d, %u ms after the fader stopped (want %u, "
	      "and up to %u more for its last movement)", (int)R.pw_off,
	      (unsigned)(R.pw_off_ms - t0), (unsigned)ST_PWR_OFF_MS,
	      (unsigned)ST_PWR_FADER_ACTIVE_MS);

	/* twenty seconds of scratching with half-second rests */
	machine(0, 500u);
	take(2, 400, 80u);
	for (t0 = 0; t0 < 20u; t0++) {
		fader_to(2, R.fader[2] + 500, 100u);
		go(400u);
		fader_to(2, R.fader[2] - 500, 100u);
		go(400u);
	}
	CHECK(!R.pw_off && R.sso.session, "twenty seconds of scratching: off=%d session=%d",
	      (int)R.pw_off, (int)R.sso.session);
	CHECK(R.fader_reads_pass_max <= 1u, "a pass made %u fader conversions",
	      R.fader_reads_pass_max);
	/* ...and then the hand rests */
	t0 = (uint32_t)(R.t_us / 1000u);
	go(5600u);
	CHECK(R.pw_off && R.pw_off_ms - t0 <= ST_PWR_OFF_MS + 32u,
	      "after the last stroke: off=%d at %u ms", (int)R.pw_off,
	      (unsigned)(R.pw_off_ms - t0));
}

static void case_control_safety(void)
{
	uint32_t k;

	CASE("control safety: a stopped song, a Volume press and a consumed FUNCTION take "
	     "no stem; a session never outlives FUNCTION");
	/* the transport stopped */
	machine(0, 500u);
	R.stopped = true;
	take(1, 700, 150u);
	go(100u);
	CHECK(!R.sso.session && R.sscr_engages == 0, "a stem was taken from a stopped song");
	R.fn = false;
	R.stopped = false;
	go(100u);
	/* a Volume button held */
	R.ain1 = A_VDOWN;
	take(1, 700, 150u);
	CHECK(!R.sso.session && R.sscr_engages == 0, "a stem was taken with a Volume button "
	      "down");
	R.ain1 = A_IDLE;
	R.fn = false;
	go(200u);
	/* stopping the song under the hand */
	machine(0, 500u);
	take(3, 500, 120u);
	CHECK(R.sso.session, "no session");
	R.stopped = true;
	go(60u);
	CHECK(!R.sso.session && (int)SSCR.lane == ST_SSCR_NONE,
	      "the song stopped and a stem is still under the hand");
	R.stopped = false;
	go(60u);
	CHECK(!R.sso.session, "the same hold took the stem again without the fader moving");
	R.fn = false;
	go(200u);
	CHECK(st_sscr_absent(&SSCR) == 0u, "not back");
	/* every session ends with FUNCTION, whatever the fader is doing */
	machine(0, 500u);
	for (k = 0; k < 12u; k++) {
		take(k & 3u, (k & 1u) ? 500 : -500, 90u);
		R.fn = false;
		fader_to(k & 3u, R.fader[k & 3u] + ((k & 1u) ? -300 : 300), 60u);
		CHECK(!R.sso.session && C.sscr_cmd == 0u, "press %u: the session outlived "
		      "FUNCTION", (unsigned)k);
		go(120u);
		CHECK(st_sscr_absent(&SSCR) == 0u, "press %u: stem not back (absent=%u)",
		      (unsigned)k, (unsigned)st_sscr_absent(&SSCR));
	}
	CHECK(R.sscr_engages == 12 && R.sscr_releases == 12, "12 presses: %d engages, %d "
	      "releases", R.sscr_engages, R.sscr_releases);
	check_voice("twelve presses");
	check_invariants("twelve presses");
	CHECK(O.stalled_blocks == 0u, "stalled");
}

/* ====================================================================== */
/* H. THE SONG'S EDGES, AND A LONG RUN                                     */
/* ====================================================================== */

static void case_song_edges(void)
{
	uint32_t i, ended = 0u;

	CASE("the song's edges: the stem stops at frame 0 and at the last frame, and the "
	     "song still ends the ordinary way with a stem under the hand");
	machine(0, 100u);
	R.fader[0] = 3400;
	go(60u);
	take(0, -3200, 900u);           /* 20800 frames back, from about 20000 in */
	go(200u);
	CHECK((int)SSCR.lane == 0 && SSCR.pos == 0u && SSCR.v_q8 == 0,
	      "pulled far before the start: the stem is at %u (v=%d)", (unsigned)SSCR.pos,
	      (int)SSCR.v_q8);
	fader_to(0, R.fader[0] + 200, 80u);
	go(120u);
	CHECK(SSCR.pos > 600u, "the first movement forward from frame 0 moved it %u frames",
	      (unsigned)SSCR.pos);
	check_voice("start of song");
	check_others("start of song", 0u);
	let_go();

	/* near the end */
	rig_init(0);
	machine_init(SSG_SONG);
	set_rate(rate_for_half(0));
	v_reset();
	R.fader[3] = 300;
	go(60u);
	for (i = 0; i < NS; i++) {
		(void)st_stream_seek(&S[i], SSG_SONG - 22000u);
	}
	go(20u);
	take(3, 3300, 300u);            /* 21450 frames on, with about 18000 to go */
	go(60u);
	/* (it closes on the last frame it may use as on any target: the final
	 * frames take a few blocks, and the song is about to end) */
	CHECK((int)SSCR.lane == 3 && SSCR.pos >= SSG_SONG - 8u && SSCR.pos <= SSG_SONG - 2u &&
	      V.pos_max <= SSG_SONG - 2u,
	      "pushed far past the end: the stem is at %u (last usable %u)", (unsigned)SSCR.pos,
	      (unsigned)(SSG_SONG - 2u));
	check_voice("end of song");
	/* the master runs out with the stem still under the hand */
	go(900u);
	for (i = 0; i < NS; i++) {
		if (S[i].state == ST_STREAM_END_OF_SONG) {
			ended++;
		}
	}
	CHECK(ended == NS, "the song ended on %u of 4 heads", (unsigned)ended);
	CHECK((int)SSCR.lane == ST_SSCR_NONE && st_sscr_absent(&SSCR) == 0u && !st_sscr_busy(&SSCR),
	      "the song is over and a stem is still under the hand");
	R.fn = false;
	go(100u);
}

static void case_soak(void)
{
	uint32_t i, rnd = 2463534242u, loops = 0u, stall_loop;
	unsigned k;

	CASE("a long run: two minutes of presses, strokes, rests, switches and loops at four "
	     "pitches, with a jittering rail");
	for (k = 0; k < 4u; k++) {
		static const int halves[4] = { 0, 3, -4, 9 };

		machine(halves[k], 1000u);
		R.fader_noise = 5;
		stall_loop = 0u;
		for (i = 0; i < 60u; i++) {
			unsigned f, n, j;

			rnd ^= rnd << 13;
			rnd ^= rnd >> 17;
			rnd ^= rnd << 5;
			f = rnd & 3u;
			n = 1u + ((rnd >> 4) & 3u);
			{
				/* (a loop's pin being loaded or dropped costs this
				 * storage model a few blocks with no fader moving:
				 * counted apart) */
				const uint32_t s0 = (uint32_t)O.stalled_blocks;

				if (((rnd >> 8) & 15u) == 0u && !C.loop_active) {
					(void)latch_loop();
					loops++;
				} else if (((rnd >> 8) & 15u) == 1u && C.loop_active) {
					R.ain0 = T_PLAY;
					go(100u);
					R.ain0 = T_IDLE;
					go(300u);
				}
				stall_loop += (uint32_t)O.stalled_blocks - s0;
			}
			R.fn = true;
			go(40u + ((rnd >> 12) & 63u));
			for (j = 0; j < n; j++) {
				int to;

				rnd ^= rnd << 13;
				rnd ^= rnd >> 17;
				rnd ^= rnd << 5;
				to = 100 + (int)(rnd % 3500u);
				fader_to(f, to, 40u + ((rnd >> 16) & 255u));
				go((rnd >> 24) & 127u);
				if (((rnd >> 5) & 7u) == 0u) {
					go(200u);
					f = (f + 1u) & 3u;       /* another fader, after a rest */
				}
			}
			R.fn = false;
			go(100u + ((rnd >> 20) & 255u));
			CHECK(st_sscr_absent(&SSCR) == 0u || V.rejoin_now[f] < 40u,
			      "pitch %d press %u: a stem has not come back", halves[k], (unsigned)i);
		}
		go(500u);
		CHECK(st_sscr_absent(&SSCR) == 0u && !R.sso.session,
		      "pitch %d: a stem is still away at the end (absent=%u)", halves[k],
		      (unsigned)st_sscr_absent(&SSCR));
		CHECK(O.stalled_blocks == stall_loop, "pitch %d: %u stalled block(s) outside the "
		      "loop gestures", halves[k], (unsigned)(O.stalled_blocks - stall_loop));
		CHECK(V.others_touched == 0u && V.apart == 0u && V.frac_apart == 0u,
		      "pitch %d: touched=%u apart=%u frac=%u", halves[k],
		      (unsigned)V.others_touched, (unsigned)V.apart, (unsigned)V.frac_apart);
		CHECK(R.fader_reads_pass_max <= 1u, "pitch %d: %u fader conversions in one pass",
		      halves[k], R.fader_reads_pass_max);
		CHECK(V.voice_blocks > 2000u, "pitch %d: only %llu blocks under a hand",
		      halves[k], (unsigned long long)V.voice_blocks);
		check_voice("soak");
		check_invariants("soak");
		printf("    pitch %+d: %llu blocks, %llu under a hand, %d takes, %d switches, "
		       "capped %llu, missed %llu, rejoin max %u/%u/%u/%u blocks\n", halves[k],
		       (unsigned long long)V.blocks, (unsigned long long)V.voice_blocks,
		       R.sscr_engages, R.sscr_switches, (unsigned long long)V.capped,
		       (unsigned long long)V.missed, (unsigned)V.rejoin_max[0],
		       (unsigned)V.rejoin_max[1], (unsigned)V.rejoin_max[2],
		       (unsigned)V.rejoin_max[3]);
	}
	CHECK(loops >= 2u, "the run latched only %u loop(s)", (unsigned)loops);
}

int main(void)
{
	case_function_alone();
	case_take_and_direction();
	case_stationary();
	case_rhythm_and_speed();
	case_release();
	case_declick();
	case_volume();
	case_switch();
	case_master_scratch_wins();
	case_reverse();
	case_loops();
	case_momentary_loop();
	case_fx();
	case_storage();
	case_power();
	case_control_safety();
	case_song_edges();
	case_soak();

	printf("\n%s (%d cases, %d checks, %d failures)\n",
	       g_failures ? "STEM SCRATCH GATE FAILED" : "STEM SCRATCH GATE PASSED",
	       g_cases, g_checks, g_failures);
	printf("NOTE: production gesture, voice, transport, stream, mailbox and power-hold code "
	       "against a MODELLED\n      streamer, tape and FADERS. The fader rail's real noise "
	       "is unmeasured; nothing here is the\n      device and nothing here is how it "
	       "sounds.\n");
	return g_failures ? 1 : 0;
}
