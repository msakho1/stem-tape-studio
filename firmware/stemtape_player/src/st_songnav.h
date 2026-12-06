/*
 * st_songnav.h -- song navigation from the front panel (st78).
 *
 *   FUNCTION + VOL+            next song
 *   FUNCTION + VOL-            restart this song
 *   FUNCTION + VOL- again,     previous song -- and each further VOL- inside
 *     within the window        the window goes back one more
 *
 * Three small pure pieces, each of which main.c calls and a host test links:
 *
 *   st_fnvol_owner()   WHO OWNS FUNCTION + VOLUME right now. Exactly one of
 *                      the loop, the FX overlay, or this. Navigation is the
 *                      one that is left when the other two do not want it.
 *   st_nav_press()     WHAT A PRESS MEANS, including the restart/previous
 *                      window. Works on the TARGET position, not the song
 *                      that happens to be loaded, so five quick presses are
 *                      five songs however long a load takes.
 *   st_nav_audio_*()   THE AUDIO THREAD'S HALF of a change: one block ramped
 *                      to silence, then silence until the new song is in.
 *
 * ONE ACTION PER PRESS IS NOT DECIDED HERE, and deliberately. A Volume press
 * reaches st_nav_press() as one of the FX overlay's `fire` edges
 * (st_fx_ctl.c, chord_service()): exactly one per discrete press, on release
 * for a tap and at the end of the 120 ms chord window for a hold, never for
 * the two-button chord, and never again while the button stays down. It is
 * the same edge loop resizing and the FX target walk are driven by, so the
 * three FUNCTION + Volume gestures feel alike and none of them repeats.
 *
 * Nothing here knows about FUNCTION's other job. power_hold_service() runs
 * above all of this on its own clock; a Volume press resets that clock
 * because it is another control down, exactly as it always has.
 */
#ifndef STEMTAPE_PLAYER_ST_SONGNAV_H_
#define STEMTAPE_PLAYER_ST_SONGNAV_H_

#include <stdbool.h>
#include <stdint.h>

/* How long after a restart (or a previous) a further FUNCTION + VOL- still
 * means "the song before". Measured from the accepted press. */
#define ST_NAV_BACK_WINDOW_MS  2000u

/* ---- ownership -------------------------------------------------------- */

typedef enum {
	ST_FNVOL_LOOP = 0,   /* an active loop: FUNCTION + VOL resizes it */
	ST_FNVOL_FX,         /* FX overlay open, no loop: walks the FX target */
	ST_FNVOL_NAV,        /* neither: song navigation */
} st_fnvol_owner_t;

/* A latched effect with the overlay CLOSED is not the overlay being open,
 * and does not take the gesture: only fx_open does. */
static inline st_fnvol_owner_t st_fnvol_owner(bool loop_active, bool fx_open)
{
	if (loop_active) {
		return ST_FNVOL_LOOP;
	}
	if (fx_open) {
		return ST_FNVOL_FX;
	}
	return ST_FNVOL_NAV;
}

/* ---- the gesture ------------------------------------------------------ */

typedef enum {
	ST_NAV_NONE = 0,
	ST_NAV_NEXT,
	ST_NAV_PREV,
	ST_NAV_RESTART,
	ST_NAV_EMPTY,        /* there is no song to go to */
} st_nav_action_t;

typedef struct {
	bool     window_open;   /* the next VOL- inside the window goes back */
	uint32_t window_t0_ms;  /* when the press that opened/refreshed it landed */
} st_nav_t;

static inline void st_nav_reset(st_nav_t *n)
{
	n->window_open = false;
	n->window_t0_ms = 0u;
}

/* Another mode has the controls: whatever "previous" was pending is gone. */
static inline void st_nav_cancel(st_nav_t *n)
{
	n->window_open = false;
}

/*
 * One press. `dir` is +1 (VOL+) or -1 (VOL-); `pos` is the current
 * TARGET playlist position and `count` the number of songs. *new_pos is
 * where the target goes (== pos for a restart, and for anything on a
 * one-song playlist).
 *
 *   VOL+   always the next song; forward from the last wraps to the first.
 *          It also closes the window: the VOL- after a "next" restarts the
 *          song just arrived at, it does not go back past it.
 *   VOL-   inside the window: the previous song (backward from the first
 *          wraps to the last), and the window starts again from now.
 *          Outside it: restart, and the window opens.
 */
static inline st_nav_action_t st_nav_press(st_nav_t *n, int dir, uint32_t now_ms, uint32_t pos,
					    uint32_t count, uint32_t *new_pos)
{
	*new_pos = pos;
	if (count == 0u) {
		n->window_open = false;
		return ST_NAV_EMPTY;
	}
	if (pos >= count) {
		pos = 0u;
		*new_pos = 0u;
	}
	if (dir > 0) {
		n->window_open = false;
		*new_pos = (pos + 1u) % count;
		return ST_NAV_NEXT;
	}
	if (n->window_open && (uint32_t)(now_ms - n->window_t0_ms) <= ST_NAV_BACK_WINDOW_MS) {
		n->window_t0_ms = now_ms;
		*new_pos = (pos + count - 1u) % count;
		return ST_NAV_PREV;
	}
	n->window_open = true;
	n->window_t0_ms = now_ms;
	return ST_NAV_RESTART;
}

/* ---- the audio thread's half ----------------------------------------- */

typedef enum {
	ST_NAV_AUDIO_RUN = 0,  /* no change pending: render as usual */
	ST_NAV_AUDIO_FADE,     /* render this block, then ramp it to silence */
	ST_NAV_AUDIO_SILENT,   /* touch no stem buffer; emit silence */
} st_nav_audio_step_t;

typedef struct {
	uint8_t faded;         /* the fade block has been emitted for this hold */
} st_nav_audio_t;

/*
 * Once per audio block. `hold` is the streamer's request that the stem
 * engine stand down for a song change; `sounding` is whether the stem
 * engine would render this block (a song selected and the reel turning).
 *
 * The first held block that would have sounded is rendered and faded -- the
 * anti-click. Every held block after it is SILENT, and so is the first if
 * nothing was sounding: a stopped transport has nothing to fade.
 */
static inline st_nav_audio_step_t st_nav_audio_step(st_nav_audio_t *a, bool hold, bool sounding)
{
	if (!hold) {
		a->faded = 0u;
		return ST_NAV_AUDIO_RUN;
	}
	if (sounding && a->faded == 0u) {
		a->faded = 1u;
		return ST_NAV_AUDIO_FADE;
	}
	a->faded = 1u;
	return ST_NAV_AUDIO_SILENT;
}

/* Linear ramp of one interleaved-stereo block from unity to zero. The last
 * frame is exactly zero, so the silence that follows meets it without a
 * step. */
static inline void st_nav_fade_out(int16_t *s, uint32_t frames)
{
	uint32_t f;

	for (f = 0; f < frames; f++) {
		const int32_t g = (int32_t)(frames - 1u - f);   /* frames-1 .. 0 */
		const int32_t d = (int32_t)(frames - 1u);

		if (d == 0) {
			s[0] = 0;
			s[1] = 0;
			return;
		}
		s[2u * f]      = (int16_t)(((int32_t)s[2u * f] * g) / d);
		s[2u * f + 1u] = (int16_t)(((int32_t)s[2u * f + 1u] * g) / d);
	}
}

#endif /* STEMTAPE_PLAYER_ST_SONGNAV_H_ */
