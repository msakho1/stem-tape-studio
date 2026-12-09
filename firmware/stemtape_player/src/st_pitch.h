/*
 * st_pitch.h -- song-level semitone control for Stem Tape, on the FWD/RWD
 * rocker, driving the SAME tape varispeed the Tape Looper has always used.
 *
 * ======================================================================
 * THIS IS AN ADAPTATION, NOT A NEW ENGINE. WHAT CAME FROM WHERE.
 * ======================================================================
 * The inherited Tape Looper (firmware/src/main.c) already has all of this
 * except the half-steps, and the parts reused here are named so the two
 * cannot quietly diverge:
 *
 *   THE GRID.  k_semi_q16[25] is 2^(k/12) in Q16 for k = -12..+12, i.e.
 *              round(65536 * 2^(k/12)). k_pitch_q16 below is the SAME
 *              formula at half the step, round(65536 * 2^(k/24)), so every
 *              whole semitone in this table is bit-identical to the Looper's
 *              entry for that semitone. A host test asserts that, entry by
 *              entry, so the two grids cannot drift apart.
 *
 *   THE MEANING OF THE NUMBER. In the Looper the Q16 value IS the playback
 *              speed (g_play_speed_q16), so pitch and time move together --
 *              tape varispeed. That is preserved exactly: this module returns
 *              a rate, the stem transport reads the tape at that rate, and the
 *              pitch follows because it is the same physical quantity. There
 *              is no time-stretching anywhere in this path and none was added.
 *
 *   THE DOUBLE-CLICK WINDOW. 350 ms, the Looper's own figure for "a second
 *              click in the same direction is one gesture, not two".
 *
 * WHAT IS DELIBERATELY DIFFERENT, and why, because "reuse" should not mean
 * copying a decision that does not transfer:
 *
 *   STEP SIZE. The Looper's rocker is a TEMPO control: a single click is
 *              1 BPM and only a double-click reaches for a semitone. Here the
 *              rocker is a PITCH control, so a single click is a half
 *              semitone and a double is a whole one. Same gesture vocabulary,
 *              different quantity, because the control means something
 *              different.
 *
 *   WHEN THE SINGLE COMMITS. The Looper fires the single click IMMEDIATELY
 *              and, if a second arrives, computes the semitone from the speed
 *              BEFORE the first so the click already applied is "absorbed,
 *              not compounded". That is right for tempo: zero latency, and a
 *              double-click SNAPS to an absolute grid point, so replacing the
 *              first click's effect is well defined.
 *
 *              It does not transfer to a CUMULATIVE control. Absorbing works
 *              because the Looper's double-click is absolute; here +0.5 then
 *              +1.0 are relative, and firing the single first would put the
 *              song briefly at +0.5 before landing on +1.0 -- an audible
 *              half-step blip on every double, which on a pitch control is
 *              exactly the artefact this is meant to avoid. So a single is
 *              HELD for the window and committed only if no second click
 *              arrives. The cost is that a single click is a window late; the
 *              benefit is that a double NEVER emits the single action at all,
 *              which is the requirement.
 *
 * ======================================================================
 * THE RANGE IS NOT SYMMETRIC, AND THE REASON IS THE eMMC
 * ======================================================================
 * Pitching DOWN is free -- slower playback reads less tape per second. The
 * floor is -12.0 semitones (0.5x), matching the Looper's own bottom.
 *
 * Pitching UP is bounded by READ THROUGHPUT, not by the pitch maths, and the
 * bound is derived from st_latency.h's own measured figures rather than
 * chosen:
 *
 *     one sector holds        ST_LAT_SECTOR_US   = 7083 us of audio
 *     a typical read costs    ST_LAT_READ_TYP_US = 5073 us
 *     so sustained playback needs 7083/5073 = 1.396x at the absolute limit
 *     with st_latency.h's own ST_LAT_MARGIN_PCT (15%): 1.187x
 *
 * Read-ahead depth does not change this. Depth absorbs a single worst-case
 * read; it cannot cover a sustained deficit, because if the average read
 * cannot keep up then no depth is enough -- the ring simply drains more
 * slowly. Above that rate the stream starves, and this file's own history
 * records what starvation sounds like: stored songs playing "slow and
 * crushed".
 *
 * +2.5 semitones (1.1554x) is the last half-step under the margined limit;
 * +3.0 would be 1.1892x, over it. So the range is -12.0 .. +2.5, and the
 * ceiling is a THROUGHPUT constant that moves if the read path ever gets
 * faster -- not a musical judgement.
 */

#ifndef STEMTAPE_PLAYER_PITCH_H_
#define STEMTAPE_PLAYER_PITCH_H_

#include <stdbool.h>
#include <stdint.h>

/* Q16 unity, the same fixed point the Looper's speed and the stem
 * transport's rate both use. */
#define ST_PITCH_ONE 65536u

/*
 * THE STATE IS COUNTED IN HALF SEMITONES, so the value is an integer and the
 * grid is exact. One step is 50 cents; +1 is +0.5 semitones, -3 is -1.5.
 *
 * Deliberately not a fixed-point "semitones" value: half-steps are the
 * smallest thing the control can produce, so counting them makes every
 * reachable state exactly representable and makes accumulation exact. The
 * brief's "do not round the internal pitch state to integers" is about not
 * losing the half-step -- which counting halves is the strongest form of.
 */
#define ST_PITCH_MIN_HALF (-24)   /* -12.0 semitones, 0.5x -- the Looper's floor */
#define ST_PITCH_MAX_HALF (5)     /* +2.5 semitones, 1.1554x -- see the header */

#define ST_PITCH_SINGLE_HALF 1    /* one rocker click  = 0.5 semitone */
#define ST_PITCH_DOUBLE_HALF 2    /* a double-click    = 1.0 semitone */

/* The Looper's own double-click window, reused verbatim. */
#define ST_PITCH_DOUBLE_MS 350u

/*
 * ======================================================================
 * SLOW PLAYBACK: A SECOND, INDEPENDENT FACTOR
 * ======================================================================
 * The FX+PLAY toggle drops the transport to half speed. It is a MULTIPLIER
 * over the rocker's semitone setting, never a replacement for it:
 *
 *     effective rate = 2^(semitones/12) * slow_multiplier
 *
 * so a song the player has pitched to +2 semitones slows RELATIVE TO +2, and
 * turning slow off returns to +2 rather than to 1.0x. Nothing here writes the
 * semitone value, which is why changing the rocker while slow is engaged
 * behaves correctly with no special case: the product simply follows, and
 * exiting slow lands on whatever the player has since chosen.
 *
 * THE RATIO IS NOT INVENTED. src/machine/surface.ts implements this same
 * toggle for the companion -- `const rate = Math.abs(next.speed - 0.5) <
 * 1e-6 ? 1 : 0.5` -- so the stock value is exactly HALF SPEED, one octave
 * down, and that is what is used here rather than something chosen by ear.
 *
 * ONE DIFFERENCE FROM THE COMPANION, deliberate: it OVERWRITES its speed
 * field (`next = { ...next, speed: rate }`), so engaging half speed there
 * discards any varispeed the player had set and leaving it snaps to 1.0x.
 * Layering instead of overwriting is what keeps the two controls independent.
 */

/* Half speed, in the same Q16 as everything else. From surface.ts. */
#define ST_PITCH_SLOW_Q16 (ST_PITCH_ONE / 2u)

/*
 * How long the transport takes to glide between normal and slow, in ms.
 *
 * NOT the tape-start/stop inertia, which is a different feature with its own
 * much longer, shaped envelope (st_inertia.h: 350 ms up, 600 ms down). This is
 * a speed TOGGLE, and the brief is explicit that it should not become a
 * transport start.
 *
 * It also is not zero, and that IS a departure from the rocker's semitone
 * steps, which land instantly and are documented as click-free because the
 * read cursor stays continuous. The same argument still holds here -- an
 * instant change would not click either -- but half speed is a WHOLE OCTAVE,
 * where the rocker's smallest step is a twelfth of one. An octave arriving in
 * a single block is a lurch even when it is not a click, so it is glided;
 * 120 ms is short enough to read as a switch rather than as a tape spinning
 * down.
 */
#define ST_PITCH_SLOW_GLIDE_MS 120u

/*
 * Move `cur_q16` one step toward normal (ST_PITCH_ONE) or slow
 * (ST_PITCH_SLOW_Q16), covering the whole distance in ST_PITCH_SLOW_GLIDE_MS
 * however many steps that takes. Linear in rate and deterministic: it ARRIVES
 * at the target rather than approaching it asymptotically, so there is no
 * residue to threshold away and no "nearly slow" state to reason about.
 *
 * Pure, and advanced in FRAMES from the audio clock, so the glide cannot drift
 * against the audio it is bending. The caller owns `cur_q16`; there is no
 * hidden state, which is what lets the audio thread run this without sharing
 * anything mutable with the control thread but a single boolean.
 */
uint32_t st_pitch_slow_glide(uint32_t cur_q16, bool want_slow, uint32_t frames,
			      uint32_t sample_rate);

typedef enum {
	ST_PITCH_ACT_NONE = 0,
	ST_PITCH_ACT_SINGLE_UP,
	ST_PITCH_ACT_SINGLE_DOWN,
	ST_PITCH_ACT_DOUBLE_UP,
	ST_PITCH_ACT_DOUBLE_DOWN,
} st_pitch_action_t;

typedef struct {
	int16_t  half;        /* the song's pitch, in half semitones */
	int8_t   pend_dir;    /* 0 none; +1/-1 a click waiting out its window */
	uint32_t pend_ms;     /* when that click arrived */
	uint32_t ovr;         /* st84: see "A SONG ALREADY OFF ITS OWN TEMPO" below.
			       * Zero -- always, until a transition has been
			       * completed -- means `half` is the whole state. */
} st_pitch_t;

/*
 * ======================================================================
 * st84: A SONG ALREADY OFF ITS OWN TEMPO
 * ======================================================================
 * A stem-based transition (st_mash.h) brings a song in at the outgoing
 * song's tempo: it is played at the performer's rate TIMES a fixed
 * multiplier, and after the transition it goes on being played that way.
 * st83 left the pitch control where it was -- a half-semitone index into the
 * table, bounded at +2.5 -- and applied the multiplier underneath it. So a
 * song matched 4 semitones down could be taken further down and no higher
 * than -1.5: the ceiling was being applied to the performer's rate, when
 * what the tape is read at, and what the performer hears, is the product.
 *
 * THE PITCH IS THE SONG'S EFFECTIVE RATE AGAINST ITS OWN TEMPO. The grid,
 * the range (-12 .. +2.5 semitones) and the two step sizes are all stated
 * in that. A song that arrives off the grid -- matched 3.83 semitones down,
 * say -- starts there, and the first step in either direction lands on the
 * grid point next to it:
 *
 *     -3.83  up: -3.5, -3.0, ... 0.0 (its own tempo, exactly), ... +2.5
 *     -3.83  down: -4.0, -4.5, ... -12.0
 *     a double click is one further grid point than a single
 *
 * `ctx` says what the song is already multiplied by (mul_q16), and the
 * largest multiplier of any song on the mixer (mul_max_q16: with a
 * transition in progress the ceiling binds on the faster of the two).
 *
 * HOW THE RESULT IS HELD. When nothing else is using the multiplier (no
 * transition in progress: `fold`), a step states the song's rate outright --
 * the table's entry, exactly, so a song stepped back to its own tempo is at
 * exactly 1.0 and takes the bit-identical unity path -- and counts a "fold":
 * the audio thread, which owns the multiplier, sets it back to one in the
 * same block it first reads the new rate. With a transition in progress the
 * multipliers must stay, so the step is the performer's rate that puts the
 * song on the grid point: table / multiplier.
 *
 * `ovr` is that statement in ONE WORD, because the audio thread must never
 * see a new rate with an old fold count: bits 0..23 the performer's rate
 * (0 = none, use `half`), bits 24..31 the fold count. The control thread
 * writes it; the audio thread reads it once a block.
 *
 * WITH EVERY MULTIPLIER AT ONE AND NO OVERRIDE this is st82, to the bit:
 * st_pitch_click()/st_pitch_tick() are these functions with no context.
 */
#define ST_PITCH_OVR_RATE_MASK  0x00FFFFFFu
#define ST_PITCH_OVR_FOLD_SHIFT 24
/* A rate this close to a grid point is on it: Q16 rounding of the product,
 * a tenth of a cent. */
#define ST_PITCH_GRID_TOL 4u

typedef struct {
	uint32_t mul_q16;       /* the song being pitched: its speed against its own tempo */
	uint32_t mul_max_q16;   /* the largest multiplier on the mixer */
	bool     fold;          /* nothing else needs the multiplier: fold it into the pitch */
} st_pitch_ctx_t;

st_pitch_action_t st_pitch_click_x(st_pitch_t *p, int dir, uint32_t now_ms,
				   const st_pitch_ctx_t *ctx);
st_pitch_action_t st_pitch_tick_x(st_pitch_t *p, uint32_t now_ms, const st_pitch_ctx_t *ctx);

/* How many times a step has stated the song's rate outright. The audio
 * thread sets the song's multiplier back to one when this moves. */
static inline uint32_t st_pitch_fold_seq(const st_pitch_t *p)
{
	return p->ovr >> ST_PITCH_OVR_FOLD_SHIFT;
}

/* The song's effective rate against its own tempo: what the pitch IS. */
uint32_t st_pitch_song_q16(const st_pitch_t *p, uint32_t mul_q16);

/* Zeroes the pitch and drops any pending click. */
void st_pitch_reset(st_pitch_t *p);

/*
 * ONE FRESH ROCKER CLICK, `dir` being +1 for up and -1 for down. Call this on
 * the press EDGE only -- a held rocker is not a stream of clicks.
 *
 * Returns the action committed by THIS call, which is
 *   ST_PITCH_ACT_NONE       the click is being held pending its window
 *   ST_PITCH_ACT_DOUBLE_*   it completed a double, and the pending single
 *                           was discarded without ever being applied
 *   ST_PITCH_ACT_SINGLE_*   a pending click in the OTHER direction expired
 *                           early because this one reversed it
 */
st_pitch_action_t st_pitch_click(st_pitch_t *p, int dir, uint32_t now_ms);

/*
 * Call every control pass. Commits a pending single once ST_PITCH_DOUBLE_MS
 * has passed with no second click. This is the only place a single is ever
 * applied, which is what makes "a double never also fires the single" a
 * structural property rather than a timing coincidence.
 */
st_pitch_action_t st_pitch_tick(st_pitch_t *p, uint32_t now_ms);

/*
 * The playback rate for the current pitch, Q16. This is a SPEED: the stem
 * transport advances the playhead at it, so time and pitch move together.
 */
uint32_t st_pitch_ratio_q16(const st_pitch_t *p);

/*
 * THE FASTEST THE TAPE MAY BE READ, Q16: the rate at ST_PITCH_MAX_HALF, which
 * this file's header derives from what the eMMC read path sustains. It is a
 * THROUGHPUT ceiling, so anything else that sets the transport's speed --
 * st72's master scratch and its scrub -- is bounded by this same number
 * rather than by one of its own (st_scratch.h).
 */
uint32_t st_pitch_ceiling_q16(void);

/*
 * THE PRODUCT: the transport rate the two controls ask for together, which is
 * the whole of "slow layers over the varispeed".
 *
 * It lives here rather than at the call site precisely so it can be host
 * tested. Written out at the caller it would be an untestable uint64 multiply
 * inside a 48 kHz block function -- and the brief's two hardest requirements,
 * "do not overwrite the underlying user semitone value" and "do not restore a
 * stale value from before slow mode", are properties of exactly this
 * expression. Both hold STRUCTURALLY here rather than by discipline: `p` is
 * const, so engaging slow cannot write the semitone state, and there is
 * nowhere for a stale copy to live because nothing is copied. Leaving slow is
 * not a restore at all, it is this same product with slow_q16 back at one.
 *
 * `slow_q16` is the GLIDE'S CURRENT POSITION, not a boolean, so a part-way
 * glide scales the pitched rate exactly as the two endpoints do and the
 * transition needs no separate blend path.
 *
 * The product cannot overflow: both factors are bounded well inside 32 bits
 * and the arithmetic is done in 64.
 */
static inline uint32_t st_pitch_effective_q16(const st_pitch_t *p,
					       uint32_t slow_q16)
{
	return (uint32_t)(((uint64_t)st_pitch_ratio_q16(p) * slow_q16) >> 16);
}

/* Cents, for diagnostics and display. +1 half-step == +50 cents exactly. */
static inline int st_pitch_cents(const st_pitch_t *p)
{
	return (int)p->half * 50;
}

/* True when the pitch is exactly nominal, so the caller can take its
 * bit-identical 1:1 path. */
static inline bool st_pitch_is_unity(const st_pitch_t *p)
{
	/* st84: by the rate, not the index -- the two agree whenever `half` is
	 * the whole state, and a rate stated outright has no index to ask. */
	return st_pitch_ratio_q16(p) == ST_PITCH_ONE;
}

#endif /* STEMTAPE_PLAYER_PITCH_H_ */
