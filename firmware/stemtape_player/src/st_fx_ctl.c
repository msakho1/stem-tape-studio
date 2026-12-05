/*
 * st_fx_ctl.c — see st_fx_ctl.h.
 */

#include "st_fx_ctl.h"

#include <string.h>

/* Stutter -> Filter -> Distortion -> Echo, as button-order indices. */
const uint8_t st_fx_signal_order[ST_FX_COUNT] = {
	ST_FX_STUTTER, ST_FX_FILTER, ST_FX_DIRT, ST_FX_ECHO,
};

void st_fx_ctl_reset(st_fx_ctl_t *s)
{
	memset(s, 0, sizeof(*s));
	/* st74: the rack's home is the MASTER. A stem is somewhere the player
	 * sends it. */
	s->scope = ST_FX_SCOPE_GLOBAL;
	s->chord = ST_FX_CHORD_IDLE;
	s->macro[ST_FX_FILTER] = ST_FX_MACRO_DEFAULT_FILTER;
	s->macro[ST_FX_ECHO]   = ST_FX_MACRO_DEFAULT_ECHO;
	s->macro[ST_FX_DIRT]   = ST_FX_MACRO_DEFAULT_DIRT;
	s->macro[ST_FX_STUTTER] = ST_FX_MACRO_DEFAULT_STUTTER;
}

/* Wrap-safe elapsed time. */
static uint32_t since(uint32_t now, uint32_t then)
{
	return now - then;
}

/*
 * THE CHORD. Returns nothing; it drives s->chord and writes the consumption
 * and fire flags into `out`.
 *
 * WHY A SINGLE VOLUME PRESS IS WITHHELD. On a device with a real scan loop
 * there is no way to know whether a press is a lone volume step or the first
 * half of a chord until either the second button arrives or the window
 * expires. Dispatching immediately and "taking it back" would emit an audible
 * volume step before every FX entry. So the press is held for at most
 * ST_FX_CHORD_ARRIVAL_MS and then dispatched -- which is exactly why that
 * constant is 120 and not 400.
 */
static void chord_service(st_fx_ctl_t *s, const st_fx_in_t *in, st_fx_out_t *out)
{
	const bool m = in->vol_minus_down;
	const bool p = in->vol_plus_down;
	const bool m_edge = m && !s->prev_minus;
	const bool p_edge = p && !s->prev_plus;
	const bool any = m || p;
	const bool both = m && p;

	switch (s->chord) {
	case ST_FX_CHORD_IDLE:
		if (both) {
			/* Both seen in the SAME scan: arrival is zero. */
			s->first_down_ms = in->now_ms;
			s->second_down_ms = in->now_ms;
			s->first_was_minus = true;
			s->chord_fn = in->function_down;
			s->chord = ST_FX_CHORD_ARMED;
		} else if (m_edge || p_edge) {
			s->first_down_ms = in->now_ms;
			s->first_was_minus = m_edge;
			/* FUNCTION AT CHORD BEGIN, not at release: whether this
			 * FUNCTION press is the chord's (and so nobody else's)
			 * is settled when the chord starts. (Until st74 it
			 * also chose the scope the overlay opened in; the
			 * overlay opens on the master now, either way.) */
			s->chord_fn = in->function_down;
			s->chord = ST_FX_CHORD_ONE_DOWN;
		}
		break;

	case ST_FX_CHORD_ONE_DOWN:
		if (both) {
			if (since(in->now_ms, s->first_down_ms) <= ST_FX_CHORD_ARRIVAL_MS) {
				s->second_down_ms = in->now_ms;
				s->chord = ST_FX_CHORD_ARMED;
			} else {
				/* Arrival too wide: not a chord. Both buttons
				 * behave as ordinary presses. */
				s->chord = ST_FX_CHORD_SINGLE;
			}
		} else if (!any) {
			/* Released inside the window: an ordinary short tap. */
			if (s->first_was_minus) out->vol_minus_fire = true;
			else                    out->vol_plus_fire = true;
			s->chord = ST_FX_CHORD_IDLE;
		} else if (since(in->now_ms, s->first_down_ms) > ST_FX_CHORD_ARRIVAL_MS) {
			/* Window expired with one button down: dispatch it now,
			 * once, and stop withholding. */
			if (s->first_was_minus) out->vol_minus_fire = true;
			else                    out->vol_plus_fire = true;
			s->chord = ST_FX_CHORD_SINGLE;
		}
		break;

	case ST_FX_CHORD_SINGLE:
		/* A second button arriving now is its own ordinary press. */
		if (m_edge) out->vol_minus_fire = true;
		if (p_edge) out->vol_plus_fire = true;
		if (!any) {
			s->chord = ST_FX_CHORD_IDLE;
		}
		break;

	case ST_FX_CHORD_ARMED: {
		uint32_t overlap = since(in->now_ms, s->second_down_ms);

		if (overlap >= ST_FX_CHORD_PAIRING_MS) {
			out->pairing = true;
			s->chord = ST_FX_CHORD_WAIT_RELEASE;
			break;
		}
		if (both) {
			break;   /* still held, still deciding */
		}
		/* FIRST RELEASE resolves the chord. */
		if (overlap < ST_FX_CHORD_RELEASE_MS) {
			if (s->open) {
				s->open = false;
				out->closed = true;
#ifndef ST_FX_CTL_NO_EXIT_ACK
				/* st75: and say so, as the opening was said */
				out->exit_ack = true;
#endif
				/* Latches and scope are NOT cleared: latched
				 * effects keep sounding in the rack's last
				 * scope, and reopening restores them. */
			} else {
				s->open = true;
				/* st74: FX MODE OPENS ON THE MASTER.
				 *
				 * Until st74 it opened on a stem (or on the
				 * master if FUNCTION was down at the chord) and
				 * on whichever stem had been the target before
				 * -- so what an effect was about to land on
				 * depended on history the player could not see.
				 *
				 * THE ONE EXCEPTION IS A LATCHED EFFECT. It is
				 * still sounding, on the target it was latched
				 * on, and has been all the while the overlay
				 * was shut (see the close branch above). Moving
				 * the rack to the master here would move that
				 * effect onto the whole mix, audibly, as a side
				 * effect of opening a menu. So with a latch
				 * standing the target is left exactly where it
				 * is, and the acknowledgement says where that
				 * is. With nothing latched -- the ordinary case
				 * -- the target is the master.
				 *
				 * Opening engages nothing: no latch or momentary
				 * bit is written here. */
				if (s->latch == 0u) {
					s->scope = ST_FX_SCOPE_GLOBAL;
				}
				out->opened = true;
				out->target_ack = true;
			}
		} else {
			out->ambiguous = true;   /* 600..2000 ms band */
		}
		s->chord = ST_FX_CHORD_WAIT_RELEASE;
		break;
	}

	case ST_FX_CHORD_WAIT_RELEASE:
		/* Exactly one resolution per chord. Nothing fires again -- not a
		 * re-press, not contact bounce -- until BOTH buttons have been
		 * seen up. */
		if (!any) {
			s->chord = ST_FX_CHORD_IDLE;
		}
		break;
	}

	/* A Volume button that is down while the chord machine is STILL DECIDING
	 * is claimed, so no master-volume step leaks out of a gesture that might
	 * yet turn out to be the overlay chord.
	 *
	 * SINGLE IS NOT SUCH A STATE, and excluding it is a bug fix, not a
	 * relaxation. SINGLE means the arrival window has already expired with
	 * one button down: the chord has been RULED OUT and this is an ordinary
	 * volume press. Consuming it here left master volume permanently dead on
	 * hardware -- every press was swallowed, the level stayed at the 45/256
	 * power-on default (about 18%), and the device just sounded quiet.
	 *
	 * The vol_*_fire flags were meant to be how an ordinary press escapes,
	 * but a one-pass pulse cannot survive main.c's 3-pass volume debounce
	 * and would lose hold-to-repeat entirely. Releasing the rail instead
	 * lets the existing, proven volume path see the press exactly as it did
	 * before this overlay existed, debounce and repeat included. The cost is
	 * that master volume responds one arrival window (120 ms) after the
	 * press, which is inherent to putting a chord gesture on these buttons.
	 *
	 * target_service() below re-asserts consumption for the FUNCTION+Volume
	 * stem walk, which IS the overlay's press to keep. */
	if (s->chord != ST_FX_CHORD_IDLE && s->chord != ST_FX_CHORD_SINGLE) {
		if (m) out->vol_minus_consumed = true;
		if (p) out->vol_plus_consumed = true;
	}
	if (s->chord == ST_FX_CHORD_ARMED || s->chord == ST_FX_CHORD_WAIT_RELEASE) {
		if (s->chord_fn) {
			out->function_consumed = true;
		}
	}
}

/*
 * THE TARGET (st74): the master, or one stem. Two routes:
 *
 *   FUNCTION + a Track HELD          COMMITTED AT THE THRESHOLD, with the
 *                                    button still down (st74). Decided by the
 *                                    dispatcher (st_ctl.h, fn_hold), the one
 *                                    detector that knows the press was not a
 *                                    latch tap or half of a reverse, and
 *                                    reported once per hold.
 *                                      - a stem that is not the target:
 *                                        that stem, directly -- from the
 *                                        master or from another stem;
 *                                      - the stem that IS the target:
 *                                        back to the master.
 *                                    Works whether or not a loop is running.
 *   FUNCTION + one Volume            the next / previous place round the ring
 *                                    MASTER, 1, 2, 3, 4, while no loop is
 *                                    running (fired once the chord window has
 *                                    ruled out a two-volume chord, so it can
 *                                    never be confused with overlay entry).
 *                                    One press = one place. (st74: the master
 *                                    is on the ring. It has to be -- FX mode
 *                                    opens there, and a walk that only existed
 *                                    between stems could no longer start.)
 *
 * EVERY CHANGE IS ACKNOWLEDGED (target_ack) on the pass it is made: this is
 * the only place the target is visible, now that the side row is the song's
 * again (st_led_mvp.h).
 *
 * WHAT A CHANGE DOES TO THE SOUND. There is one rack. Changing the target
 * moves its insert point and nothing else: no latch or momentary bit is
 * written, no state is cleared, nothing is copied -- so no effect can be
 * duplicated, a latch survives the move, and an echo already in the delay
 * line goes on ringing out from the new insert point.
 *
 * st70's third route, FUNCTION + rocker, is gone: that gesture is the hand
 * on the tape now, and it means that everywhere.
 */
static void target_walk(st_fx_ctl_t *s, st_fx_out_t *out, bool up)
{
	/* the ring, as one number: 0 = master, 1..4 = stem 0..3 */
	uint8_t at = (s->scope == ST_FX_SCOPE_GLOBAL) ? 0u : (uint8_t)(s->target_stem + 1u);

	at = (uint8_t)((at + (up ? 1u : ST_FX_STEM_COUNT)) % (ST_FX_STEM_COUNT + 1u));
	if (at == 0u) {
		s->scope = ST_FX_SCOPE_GLOBAL;
	} else {
		s->scope = ST_FX_SCOPE_STEM;
		s->target_stem = (uint8_t)(at - 1u);
	}
	out->target_changed = true;
	out->target_ack = true;
}

static void target_service(st_fx_ctl_t *s, const st_fx_in_t *in, st_fx_out_t *out)
{
	const bool here = s->open && in->function_down;

	/* st72/st74: A HELD FUNCTION + TRACK NAMES THE TARGET. The verdict is
	 * the dispatcher's, issued on the previous pass with the button down;
	 * it is acted on whatever the buttons are doing by now. */
	if (s->open && (in->fn_hold_mask & 0xFu) != 0u) {
		uint8_t k = 0u;

		while (((in->fn_hold_mask >> k) & 1u) == 0u) {
			k++;
		}
		if (s->scope == ST_FX_SCOPE_STEM && s->target_stem == k) {
			/* the stem it is already on: home */
			s->scope = ST_FX_SCOPE_GLOBAL;
		} else {
			s->scope = ST_FX_SCOPE_STEM;
			s->target_stem = k;
		}
		out->target_changed = true;
		out->target_ack = true;
	}

	if (!here) {
		return;
	}
	/* st69: WHILE A LOOP IS RUNNING, FUNCTION + Volume IS THE LOOP'S.
	 *
	 * It is the only gesture that resizes a latched loop, and it is also
	 * this walk. st68 let both happen: a quick tap walked the target and
	 * left the loop alone, a press held past the chord window walked the
	 * target AND resized the loop -- one press, two actions. The loop
	 * wins, for the reason st68 gave Volume to the loop in the first place
	 * (st_vol_route.h): its modifier is held, so the press is its.
	 * Returning before the fire flags are touched is what hands the tap on
	 * to st_vol_route_loop_tap(). The target is then named with a held
	 * FUNCTION + Track, above. */
	if (in->loop_owns_volume) {
		return;
	}
	if (!out->vol_minus_fire && !out->vol_plus_fire) {
		return;
	}
	/* The volume press belongs to the overlay, not to master volume. */
	target_walk(s, out, out->vol_plus_fire);
	out->vol_minus_fire = false;
	out->vol_plus_fire = false;
	out->vol_minus_consumed = in->vol_minus_down;
	out->vol_plus_consumed = in->vol_plus_down;
	out->function_consumed = true;
}

/*
 * st69: THE PARAMETER GESTURE. An effect's button held, a Volume button
 * pressed, FUNCTION up.
 *
 * It rides on the chord machine's own decision rather than making a second
 * one: the step fires on vol_*_fire, which is the pass the two-button chord
 * was ruled out, so a parameter press can never be the first half of an
 * overlay toggle and an overlay toggle can never move a parameter.
 *
 * From that pass until Volume is released the press is OWNED here. That is
 * what stops it leaking: chord_service() stops claiming a press once it is
 * SINGLE so that ordinary master volume keeps its debounce and its repeat --
 * and a parameter press held for half a second would otherwise be read by
 * that same path as a master-volume hold.
 *
 * `held` is the mask the bank service kept on the previous pass, which is
 * the one that survives PLAY. A loop modifier outranks it: PLAY or FUNCTION
 * down with a loop running means the press is a resize.
 */
static void macro_step(st_fx_ctl_t *s, st_fx_out_t *out, uint8_t held, int dir)
{
	uint8_t e;

	for (e = 0; e < ST_FX_COUNT; e++) {
		if ((held & ST_FX_BIT(e)) == 0u) {
			continue;
		}
		if (dir > 0 && s->macro[e] < ST_FX_MACRO_MAX) {
			s->macro[e]++;
			out->macro_stepped |= ST_FX_BIT(e);
		} else if (dir < 0 && s->macro[e] > 0u) {
			s->macro[e]--;
			out->macro_stepped |= ST_FX_BIT(e);
		}
	}
}

static void param_service(st_fx_ctl_t *s, const st_fx_in_t *in, st_fx_out_t *out)
{
	/* st70: only buttons held AS EFFECTS. A press that began under FUNCTION
	 * is a latch or a reverse tap, not a hand on an effect. */
	const uint8_t held = s->open ? (uint8_t)(s->prev_track & ~s->fn_press) : 0u;
	const bool m = in->vol_minus_down;
	const bool p = in->vol_plus_down;
	const bool mine = held != 0u && !in->function_down && !in->loop_owns_volume;

	if (!m && !p) {
		s->param_hold = false;
	}

	if (s->param_hold) {
		/* Still this gesture's press, whatever else has changed: an
		 * effect button lifted first must not turn the rest of the
		 * hold into a master-volume repeat. */
		out->vol_minus_fire = false;
		out->vol_plus_fire = false;
		out->vol_minus_consumed = m;
		out->vol_plus_consumed = p;
		out->param_owned = true;

		if (mine && (m != p) && ((s->param_dir > 0) == p) &&
		    since(in->now_ms, s->param_down_ms) >= ST_FX_PARAM_HOLD_MS &&
		    since(in->now_ms, s->param_last_ms) >= ST_FX_PARAM_REPEAT_MS) {
			macro_step(s, out, held, s->param_dir);
			s->param_last_ms = in->now_ms;
		}
		return;
	}

	if (!mine || (!out->vol_minus_fire && !out->vol_plus_fire)) {
		return;
	}

	s->param_dir = out->vol_plus_fire ? 1 : -1;
	macro_step(s, out, held, s->param_dir);
	/* A tap fires on its release, with the rail already idle: one step
	 * and nothing to hold. A press fires when the window expires with the
	 * button still down, and is held from here. */
	s->param_hold = m || p;
	s->param_down_ms = s->first_down_ms;
	s->param_last_ms = in->now_ms;
	out->vol_minus_fire = false;
	out->vol_plus_fire = false;
	out->vol_minus_consumed = m;
	out->vol_plus_consumed = p;
	out->param_owned = true;
}

/*
 * MOMENTARY AND LATCH.
 *
 *   FUNCTION held, ONE tap of a Track       -> latch toggle (st70: decided by
 *                                              the dispatcher, which also
 *                                              knows a double tap is reverse).
 *   Track down with FUNCTION up             -> momentary on until release.
 *
 * The two are independent bits and `active = momentary | latch`, which is what
 * makes a momentary hold of an already-latched effect harmless: releasing the
 * button clears only the momentary bit.
 */
static void bank_service(st_fx_ctl_t *s, const st_fx_in_t *in, st_fx_out_t *out,
			 uint8_t track_down)
{
	uint8_t e;

	if (!s->open) {
		/* Closing the overlay ends momentary sound but keeps latches. */
		s->momentary = 0u;
		s->fn_press = 0u;
		return;
	}

	/* st70: THE LATCH, on the dispatcher's word. A single FUNCTION-held tap
	 * of a Track resolved on the previous pass: toggle that effect, and
	 * only that one. */
	s->latch ^= (uint8_t)(in->fn_tap_mask & 0xFu);

	for (e = 0; e < ST_FX_COUNT; e++) {
		const uint8_t bit = ST_FX_BIT(e);
		const bool now_down = (track_down & bit) != 0u;
		const bool was_down = (s->prev_track & bit) != 0u;

		if (now_down && !was_down) {
			if (in->function_down) {
				/* st70: NOT A LATCH YET, AND NOT AN EFFECT. This
				 * press may be a latch (one tap) or half of a
				 * reverse (two); the dispatcher decides and
				 * reports back. Until st70 the latch toggled
				 * here, on the edge -- so a reverse double-tap
				 * in FX mode toggled an effect on and off, or
				 * on, and reversed nothing. */
				s->fn_press |= bit;
				out->function_consumed = true;
			} else {
				s->momentary |= bit;
			}
			out->track_consumed |= bit;
		} else if (!now_down && was_down) {
			s->momentary &= (uint8_t)~bit;
			s->fn_press &= (uint8_t)~bit;
			out->track_consumed |= bit;
		} else if (now_down) {
			/* Held: keep claiming it so no Track solo/chord handler
			 * sees a button the overlay owns. */
			out->track_consumed |= bit;
		}
	}
}

void st_fx_ctl_service(st_fx_ctl_t *s, const st_fx_in_t *in, st_fx_out_t *out)
{
	/* st69: AN EFFECT HELD WHEN PLAY GOES DOWN STAYS HELD.
	 *
	 * PLAY sits at the top of the ladder the Track buttons share, so the
	 * moment it is pressed the Track mask reads 0 -- with the finger still
	 * on the effect. Read literally, that released every momentary effect
	 * on each PLAY press and re-engaged it on PLAY's release: releasing a
	 * latched loop (a PLAY press) or starting one dropped the effect out
	 * for exactly as long as PLAY was down.
	 *
	 * The state under PLAY is unknowable, so the last thing that WAS known
	 * is kept. When PLAY lifts the rail shows the truth again -- the same
	 * mask if the finger never moved, idle if it left -- and the ordinary
	 * edges below take it from there. The one thing this cannot do is
	 * START an effect while PLAY is held; no decode of this rail can. */
	const uint8_t track_down = in->track_hidden ? s->prev_track : in->track_down;
	uint8_t e;

	memset(out, 0, sizeof(*out));

	chord_service(s, in, out);
	param_service(s, in, out);
	target_service(s, in, out);
	bank_service(s, in, out, track_down);

	out->fx_open = s->open;
	out->scope = s->scope;
	out->target_stem = s->target_stem;
	out->momentary_mask = s->momentary;
	out->latch_mask = s->latch;
	out->active_mask = (uint8_t)(s->momentary | s->latch);

	s->prev_minus = in->vol_minus_down;
	s->prev_plus = in->vol_plus_down;
	for (e = 0; e < ST_FX_COUNT; e++) {
		out->macro[e] = s->macro[e];
	}

	s->prev_function = in->function_down;
	s->prev_track = track_down;
}
