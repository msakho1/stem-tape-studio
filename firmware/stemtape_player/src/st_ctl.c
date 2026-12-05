/*
 * st_ctl.c — see st_ctl.h for the arbitration order, the ownership rule and
 * the timing budgets. PURE: no Zephyr, no ADC, no clock, no allocation.
 */

#include <string.h>

#include "st_ctl.h"

void st_ctl_reset(st_ctl_t *c)
{
	memset(c, 0, sizeof(*c));
	st_ladder_reset(&c->ladder);
	st_loop_reset(&c->loop);      /* THE one-bar cold-boot default lives here */
	c->vol_cand    = 0;
	c->vol_settled = 0;
	/* -1, not 0: 0 is track 1, and memset would otherwise leave a phantom
	 * first tap on it at cold boot. */
	c->rev_tap_trk = -1;
	c->seeded      = true;
}

/* VOLUME debounce -> a single press EDGE. main.c's rocker is on its own
 * ladder and is read once per pass; three agreeing reads commit it, and an
 * edge is reported only on the transition away from "none", so a held button
 * steps the division exactly once. */
static int8_t vol_edge(st_ctl_t *c, int8_t dir)
{
	int8_t before = c->vol_settled;

	if (dir == c->vol_cand) {
		if (c->vol_cand_n < ST_CTL_VOL_SETTLE) {
			c->vol_cand_n++;
		}
	} else {
		c->vol_cand   = dir;
		c->vol_cand_n = 1u;
	}
	if (c->vol_cand_n >= ST_CTL_VOL_SETTLE) {
		c->vol_settled = c->vol_cand;
	}
	if (c->vol_settled != before && c->vol_settled != 0) {
		return c->vol_settled;
	}
	return 0;
}

static void publish_levels(const st_ctl_t *c, st_ctl_out_t *out)
{
	out->loop_active  = st_loop_active(&c->loop);
	out->loop_latched = (c->loop.state == ST_LOOP_LATCHED);
	out->loop_start   = c->loop.start_frame;
	out->loop_end     = c->loop.end_frame;
	out->loop_resume  = st_loop_resume_frame(&c->loop);

	/* WHAT MUST BE RESIDENT, and from when. Between the ARM and the ENTER
	 * it is the CANDIDATE's two ends; once the loop is running it is the
	 * live window's. Both are published as frames, not sectors: main.c owns
	 * the sector geometry and this module owns none of it.
	 *
	 * The entry end is the seek-back target -- up to a whole hold's worth
	 * of song behind the playhead, so it is certainly not resident and
	 * certainly must be fetched during the hold. It is also every forward
	 * wrap's destination.
	 *
	 * The exit end is end_frame itself -- the first frame of ordinary
	 * playback after the loop, and exactly where the exit seek lands. An
	 * exit can happen on the very next pass after entry, so neither region
	 * can be left until the release. */
	if (st_loop_active(&c->loop)) {
		out->pin_valid       = true;
		out->pin_entry_frame = c->loop.start_frame;
		out->pin_exit_frame  = c->loop.end_frame;
	} else if (st_loop_armed(&c->loop)) {
		out->pin_valid       = true;
		out->pin_entry_frame = st_loop_cand_start(&c->loop);
		out->pin_exit_frame  = st_loop_cand_end(&c->loop);
	} else {
		out->pin_valid = false;
	}
}

void st_ctl_service(st_ctl_t *c, const st_ctl_in_t *in, st_ctl_out_t *out)
{
	st_loop_in_t li;
	st_loop_action_t la;
	int8_t ve;
	bool play_now, play_edge_down, play_edge_up;

	memset(out, 0, sizeof(*out));

	/* NOT OURS. With no stem song selected the inherited Tape Looper owns
	 * the whole surface, exactly as it always has. Nothing is published and
	 * nothing is consumed -- but the ladder is still fed, so that selecting
	 * a song mid-hold cannot inherit a stale settled state. */
	st_ladder_update(&c->ladder, in->ladder_raw);
	if (!in->stem_song) {
		c->play_prev      = false;
		c->play_hold_spent = false;
		c->play_fn_chord  = false;
		c->fn_consumed    = false;
		c->trk_prev       = 0u;
		c->rev_tap_trk    = -1;
		c->rev_fn_held    = false;
		c->fn_hold_done   = false;
		c->fn_hold_was    = false;
		st_loop_reset_gesture_edges(&c->loop);
		publish_levels(c, out);
		out->track_mask = 0u;
		return;
	}

	/* ---- ONE classification, TWO consumers, no second interpretation --
	 * The mask published here is the same object the mixer solos with and
	 * the same object the LED path lights. There is no second decode of
	 * this rail while a stem song is selected. */
	out->track_mask = st_ladder_mask(&c->ladder);
	/* Bits another owner has claimed -- the FX overlay, whose Track buttons
	 * are effects -- are dropped HERE, after the decode, so they cannot
	 * solo. PLAY is deliberately NOT affected: it shares this rail, and
	 * suppressing it along with the Track bits is what made looping
	 * impossible while an effect was held. */
	out->track_mask &= (uint8_t)~in->track_consumed_mask;

	/* ---- FUNCTION + DOUBLE-TAP TRACK: per-track reverse ---------------
	 * Edges come from the settled ladder mask, one pass against the next.
	 *
	 * st70: FROM THE WHOLE MASK, NOT THE ONE THE MIXER SOLOS WITH. Until
	 * st70 this read out->track_mask, from which the FX overlay's claimed
	 * buttons have just been removed -- and with the overlay open it
	 * claims every Track button. So in FX mode this detector never saw a
	 * tap, reverse could not be engaged, released or switched there, and
	 * FUNCTION + Track toggled an effect's latch instead (that latch is
	 * the light that flashed). The overlay's claim is about SOLO: a held
	 * effect must not solo its stem. It was never a reason to hide the
	 * button from a FUNCTION gesture, which an effect press is not --
	 * rev_fn_held below already requires FUNCTION for the whole press.
	 *
	 * ONE TRACK AT A TIME, physically: the ladder classifies a chord as a
	 * chord, so two Track bits rising together is not two taps -- it is a
	 * mask this gesture ignores, because a reverse toggle names exactly
	 * one track.
	 */
	{
		const uint8_t trk = st_ladder_mask(&c->ladder);
		const uint8_t down_edges = (uint8_t)(trk & ~c->trk_prev);
		const uint8_t up_edges   = (uint8_t)(c->trk_prev & ~trk);

		/* FUNCTION must be held for the WHOLE press. Set on the down
		 * edge, cleared the moment FUNCTION is seen up while the button
		 * is still down -- see st_ctl_t's own note on why neither edge
		 * alone is enough. */
		if (down_edges != 0u) {
			c->rev_fn_held = in->function_down;
			c->fn_trk_down_ms = in->now_ms;
		} else if (trk != 0u && !in->function_down) {
			c->rev_fn_held = false;
		}

		/* st74: THE HOLD IS DECIDED AT ITS THRESHOLD, WITH THE BUTTON
		 * STILL DOWN. st72 and st73 decided it on the release -- so the
		 * target changed, and the lights answered, only after the player
		 * had let go, having held for some unknown time past 600 ms with
		 * nothing to say the press had been taken (the st73 hardware
		 * report). The verdict is issued on the first pass the press is
		 * ST_CTL_FN_HOLD_MS old: one Track, FUNCTION down for all of it,
		 * FX mode.
		 *
		 * ONCE PER HOLD. fn_hold_done is set here and cleared only when
		 * every Track button is up, so nothing a player can do without
		 * letting go -- holding on for ten seconds, rolling a second
		 * finger across another Track and off again -- commits twice.
		 * And the release of a press that has been a hold is NOTHING:
		 * not a tap, not half of a reverse (below). */
		c->fn_hold_was = c->fn_hold_done;
		if (trk == 0u) {
			c->fn_hold_done = false;
		} else if (!c->fn_hold_done && c->rev_fn_held && in->function_down &&
			   in->fn_tap_resolves_on_release &&
			   (trk & (uint8_t)(trk - 1u)) == 0u &&
			   (uint32_t)(in->now_ms - c->fn_trk_down_ms) >= ST_CTL_FN_HOLD_MS) {
			uint8_t k = 0u;

			while (((trk >> k) & 1u) == 0u) {
				k++;
			}
#ifdef ST_CTL_HOLD_ON_RELEASE            /* st73's timing; mutation testing only */
			(void)k;
#else
			out->fn_hold       = true;
			out->fn_hold_track = k;
#endif
			c->fn_hold_done    = true;
		}

		/* st70: A TRACK PRESSED UNDER FUNCTION IS A GESTURE, NOT A SOLO.
		 * Until st70 each tap of a reverse double-tap also soloed its
		 * stem for as long as the button was down -- the other three
		 * stems cut out twice on the way into every reverse. The press
		 * is marked on its down edge and stays marked until the button
		 * is released, so lifting FUNCTION first cannot turn the rest
		 * of it into a solo either. */
		if (in->function_down) {
			c->fn_trk |= down_edges;
		}
		c->fn_trk &= trk;
		out->track_mask &= (uint8_t)~c->fn_trk;

		if (up_edges != 0u && c->rev_fn_held) {
			/* Exactly one bit, or it is a chord and not a tap. */
			const bool single = (up_edges & (uint8_t)(up_edges - 1u)) == 0u;

			if (single) {
				uint8_t k = 0u;

				while (((up_edges >> k) & 1u) == 0u) {
					k++;
				}
				if (c->fn_hold_was ||
				    (in->fn_tap_resolves_on_release &&
				     (uint32_t)(in->now_ms - c->fn_trk_down_ms) >=
				     ST_CTL_FN_HOLD_MS)) {
					/* st72: A HOLD, NOT A TAP -- FX mode only.
					 * It named this stem as the FX target and
					 * is nothing else: no latch, and not the
					 * first or second half of a reverse. A
					 * first tap already pending from an
					 * EARLIER press is left exactly as it is;
					 * it resolves on its own clock.
					 *
					 * st74: and the naming has ALREADY
					 * HAPPENED, at the threshold, above. The
					 * release reports nothing at all. (The
					 * elapsed test is kept beside the flag:
					 * a press this long is not a tap even if
					 * the verdict was withheld -- a second
					 * Track under it, say.) */
#ifdef ST_CTL_HOLD_ON_RELEASE            /* st73's timing; mutation testing only */
					if (c->fn_hold_was) {
						out->fn_hold       = true;
						out->fn_hold_track = k;
					}
#endif
				} else
				if (c->rev_tap_trk == (int8_t)k &&
				    (in->now_ms - c->rev_tap_ms) <= ST_CTL_REVERSE_DBLTAP_MS) {
					/* THE SECOND TAP. Toggle, and clear the
					 * pending tap so a THIRD tap starts a
					 * fresh pair rather than immediately
					 * toggling back -- a triple-tap is one
					 * toggle and a new first tap, which is
					 * what a player rolling three fingers
					 * across the button actually means. */
					out->reverse_toggle = true;
					out->reverse_track  = k;
					c->rev_tap_trk      = -1;
					/* The FUNCTION press is spent: it named
					 * a reverse toggle and must not also
					 * reach the loop's own FN gestures. */
					c->fn_consumed = true;
				} else {
					/* A FIRST TAP. If one was already pending
					 * -- another button, or this one too long
					 * ago to pair -- that one is now known to
					 * have been a single tap, and is reported
					 * before this one takes its place. (st70:
					 * without this, Track 1 then Track 2 under
					 * one FUNCTION hold latched only the
					 * second.) */
					if (c->rev_tap_trk >= 0) {
						out->fn_tap = true;
						out->fn_tap_track = (uint8_t)c->rev_tap_trk;
					}
					c->rev_tap_trk = (int8_t)k;
					c->rev_tap_ms  = in->now_ms;
				}
			} else {
				c->rev_tap_trk = -1;
			}
			c->rev_fn_held = false;
		} else if (up_edges != 0u) {
			/* An UNMODIFIED tap. It is not part of this gesture, and
			 * it also invalidates a pending first tap: FUNCTION +
			 * tap, then a bare tap, is not a double-tap. */
			c->rev_tap_trk = -1;
			c->rev_fn_held = false;
		}

		/* The window is checked at the second tap rather than expired
		 * here on a timer, so this needs no per-pass work at all -- and
		 * a first tap left pending forever is harmless, because the
		 * elapsed test is what rejects it. */
		/* st70: THE SECOND TAP NEVER CAME. A pending first tap that has
		 * outlived the double-tap window is a single FUNCTION + Track
		 * tap, and is reported once. It used to be left pending for
		 * ever, which was harmless while nothing wanted to know; the FX
		 * overlay's latch now does. With fn_tap_resolves_on_release it
		 * also resolves when FUNCTION is let go with the button up. */
		if (!out->fn_tap && c->rev_tap_trk >= 0 && trk == 0u &&
		    ((in->now_ms - c->rev_tap_ms) > ST_CTL_REVERSE_DBLTAP_MS ||
		     (in->fn_tap_resolves_on_release && !in->function_down))) {
			out->fn_tap       = true;
			out->fn_tap_track = (uint8_t)c->rev_tap_trk;
			c->rev_tap_trk    = -1;
		}

		c->trk_prev = trk;
	}

	/* ---- PLAY edges, from that same classification ------------------- */
	play_now       = st_ladder_play(&c->ladder);
	play_edge_down = play_now && !c->play_prev;
	play_edge_up   = !play_now && c->play_prev;

	if (play_edge_down) {
		c->play_down_ms    = in->now_ms;
		c->play_hold_spent = false;
		c->play_fn_chord   = false;
	}

	/*
	 * THE CHORD LATCH. Set the moment FUNCTION and PLAY are down together,
	 * and held until PLAY is released.
	 *
	 * Tested on EVERY pass the button is down, not only at the press edge,
	 * so the gesture works in both finger orders: FUNCTION-then-PLAY and
	 * PLAY-then-FUNCTION. Only checking the press edge would leave the
	 * second order still toggling the transport, which is the same class
	 * of half-fix as testing at the release edge.
	 */
	if (play_now && in->function_down) {
		c->play_fn_chord = true;
	}

	/* ---- VOLUME, debounced to one edge per press --------------------- */
	ve = vol_edge(c, in->vol_dir);
	/* A withheld tap, handed over by st_vol_route.h, is the same edge a
	 * held press produces -- but only while the loop owns Volume, which
	 * is the only time it is handed over at all. */
	if (ve == 0 && in->vol_tap_dir != 0 && st_loop_active(&c->loop) &&
	    (play_now || in->function_down)) {
		ve = in->vol_tap_dir;
	}

	/* ---- the loop engine, with FUNCTION ACTUALLY VISIBLE --------------
	 * This is the whole point of calling st_ctl_service() above main.c's
	 * FUNCTION branch. In st15 the loop was ticked below it, and every
	 * path out of that branch is a `continue`, so function_down could
	 * never be anything but false and the latch was unreachable. */
	memset(&li, 0, sizeof(li));
	li.play_down       = play_now;
	li.play_held_ms    = play_now ? (uint32_t)(in->now_ms - c->play_down_ms) : 0u;
	li.function_down   = in->function_down;
	li.playing         = in->playing;
	li.song_frame      = in->song_frame;
	li.song_frames     = in->song_frames;
	li.frames_per_beat = in->frames_per_beat;
	li.vol_minus_edge  = (ve < 0);
	li.vol_plus_edge   = (ve > 0);

	la = st_loop_tick(&c->loop, &li);

	switch (la) {
	case ST_LOOP_ACT_ARM:
		out->loop_arm = true;
		break;
	case ST_LOOP_ACT_ENTER:
		out->loop_enter   = true;
		c->play_hold_spent = true;
		break;
	case ST_LOOP_ACT_RESIZE:
		out->loop_resize  = true;
		out->vol_consumed = true;
		break;
	case ST_LOOP_ACT_LATCH:
		out->loop_latch = true;
		/* CONSUME THE FUNCTION PRESS for the whole of its hold, so the
		 * inherited branch cannot also read it as a song change, a
		 * power-off countdown, a brightness step or a bank move. It is
		 * released when FUNCTION is. */
		c->fn_consumed = true;
		break;
	case ST_LOOP_ACT_EXIT:
		out->loop_exit     = true;
		c->play_hold_spent = true;    /* the exit press is not a tap */
		break;
	case ST_LOOP_ACT_NONE:
	default:
		break;
	}

	/* A resize is reported once, on the edge; but the VOLUME press that
	 * caused it must stay consumed for as long as it is physically down,
	 * or main.c's master-volume handler would take the same press on the
	 * following pass. */
	if (st_loop_active(&c->loop) && c->vol_settled != 0 &&
	    (play_now || in->function_down)) {
		out->vol_consumed = true;
	}
	out->vol_owned = st_loop_active(&c->loop) && (play_now || in->function_down);

	/* ---- the hold that produced nothing, said out loud ---------------
	 * A PLAY hold that crosses the threshold with no usable window is not
	 * a tap and must not toggle the transport -- but it must not be
	 * silent either. Reported once, on the pass the threshold expires. */
	if (play_now && !c->play_hold_spent && !st_loop_active(&c->loop) &&
	    li.play_held_ms >= ST_LOOP_HOLD_MS) {
		c->play_hold_spent = true;
		out->refused = (in->frames_per_beat == 0u) ? ST_CTL_REFUSE_NO_TEMPO
							   : ST_CTL_REFUSE_NO_ROOM;
	}

	/* ---- THE PLAY TAP, and the only place the transport toggles -------
	 * A press that never crossed the threshold and was never consumed by
	 * the loop is an ordinary play/stop. There is no second PLAY owner:
	 * the inherited 400 ms hold-to-restart is gated off entirely while a
	 * stem song is selected, so nothing competes for this press and no
	 * restart can fire underneath it. */
	if (play_edge_up) {
		/* ...and not one that FUNCTION qualified. A chorded press has
		 * already meant something else; letting it ALSO toggle the
		 * transport is the "one press, two actions" bug this whole
		 * block exists to prevent. */
		if (!c->play_hold_spent && !c->play_fn_chord) {
			out->play_tap = true;
		}
		c->play_hold_spent = false;
		/* play_fn_chord is deliberately NOT cleared here. It is read
		 * only on this edge, and the next press edge clears it before
		 * anything can read it again -- so a second clear would be a
		 * line no behaviour depends on. Mutation testing found exactly
		 * that: deleting it changed no result. The press-edge clear is
		 * the one that matters, and "a chord followed by a bare tap"
		 * in tests/test_ctl.c is what holds it. */
	}

	if (!in->function_down) {
		c->fn_consumed = false;
	}
	out->function_consumed = c->fn_consumed;

	c->play_prev = play_now;
	publish_levels(c, out);
}
