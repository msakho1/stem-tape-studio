/*
 * test_reverse_compose_gate.c -- A REVERSE ASKED FOR WITH THE BUTTONS, IN FX
 * MODE, HEARD IN THE RENDERED AUDIO (st70).
 *
 * The st69 hardware report: with the FX overlay open, FUNCTION + a double
 * press of a Track button flashed that button's light and reversed nothing.
 * The light was the effect's latch. Every gate was green, because the gates
 * that pressed buttons stopped at "a reverse toggle was requested", the gates
 * that rendered a reversed stem were handed the request directly, and no gate
 * did both with the overlay open.
 *
 * This one does both. A flashing light or a control flag is not accepted as
 * evidence of anything here: the checks are on the audio engine's own heads
 * and on the samples it rendered.
 *
 * WHAT IS REAL AND WHAT IS MODELLED.
 *
 *   REAL PRODUCTION CODE:
 *     st_ctl_pass.h and everything under it (st_fx_ctl.c, st_ctl.c,
 *     st_loop.c, st_ladder.c, st_vol_route.h) -- the control pass main.c
 *     runs, fed raw rail readings
 *     the whole of test_transport_gate.c's machine, included unchanged: the
 *     real transport, stream, mailbox, resampler-cursor and reverse code, a
 *     tape whose samples encode (stem, song frame), and its own checks that
 *     every rendered sample -- forward or reversed -- is the tape at that
 *     head's cursor
 *
 *   TRANSCRIBED from main.c: stem_ctl_apply()'s hand-off of the dispatcher's
 *   output to the audio thread (reverse request = track + 1; loop bounds;
 *   loop exit), and the rocker's semitone step.
 *
 *   MODELLED: the two ADC rails and the FUNCTION pin; the streamer and the
 *   tape, as in test_transport_gate.c. One control pass per 8 ms of audio
 *   (25 ms while an unconsumed FUNCTION hold has main.c in its FUNCTION
 *   branch), against 5.333 ms audio blocks.
 *
 *   NOT HERE: the FX rack's DSP. The overlay is open and effects are held and
 *   latched because that is the state the defect needed; what an effect does
 *   to the samples is test_fx_gate.c's and test_fx_wiring_gate.c's.
 */

#define main transport_gate_main
#include "test_transport_gate.c"
#undef main

#include "st_ctl.h"
#include "st_ctl_pass.h"
#include "st_fx_ctl.h"
#include "st_ladder.h"
#include "st_vol_ladder.h"
#include "st_vol_route.h"
#ifdef RCG_SSCR
#include "st_pwr_hold.h"
#endif

/* AIN1 / AIN0 band centres (st_vol_ladder.h, st_ladder.c) */
#define A_IDLE   5
#define A_RDOWN  404
#define A_RUP    1220
#define A_BOTH   2024
#define T_IDLE   0
#define T_PLAY   1813
static const int T_BTN[4] = { 205, 400, 727, 1213 };

#define FPB        24000u            /* 120 BPM */
#define BLOCK_US   5333u

static struct {
	st_vol_route_t vr;
	st_fx_ctl_t    fx;
	st_fx_out_t    fxo;
	st_ctl_t       ctl;
	st_ctl_out_t   co;
	st_scr_ctl_t   scr;           /* st72: master scratch's gesture */
	st_scr_out_t   so;
	int            scr_engages, scr_releases, scr_turns, scr_scrubs, scr_conflicts;
	/* st73: the input half of the chain, [0] forward [1] backward */
	int            scr_raw[2], scr_deb[2], scr_strokes[2];
	int            pitch_clicks;  /* rocker commits that reached the pitch control */
	int            target_moves;  /* FX target walks */
	st_ladder_t    fxlad;
	int            ain0, ain1;
	bool           fn;
	uint64_t       t_us;          /* audio time */
	uint64_t       next_pass_us;
	int            half;          /* the rocker's semitone setting */
	int            reverse_toggles, play_taps, loop_enters, loop_exits, fn_taps;
	uint8_t        solo_seen;
#ifdef RCG_SSCR
	/* st77: the four faders, the ONE conversion a pass makes of them, the
	 * fader gesture, the stem volumes -- and the power service, which is
	 * fed that same one reading before anything else in the pass runs. */
	int            fader[4];            /* where each one physically is, counts */
	int            fader_noise;         /* +/- counts of jitter on every reading */
	uint32_t       fader_lcg;
	unsigned       fader_reads;         /* conversions, all told */
	unsigned       fader_reads_pass_max;
	unsigned       passes;
	uint8_t        fader_rr;            /* main.c: s_fader_rr */
	uint8_t        vol_fi;              /* main.c: the ordinary poll's `fi` */
	uint16_t       vol_q8[4];           /* main.c: trk[].vol_q8 */
	int32_t        pub_raw;             /* main.c: s_fader_pub_raw / _idx */
	uint8_t        pub_idx;
	int32_t        fn_raw;              /* main.c: s_fader_fn_raw / _idx */
	uint8_t        fn_idx;
	st_sscr_ctl_t  sscr;
	st_sscr_out_t  sso;
	int            sscr_engages, sscr_releases, sscr_switches;
	unsigned       session_passes, owner_reads;   /* passes with a stem taken; ... that read its fader */
	st_pwr_t       pw;
	bool           pw_off;
	uint32_t       pw_off_ms;
	bool           stopped;             /* the control thread's g_playing == 0 */
#endif
} R;

#ifdef RCG_SSCR
/* One conversion of one fader: where it is, and the rail's jitter on top. */
static int rig_fader_read(unsigned k)
{
	int v = R.fader[k & 3u];

	R.fader_reads++;
	if (R.fader_noise > 0) {
		R.fader_lcg = R.fader_lcg * 1664525u + 1013904223u;
		v += (int)((R.fader_lcg >> 16) % (uint32_t)(2 * R.fader_noise + 1)) - R.fader_noise;
	}
	return (v < 0) ? 0 : v;
}
#endif

static void rig_init(int half)
{
	memset(&R, 0, sizeof(R));
	st_vol_route_reset(&R.vr);
	st_fx_ctl_reset(&R.fx);
	st_ctl_reset(&R.ctl);
	st_scr_ctl_reset(&R.scr);
	st_ladder_reset(&R.fxlad);
	R.ain0 = T_IDLE;
	R.ain1 = A_IDLE;
	R.half = half;
#ifdef RCG_SSCR
	{
		unsigned k;

		st_sscr_ctl_reset(&R.sscr);
		st_pwr_init_on(&R.pw);
		R.pub_raw = -1;
		R.fn_raw = -1;
		R.fader_lcg = 12345u;
		for (k = 0; k < 4u; k++) {
			R.fader[k] = 1850;
			R.vol_q8[k] = (uint16_t)(1850u * 256u / 3700u);
		}
	}
#endif
	machine_init(900000u);
	set_rate(rate_for_half(half));
}

/* One production control pass, and main.c's hand-off of what it decided. */
static void control_pass(void)
{
	const st_ctl_pass_t p = {
		.fx_ladder = &R.fxlad, .vol = &R.vr, .fx = &R.fx, .fxo = &R.fxo,
		.ctl = &R.ctl, .co = &R.co, .scr = &R.scr, .so = &R.so,
	};
	st_ctl_pass_in_t pi;
	enum vol_btn vraw;
	bool fn_branch;
	bool fn_fast;
#ifdef RCG_SSCR
	const unsigned reads0 = R.fader_reads;
#endif

	st_ctl_pass_ladder(&p, R.ain0);
#ifdef RCG_SSCR
	/* main.c: power_hold_service(), above everything. ONE fader while
	 * FUNCTION is down -- the reading the ordinary poll left otherwise --
	 * and the decision is st_pwr_hold.c's, from that and the two rails. */
	{
		st_pwr_in_t wi;
		st_pwr_out_t wo;

		if (R.fn) {
			R.pub_idx = R.fader_rr;
			R.pub_raw = rig_fader_read(R.fader_rr);
			R.fader_rr = (uint8_t)((R.fader_rr + 1u) & 3u);
		}
		memset(&wi, 0, sizeof(wi));
		wi.fn_down     = R.fn;
		wi.ain0_active = st_ladder_mask(&R.fxlad) != 0u || st_ladder_play(&R.fxlad);
		wi.ain1_active = st_vol_decode(R.ain1) != VOL_NONE;
		wi.fader_idx   = R.pub_idx;
		wi.fader_raw   = R.pub_raw;
		wi.now_ms      = (int64_t)(R.t_us / 1000u);
		R.fn_idx = R.pub_idx;
		R.fn_raw = R.fn ? R.pub_raw : -1;
		R.pub_raw = -1;
		st_pwr_service(&R.pw, &wi, &wo);
		if (wo.off_due && !R.pw_off) {
			R.pw_off = true;
			R.pw_off_ms = (uint32_t)(R.t_us / 1000u);
		}
	}
#endif
	memset(&pi, 0, sizeof(pi));
	pi.trk_raw         = R.ain0;
	pi.vraw            = st_vol_decode(R.ain1);
	pi.function_down   = R.fn;
	pi.now_ms          = (uint32_t)(R.t_us / 1000u);
	pi.stem_song       = true;
#ifdef RCG_SSCR
	pi.playing         = !R.stopped;
#else
	pi.playing         = true;
#endif
	pi.song_frame      = master();         /* the audio thread's published playhead */
	pi.song_frames     = SONG_FRAMES;
	pi.frames_per_beat = FPB;
	vraw = st_ctl_pass_route(&p, &pi);

	/* stem_ctl_apply() */
	R.solo_seen |= R.co.track_mask;
	if (R.co.loop_enter || R.co.loop_resize) {
		loop_on(R.co.loop_start, R.co.loop_end);
	}
	if (R.co.loop_enter) {
		R.loop_enters++;
	}
	if (R.co.reverse_toggle) {
		C.reverse_req = (uint32_t)R.co.reverse_track + 1u;
		R.reverse_toggles++;
	}
	if (R.co.loop_exit) {
		loop_off();
		R.loop_exits++;
	}
	if (R.co.play_tap) {
		R.play_taps++;
	}
	if (R.co.fn_tap) {
		R.fn_taps++;
	}
	if (R.fxo.target_changed) {
		R.target_moves++;
	}

	/* st72: main.c publishes the gesture as one word, every pass. */
	if (R.so.engaged)    R.scr_engages++;
	if (R.so.released)   R.scr_releases++;
	if (R.so.turned)     R.scr_turns++;
	if (R.so.scrub_edge) R.scr_scrubs++;
	if (R.so.conflict)   R.scr_conflicts++;
	if (R.so.raw_fwd_edge)  R.scr_raw[0]++;
	if (R.so.raw_back_edge) R.scr_raw[1]++;
	if (R.so.deb_fwd_edge)  R.scr_deb[0]++;
	if (R.so.deb_back_edge) R.scr_deb[1]++;
	if (R.so.stroke_fwd)    R.scr_strokes[0]++;
	if (R.so.stroke_back)   R.scr_strokes[1]++;
#ifndef SCG_CMD_NOT_PUBLISHED
	C.scr_cmd = st_scr_cmd(&R.so);
#endif

#ifdef RCG_SSCR
	/* st77: main.c services the fader gesture after the pass, from the one
	 * reading the power service took, and publishes it as one word. What
	 * goes back the other way is WHICH fader the next pass reads. */
	{
		st_sscr_in_t qi;

		memset(&qi, 0, sizeof(qi));
		qi.function_down = R.fn;
		qi.stem_song     = true;
		qi.playing       = !R.stopped;
#ifdef SSG_NOT_BLOCKED   /* mutation: nothing else has the hand, ever */
		qi.blocked       = false;
#else
		qi.blocked       = R.so.session || st_vol_decode(R.ain1) != VOL_NONE ||
				   st_ladder_mask(&R.fxlad) != 0u || st_ladder_play(&R.fxlad) ||
				   R.fxo.function_consumed || R.co.function_consumed;
#endif
		for (unsigned k = 0; k < NS; k++) {
			if (S[k].reverse) {
				qi.reversed_mask |= (uint8_t)(1u << k);
			}
		}
		qi.fader_raw     = R.fn_raw;
		qi.fader_idx     = R.fn_idx;
		qi.now_ms        = pi.now_ms;
		st_sscr_ctl_service(&R.sscr, &qi, &R.sso);
		if (R.sso.session && !R.sso.engaged && !R.sso.switched) {
			R.session_passes++;
			if (R.fn_raw >= 0 && (int)R.fn_idx == (int)R.sso.stem) {
				R.owner_reads++;
			}
		}
		if (R.sso.engaged)  R.sscr_engages++;
		if (R.sso.released) R.sscr_releases++;
		if (R.sso.switched) R.sscr_switches++;
#ifndef SSG_NO_STEER     /* mutation: the round-robin is left alone */
		if (R.sso.next_fader != ST_SSCR_NONE) {
			R.fader_rr = (uint8_t)R.sso.next_fader;
		}
#endif
		C.sscr_cmd = st_sscr_cmd(&R.sso);
	}
#endif

	fn_branch = R.fn && !R.co.function_consumed;
	/* main.c's FUNCTION branch sleeps 8 ms under a scratch session and on
	 * its idle tail (FUNCTION alone over a playing stem song), 25 ms on
	 * its other paths (st72). */
	fn_fast = fn_branch && (R.so.session ||
#ifdef RCG_SSCR
				R.sso.session ||
#endif
				(R.ain0 < 110 && vraw == VOL_NONE && !R.fxo.function_consumed));
	if (!fn_branch) {
		/* the rocker: a fresh commit of a rocker band is one semitone */
		(void)st_vol_route_master(&R.vr, vraw, st_vol_decode(R.ain1) == VOL_NONE,
					  R.fxo.vol_minus_fire, R.fxo.vol_plus_fire,
					  R.co.vol_consumed, (int64_t)(R.t_us / 1000u));
		if (R.vr.vcommit != R.vr.vbefore) {
			if (R.vr.vcommit == VOL_TEMPO_UP) {
				R.half++;
				R.pitch_clicks++;
				set_rate(rate_for_half(R.half));
			} else if (R.vr.vcommit == VOL_TEMPO_DOWN) {
				R.half--;
				R.pitch_clicks++;
				set_rate(rate_for_half(R.half));
			}
		}
#ifdef RCG_SSCR
		/* main.c: faders -> per-track volume, ONE a pass, and only on a
		 * pass the FUNCTION branch did not end. st77: a stem that was
		 * scratched keeps its volume until its fader comes back to it. */
		{
			const unsigned fi = R.vol_fi;
			const int fv = rig_fader_read(fi);

			if (fv >= 0) {
				uint32_t q = (uint32_t)fv * 256u / 3700u;

				if (q > 256u) {
					q = 256u;
				}
#ifdef SSG_NO_TAKEOVER   /* mutation: the fader sets the volume the moment FUNCTION is up */
				R.sscr.hold_mask = 0u;
#endif
				if (st_sscr_vol_allow(&R.sscr, fi, (int32_t)q, (int32_t)R.vol_q8[fi])) {
					R.vol_q8[fi] = (uint16_t)q;
				}
			}
			R.pub_idx = (uint8_t)fi;
			R.pub_raw = fv;
			R.vol_fi = (uint8_t)((fi + 1u) & 3u);
		}
#endif
	}
#ifdef RCG_SSCR
	/* (A pass whose FUNCTION press the loop CONSUMED is not the FUNCTION
	 * branch's: it falls through to the ordinary poll as well, in st76 as
	 * here. Counted apart; st77 neither made that nor changed it.) */
	R.passes++;
	if (!(R.fn && R.co.function_consumed) &&
	    R.fader_reads - reads0 > R.fader_reads_pass_max) {
		R.fader_reads_pass_max = R.fader_reads - reads0;
	}
#endif
	R.next_pass_us += (fn_branch && !fn_fast) ? 25000u : 8000u;
}

/* Audio and control, interleaved in time. */
static void run_ms(uint32_t ms)
{
	const uint64_t end = R.t_us + (uint64_t)ms * 1000u;

	while (R.t_us < end) {
		while (R.next_pass_us <= R.t_us) {
			control_pass();
		}
		step(1u);
		R.t_us += BLOCK_US;
	}
}

static void fx_chord(void)
{
	R.ain1 = A_BOTH;
	run_ms(160u);
	R.ain1 = A_IDLE;
	run_ms(200u);
}

static void trk_tap(unsigned k)
{
	R.ain0 = T_BTN[k];
	run_ms(100u);
	R.ain0 = T_IDLE;
	run_ms(100u);
}

static void reverse_gesture(unsigned k)
{
	R.fn = true;
	run_ms(80u);
	trk_tap(k);
	trk_tap(k);
	R.fn = false;
	run_ms(160u);
}

static void latch_gesture(unsigned k)
{
	R.fn = true;
	run_ms(80u);
	trk_tap(k);
	R.fn = false;
	run_ms(160u);
}

static unsigned n_reversed(void)
{
	unsigned k, n = 0;

	for (k = 0; k < NS; k++) {
		n += S[k].reverse ? 1u : 0u;
	}
	return n;
}

static bool forward_stems_together(void)
{
	uint32_t k;

	for (k = 0; k < NS; k++) {
		if (!S[k].reverse && S[k].song_frame != master()) {
			return false;
		}
	}
	return true;
}

#ifndef RCG_NO_MAIN
static void case_reverse_in_fx_mode(int half)
{
	char what[64];
	uint32_t p0, guard;
	uint32_t rev0;

	snprintf(what, sizeof(what), "FX mode, pitch %+d", half);
	CASE(what);
	rig_init(half);
	run_ms(1600u);

	/* ---- FX mode, an effect held, no loop ---- */
	fx_chord();
	CHECK(R.fxo.fx_open, "%s: setup -- the overlay is open", what);
	latch_gesture(0u);
	CHECK(R.fxo.latch_mask == 0x1u && n_reversed() == 0u,
	      "%s: setup -- the filter is latched, nothing is reversed", what);

	/* an effect HELD, the ordinary way: it must not solo its stem */
	R.ain0 = T_BTN[3];
	run_ms(300u);
	CHECK((R.fxo.momentary_mask & 0x8u) != 0u && R.solo_seen == 0u,
	      "%s: Track 4 held is the stutter (0x%x) and not a solo (0x%x)", what,
	      R.fxo.momentary_mask, R.solo_seen);
	R.ain0 = T_IDLE;
	run_ms(160u);

	/* ---- ENGAGE: FUNCTION + Track 3 twice ---- */
	rev0 = O.rev_checked;
	reverse_gesture(2u);
	CHECK(S[2].reverse, "%s: the AUDIO ENGINE's stem 3 head is not reversed (toggles "
	      "requested: %d)", what, R.reverse_toggles);
	CHECK(n_reversed() == 1u, "%s: %u heads are reversed, want exactly one", what,
	      n_reversed());
	p0 = S[2].song_frame;
	run_ms(640u);
	CHECK(S[2].song_frame < p0, "%s: the reversed head's cursor did not move backwards "
	      "(%u -> %u)", what, (unsigned)p0, (unsigned)S[2].song_frame);
	CHECK(master() > p0, "%s: the master did not keep going forward", what);
	CHECK(O.rev_checked - rev0 > 20000u,
	      "%s: only %u reversed samples were rendered and checked against the tape", what,
	      (unsigned)(O.rev_checked - rev0));
	CHECK(forward_stems_together(), "%s: the three forward stems separated", what);
	CHECK(R.fxo.latch_mask == 0x1u,
	      "%s: the reverse gesture changed the latches (0x%x) -- it toggled the effect "
	      "on that button", what, R.fxo.latch_mask);
	check_invariants(what);

	/* ---- A LATCH ON THE SAME BUTTON does not disturb the reverse ---- */
	latch_gesture(2u);
	CHECK(R.fxo.latch_mask == 0x5u && S[2].reverse,
	      "%s: one tap of Track 3 latched its effect (0x%x) and left stem 3 reversed (%d)",
	      what, R.fxo.latch_mask, (int)S[2].reverse);

	/* ---- SWITCH to stem 1, which is the master ---- */
	reverse_gesture(0u);
	CHECK(S[0].reverse && !S[2].reverse, "%s: the switch to stem 1 did not take", what);
	CHECK(S[2].song_frame == master(),
	      "%s: the outgoing stem rejoined at %u, the master is at %u", what,
	      (unsigned)S[2].song_frame, (unsigned)master());
	run_ms(430u);
	CHECK(forward_stems_together(), "%s: forward stems apart after the switch", what);
	check_invariants(what);

	/* ---- RELEASE ---- */
	reverse_gesture(0u);
	CHECK(n_reversed() == 0u, "%s: the release did not take (%u reversed)", what,
	      n_reversed());
	CHECK(S[0].song_frame == S[1].song_frame && S[1].song_frame == S[2].song_frame &&
	      S[2].song_frame == S[3].song_frame,
	      "%s: after release the four heads are at %u %u %u %u", what,
	      (unsigned)S[0].song_frame, (unsigned)S[1].song_frame, (unsigned)S[2].song_frame,
	      (unsigned)S[3].song_frame);
	{
		/* the shared lane re-engages: integer AND fractional alignment */
		const uint32_t indep0 = O.h_indep;

		run_ms(1070u);
		CHECK(O.h_indep - indep0 <= 2u,
		      "%s: %u per-lane runs after the release -- the rejoined stem is not on "
		      "the master's fraction", what, (unsigned)(O.h_indep - indep0));
	}
	check_invariants(what);
	check_all_audible(what);

	/* ---- INSIDE A LOOP MADE WITH THE BUTTONS, overlay still open ---- */
	R.ain0 = T_PLAY;
	run_ms(700u);
	R.fn = true;
	run_ms(120u);
	R.fn = false;
	run_ms(80u);
	R.ain0 = T_IDLE;
	run_ms(200u);
	CHECK(R.loop_enters == 1 && C.loop_active && R.co.loop_latched,
	      "%s: PLAY held + FUNCTION latched a loop with the overlay open", what);
	guard = 0u;
	while (D.wraps < 2u && guard++ < 4000u) {
		run_ms(8u);
	}
	CHECK(D.wraps >= 2u, "%s: the loop never wrapped", what);

	reverse_gesture(1u);
	CHECK(S[1].reverse && n_reversed() == 1u, "%s: in the loop, stem 2 did not reverse", what);
	guard = 0u;
	while (D.rev_wraps < 2u && guard++ < 8000u) {
		run_ms(8u);
	}
	CHECK(D.rev_wraps >= 2u, "%s: the reversed stem never wrapped inside the loop", what);
	CHECK(S[1].song_frame >= C.lp_lo && S[1].song_frame < C.lp_hi,
	      "%s: the reversed stem, at %u, left the loop [%u, %u)", what,
	      (unsigned)S[1].song_frame, (unsigned)C.lp_lo, (unsigned)C.lp_hi);
	CHECK(C.loop_active && R.loop_exits == 0, "%s: the reverse gesture released the loop",
	      what);
	check_invariants(what);

	reverse_gesture(1u);
	CHECK(n_reversed() == 0u && S[1].song_frame == master() && master() >= C.lp_lo &&
	      master() < C.lp_hi,
	      "%s: release inside the loop did not rejoin the loop's master", what);
	run_ms(1600u);
	check_invariants(what);

	/* PLAY releases the loop; the latches are still there */
	R.ain0 = T_PLAY;
	run_ms(160u);
	R.ain0 = T_IDLE;
	run_ms(300u);
	CHECK(!C.loop_active && R.loop_exits == 1, "%s: PLAY did not release the loop", what);
	CHECK(R.fxo.latch_mask == 0x5u && R.fxo.fx_open,
	      "%s: releasing the loop changed the FX state (latch 0x%x, open %d)", what,
	      R.fxo.latch_mask, (int)R.fxo.fx_open);
	run_ms(800u);
	check_invariants(what);
	check_all_audible(what);

	/* ---- AND WITH THE OVERLAY SHUT, latches still sounding ---- */
	fx_chord();
	CHECK(!R.fxo.fx_open && R.fxo.active_mask == 0x5u,
	      "%s: the overlay shut and both latches kept (0x%x)", what, R.fxo.active_mask);
	reverse_gesture(3u);
	CHECK(S[3].reverse && n_reversed() == 1u, "%s: overlay shut: stem 4 did not reverse",
	      what);
	run_ms(430u);
	check_invariants(what);
	reverse_gesture(3u);
	CHECK(n_reversed() == 0u && S[3].song_frame == master(),
	      "%s: overlay shut: the release did not rejoin the master", what);
	CHECK(R.fxo.latch_mask == 0x5u, "%s: and the latches are as they were (0x%x)", what,
	      R.fxo.latch_mask);
	run_ms(800u);
	check_invariants(what);
	check_all_audible(what);

	CHECK(R.solo_seen == 0u,
	      "%s: a button soloed its stem (0x%x) -- a tap of a reverse gesture, or a held "
	      "effect, reached the mixer's solo", what, R.solo_seen);
	CHECK(R.play_taps == 0, "%s: the transport was toggled %d time(s)", what, R.play_taps);
	CHECK(R.half == half, "%s: the pitch moved to %+d", what, R.half);
}

/* Pitch changed with the rocker WHILE a stem is reversed and the overlay is
 * open: the reversed lane and the forward ones all follow, and the release
 * rejoins on the fraction at the new rate. */
static void case_pitch_moved_while_reversed(void)
{
	const char *what = "rocker during a reverse, FX mode";
	int i;

	CASE(what);
	rig_init(0);
	run_ms(1600u);
	fx_chord();
	reverse_gesture(3u);
	CHECK(S[3].reverse, "%s: setup -- stem 4 reversed", what);
	for (i = 0; i < 2; i++) {
		R.ain1 = A_RUP;
		run_ms(80u);
		R.ain1 = A_IDLE;
		run_ms(200u);
	}
	CHECK(R.half == 2 && C.rate_q16 == rate_for_half(2),
	      "%s: two rocker clicks are +2 semitones (%+d)", what, R.half);
	{
		const uint32_t p0 = S[3].song_frame;
		const uint32_t rev0 = O.rev_checked;

		run_ms(640u);
		CHECK(S[3].reverse && S[3].song_frame < p0 && O.rev_checked - rev0 > 20000u,
		      "%s: still reversed and rendering at the new pitch", what);
	}
	check_invariants(what);
	reverse_gesture(3u);
	CHECK(n_reversed() == 0u && S[3].song_frame == master(),
	      "%s: release at +2 did not rejoin the master", what);
	{
		const uint32_t indep0 = O.h_indep;

		run_ms(1070u);
		CHECK(O.h_indep - indep0 <= 2u,
		      "%s: %u per-lane runs after the release at +2", what,
		      (unsigned)(O.h_indep - indep0));
	}
	check_invariants(what);
	check_all_audible(what);
}

int main(void)
{
#ifdef TG_REJOIN_FRAC_ZERO
	rejoin_frac_zero = true;       /* test_transport_gate.c's own mutation switch */
#endif
	printf("== reverse from the buttons, in FX mode, in the rendered audio ==\n");
	case_reverse_in_fx_mode(0);
	case_reverse_in_fx_mode(2);
	case_reverse_in_fx_mode(-7);
	case_pitch_moved_while_reversed();

	printf("\n");
	if (g_failures != 0) {
		printf("REVERSE COMPOSITION GATE FAILED (%d cases, %d checks, %d failures)\n",
		       g_cases, g_checks, g_failures);
		return 1;
	}
	printf("REVERSE COMPOSITION GATE PASSED (%d cases, %d checks, 0 failures)\n", g_cases,
	       g_checks);
	printf("NOTE: the production control pass driving the production transport, against "
	       "MODELLED rails,\n      streamer and tape. Positions and rendered samples are "
	       "checked; nothing is heard.\n");
	return 0;
}
#endif /* !RCG_NO_MAIN */
