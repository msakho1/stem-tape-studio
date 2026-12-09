/*
 * st_mash.h -- STEM-BASED SONG TRANSITIONS (st83).
 *
 * ======================================================================
 * WHAT THIS IS
 * ======================================================================
 * Two songs on the four lanes of the mixer. The performer moves from the song
 * that is playing (the OUTGOING song) to the next one in the playlist (the
 * INCOMING song) one stem at a time -- drums, bass, instruments, vocals --
 * and may stop anywhere on the way, for as long as they like: two stems of
 * one song over two of the other is a place to stay, not a moment to pass
 * through.
 *
 * Nothing is stored for this and nothing extra is rendered. The device still
 * decodes four stereo stems, exactly four. What changes is WHICH SONG each of
 * the four is read from.
 *
 * ======================================================================
 * ONE CLOCK
 * ======================================================================
 * There is one transport and it belongs to one song at a time: the CLOCK
 * song, the song the master lane plays. Everything st_transport.h does -- the
 * loop, the seam, the wrap, the turn, the governor -- it does for the lanes
 * of the clock song, as it always has, and those lanes are locked together
 * frame for frame as they always were.
 *
 * A lane playing the OTHER song is FOREIGN (st_stream_t.foreign). It is not
 * free: where it stands is a FUNCTION of where the clock stands,
 *
 *     x_other = anchor_other + (x_clock - anchor_clock) * k
 *
 * with k the fixed ratio of the two tempos (st_mash_match()) and the anchors
 * a bar line of each song (st_mash_map_begin()). The foreign lane runs at the
 * clock's rate times that ratio, so it stays where the map says to within a
 * fraction of a frame, a small servo takes out the rounding, and whenever the
 * clock JUMPS -- a loop wrap, a seek, a turn -- st_mash_lane_converge() puts
 * the lane back on the map in the same block. So both songs keep their place
 * whichever of their stems can be heard, and a stem that returns to a song
 * returns to where that song has got to, never to where it left.
 *
 * WHY NOT TWO CLOCKS. Two transports are two loops, two seams, two governors
 * and a relationship between them that every one of the existing gestures
 * would have to respect separately. One clock and a map is one relationship,
 * stated once.
 *
 * ======================================================================
 * WHAT A STEM DOES ON THE WAY ACROSS
 * ======================================================================
 * The transition is a POSITION, 0..4 in Q8 (st_mash_env_step()). Each stem
 * owns one unit of it, in the order above. Through the first half of its
 * unit the stem's TRANSITION FILTER closes and then its gain falls to zero;
 * at the middle it is silent, and that is where its lane is pointed at the
 * other song (st_mash_switch_lane()); through the second half it opens again.
 * Backwards is the same thing backwards. A stem is never opened on a lane
 * whose audio has not arrived: it waits, silent, until the lane is resident.
 *
 * The filter and the gain here are this module's own. The performance FX rack
 * (st_fx.h) is not involved and none of its settings is read or written.
 *
 * ======================================================================
 * WHAT IS NOT HERE
 * ======================================================================
 * No key matching, no time-stretching: the incoming song is played faster or
 * slower by the tempo ratio, and its pitch moves with it, exactly as the
 * varispeed already does to one song. No beat tracking: the tempo and the
 * first downbeat are the two numbers the companion already stores per song.
 * If they are missing or the ratio is outside what the tape may be read at,
 * the transition is refused (st_mash_match()) and nothing changes.
 */
#ifndef STEMTAPE_PLAYER_ST_MASH_H_
#define STEMTAPE_PLAYER_ST_MASH_H_

#include <stdbool.h>
#include <stdint.h>

#include "st_transport.h"

#define ST_MASH_STEMS ST_XPORT_STEMS

#if defined(__GNUC__)
#define ST_MASH_INLINE static inline __attribute__((always_inline))
#else
#define ST_MASH_INLINE static inline
#endif

/* ------------------------------------------------------------------ */
/* THE ORDER                                                           */
/* ------------------------------------------------------------------ */

/* Drums, bass, instruments, vocals -- as lane numbers (st_v11_format.h:
 * vocal 0, drums 1, bass 2, instrument 3). */
#define ST_MASH_ORDER_INIT { 1u, 2u, 3u, 0u }
/* ...and its inverse: which step of the transition a lane is. */
#define ST_MASH_STEP_OF_INIT { 3u, 0u, 1u, 2u }

static inline uint32_t st_mash_step_of(uint32_t lane)
{
	static const uint8_t step_of[ST_MASH_STEMS] = ST_MASH_STEP_OF_INIT;

	return step_of[lane & 3u];
}

static inline uint32_t st_mash_lane_of(uint32_t step)
{
	static const uint8_t order[ST_MASH_STEMS] = ST_MASH_ORDER_INIT;

	return order[step & 3u];
}

/* ------------------------------------------------------------------ */
/* THE TWO SONGS AND THE RATIO BETWEEN THEM                            */
/* ------------------------------------------------------------------ */

typedef struct {
	uint32_t song_start_block;
	uint32_t song_block_count;
	uint32_t frames;
	uint32_t sector_count;
	uint32_t bpm_q8;
	uint32_t downbeat_frame;
	uint32_t pos;             /* its place in the playlist */
} st_mash_song_t;

typedef enum {
	ST_MASH_OK = 0,
	ST_MASH_NO_NEXT,          /* nothing to go to: one song, or no library */
	ST_MASH_NO_TEMPO,         /* one of the two has no usable tempo */
	ST_MASH_NO_DOWNBEAT,      /* ...or a downbeat that is not inside it */
	ST_MASH_OUT_OF_RANGE,     /* no ratio keeps both inside the envelope */
	ST_MASH_BUSY,             /* already in a transition, or not playing a song */
	ST_MASH_BAD_SONG,         /* the incoming song's geometry does not check out */
} st_mash_refusal_t;

/* A tempo outside this is not a tempo the companion's analysis produces; it
 * is a field that was never filled in or was filled in wrongly. */
#define ST_MASH_BPM_MIN_Q8 (40u * 256u)
#define ST_MASH_BPM_MAX_Q8 (300u * 256u)

/* THE ENVELOPE. A song is never played slower than half speed or faster
 * than the tape may be read (st_pitch_ceiling_q16(), handed in so this file
 * stays free of st_pitch.c). The floor is st_pitch.h's own. */
#define ST_MASH_MUL_MIN_Q16 (ST_RS_ONE / 2u)

typedef struct {
	uint32_t mul_q16;         /* the incoming song's speed, against its own tempo */
	uint32_t k_to_q28;        /* incoming frames per outgoing frame */
	uint32_t k_from_q28;      /* outgoing frames per incoming frame */
	int8_t   octave;          /* 0 matched; +1 incoming in double time; -1 half */
} st_mash_match_t;

static inline bool st_mash_tempo_ok(const st_mash_song_t *s)
{
	return s->bpm_q8 >= ST_MASH_BPM_MIN_Q8 && s->bpm_q8 <= ST_MASH_BPM_MAX_Q8;
}

/*
 * THE TEMPO MATCH. `mul_from_q16` is the speed the outgoing song is already
 * being played at against its own tempo (ST_RS_ONE unless an earlier
 * transition left it otherwise); the incoming song must then run at
 *
 *     mul_to = mul_from * bpm_from / bpm_to * 2^octave
 *
 * for its beats to land on the outgoing song's. Three octaves are tried --
 * matched, double time, half time -- and the one that leaves the incoming
 * song nearest its own speed wins, provided it is inside the envelope. If
 * none is, the transition is refused: nothing here ever asks the tape to be
 * read faster than it can be.
 */
static inline st_mash_refusal_t st_mash_match(const st_mash_song_t *from,
					       const st_mash_song_t *to,
					       uint32_t mul_from_q16, uint32_t ceil_q16,
					       st_mash_match_t *out)
{
	static const int8_t octaves[3] = { 0, 1, -1 };
	uint64_t best_dev = UINT64_MAX;
	uint32_t i;

	if (!st_mash_tempo_ok(from) || !st_mash_tempo_ok(to)) {
		return ST_MASH_NO_TEMPO;
	}
	if (from->downbeat_frame >= from->frames || to->downbeat_frame >= to->frames) {
		return ST_MASH_NO_DOWNBEAT;
	}
	for (i = 0u; i < 3u; i++) {
		const int o = octaves[i];
		const uint64_t num = ((uint64_t)mul_from_q16 * from->bpm_q8) << ((o > 0) ? 1 : 0);
		const uint64_t den = (uint64_t)to->bpm_q8 << ((o < 0) ? 1 : 0);
		const uint64_t mul = num / den;
		uint64_t dev;

		if (mul < ST_MASH_MUL_MIN_Q16 || mul > ceil_q16) {
			continue;
		}
		dev = (mul >= ST_RS_ONE) ? mul : (((uint64_t)ST_RS_ONE * ST_RS_ONE) / mul);
		if (dev < best_dev) {
			const uint64_t fn = (uint64_t)from->bpm_q8 << ((o > 0) ? 1 : 0);
			const uint64_t tn = (uint64_t)to->bpm_q8 << ((o < 0) ? 1 : 0);

			best_dev        = dev;
			out->mul_q16    = (uint32_t)mul;
			out->octave     = (int8_t)o;
			out->k_to_q28   = (uint32_t)((fn << 28) / tn);
			out->k_from_q28 = (uint32_t)((tn << 28) / fn);
		}
	}
	return (best_dev == UINT64_MAX) ? ST_MASH_OUT_OF_RANGE : ST_MASH_OK;
}

/* ------------------------------------------------------------------ */
/* THE MAP                                                             */
/* ------------------------------------------------------------------ */

/*
 * Positions are Q16 frames in 64 bits, signed: a mapped position may fall
 * before a song's first frame or after its last, and that has to be a value
 * and not a wrap.
 */
typedef struct {
	int32_t  anchor[2];       /* a bar line of each song; the two coincide */
	uint32_t k_q28[2];        /* k_q28[d]: frames of song d per frame of the other */
} st_mash_map_t;

static inline int64_t st_mash_floor16(int64_t x_q16)
{
	return (x_q16 >= 0) ? (x_q16 >> 16) : -((-x_q16 + 0xFFFF) >> 16);
}

/* Where song `to` is when the OTHER song is at x. */
ST_MASH_INLINE int64_t st_mash_map_q16(const st_mash_map_t *m, uint32_t to, int64_t x_q16)
{
	const uint32_t from = to ^ 1u;
	const int64_t d = x_q16 - (int64_t)m->anchor[from] * 65536;
	const int64_t hi = st_mash_floor16(d);
	const int64_t lo = d - hi * 65536;                 /* 0..65535 */
	const int64_t k = (int64_t)m->k_q28[to];
	/* hi is under 2^27 frames and k under 2^30: the products stay inside
	 * 64 bits with room, and both terms round DOWN, so the map is monotonic. */
	const int64_t whole = hi * k;
	const int64_t part = (lo * k) >> 28;

	return (int64_t)m->anchor[to] * 65536 +
	       ((whole >= 0) ? (whole >> 12) : -((-whole + 0xFFF) >> 12)) + part;
}

/* A whole frame of song `to`, clamped into [0, frames_to]: for loop windows,
 * which must be inside the song they are applied to. */
static inline uint32_t st_mash_map_frame(const st_mash_map_t *m, uint32_t to, uint32_t frame,
					  uint32_t frames_to)
{
	const int64_t x = st_mash_floor16(st_mash_map_q16(m, to, (int64_t)frame * 65536));

	if (x < 0) {
		return 0u;
	}
	return (x > (int64_t)frames_to) ? frames_to : (uint32_t)x;
}

/*
 * THE BAR LINE of a song at or before `pos`: downbeat + n bars, n possibly
 * negative. A bar is four beats and a beat is sample_rate * 60 / bpm frames,
 * carried in Q16 so that a tempo that is not a whole number of frames per
 * beat does not walk off its own grid over a few hundred bars.
 */
static inline int32_t st_mash_bar_at(const st_mash_song_t *s, uint32_t pos, uint32_t sample_rate)
{
	const uint64_t bar_q16 = 4u * ((((uint64_t)sample_rate * 60u * 256u) << 16) / s->bpm_q8);
	const int64_t d = (int64_t)pos - (int64_t)s->downbeat_frame;
	int64_t n;

	if (d >= 0) {
		n = (int64_t)(((uint64_t)d << 16) / bar_q16);
	} else {
		n = -(int64_t)((((uint64_t)(-d) << 16) + bar_q16 - 1u) / bar_q16);
	}
	return (int32_t)((int64_t)s->downbeat_frame + st_mash_floor16(n * (int64_t)bar_q16));
}

/*
 * THE ALIGNMENT. The incoming song's FIRST DOWNBEAT is laid on the bar line
 * of the outgoing song at or before where it is being played right now. So
 * the incoming song is always entered from its beginning, on a bar, and its
 * bars are the outgoing song's bars from then on.
 */
static inline void st_mash_map_begin(st_mash_map_t *m, uint32_t from_deck,
				      const st_mash_song_t *from, const st_mash_song_t *to,
				      uint32_t pos_from, uint32_t sample_rate,
				      const st_mash_match_t *match)
{
	const uint32_t to_deck = from_deck ^ 1u;

	m->anchor[from_deck] = st_mash_bar_at(from, pos_from, sample_rate);
	m->anchor[to_deck]   = (int32_t)to->downbeat_frame;
	m->k_q28[to_deck]    = match->k_to_q28;
	m->k_q28[from_deck]  = match->k_from_q28;
}

/*
 * THE CURSOR, AS ONE NUMBER. st_transport.h's own account of the resampler's
 * cursor (st_xport_turn()): the frame AT the cursor and the fraction
 * travelled towards it from the frame BEHIND, behind being in the direction
 * of travel.
 *
 *     forward    x = P - 1 + f
 *     backward   x = P + 1 - f
 */
ST_MASH_INLINE int64_t st_mash_spell(uint32_t pos, uint32_t frac, int dir)
{
	return (dir < 0) ? (((int64_t)pos + 1) * 65536 - (int64_t)frac)
			 : (((int64_t)pos - 1) * 65536 + (int64_t)frac);
}

ST_MASH_INLINE void st_mash_unspell(int64_t x_q16, int dir, int64_t *pos, uint32_t *frac)
{
	if (dir < 0) {
		const int64_t c = -st_mash_floor16(-x_q16);     /* ceiling */

		*pos  = c - 1;
		*frac = (uint32_t)(c * 65536 - x_q16);
	} else {
		const int64_t f = st_mash_floor16(x_q16);

		*pos  = f + 1;
		*frac = (uint32_t)(x_q16 - f * 65536);
	}
}

/* ------------------------------------------------------------------ */
/* THE TRANSITION FILTER                                               */
/* ------------------------------------------------------------------ */

#define ST_MASH_POS_ONE   256u                           /* one stem */
#define ST_MASH_POS_MAX   (ST_MASH_STEMS * ST_MASH_POS_ONE)
#define ST_MASH_OPEN_FULL 256u
/* The filter does the first of the closing; the gain does the last. */
#define ST_MASH_GAIN_KNEE 96u
/* The most a stem's opening may move in one block when it is catching up --
 * after waiting for its audio, or because the position was moved while it
 * waited. Full travel in 85 ms: not a click, not a wait. */
#define ST_MASH_OPEN_STEP 16u

/* How far through ITS unit of the transition a lane is, 0..256. */
static inline uint32_t st_mash_phase(uint32_t pos_q8, uint32_t lane)
{
	const uint32_t base = st_mash_step_of(lane) * ST_MASH_POS_ONE;

	if (pos_q8 <= base) {
		return 0u;
	}
	return (pos_q8 - base >= ST_MASH_POS_ONE) ? ST_MASH_POS_ONE : (pos_q8 - base);
}

/* Past the middle of its unit a stem belongs to the incoming song. */
static inline bool st_mash_phase_incoming(uint32_t phase)
{
	return phase >= ST_MASH_POS_ONE / 2u;
}

/* 256 fully open ... 0 silent at the middle ... 256 fully open again. */
static inline uint32_t st_mash_phase_open(uint32_t phase)
{
	const uint32_t half = ST_MASH_POS_ONE / 2u;

	return 2u * ((phase >= half) ? (phase - half) : (half - phase));
}

static inline int32_t st_mash_gain_q15(uint32_t open)
{
	return (open >= ST_MASH_GAIN_KNEE) ? 32768
					   : (int32_t)((open * 32768u) / ST_MASH_GAIN_KNEE);
}

/*
 * The low-pass coefficient for an opening: a one-pole's 1 - exp(-2 pi fc/fs)
 * at 48 kHz for fc sweeping exponentially from 120 Hz (closed) to 18 kHz, in
 * Q15, every 16th of the way and interpolated between. THE LAST ENTRY IS
 * EXACTLY ONE: fully open the filter passes its input unchanged, so arriving
 * at "open" and bypassing the filter altogether are the same samples.
 */
static inline int32_t st_mash_coef_q15(uint32_t open)
{
	static const uint16_t tab[17] = {
		511, 696, 949, 1291, 1753, 2373, 3202, 4300, 5735, 7581,
		9904, 12739, 16055, 19721, 23469, 26916, 32768
	};
	uint32_t i, r;

	if (open >= ST_MASH_OPEN_FULL) {
		return 32768;
	}
	i = open >> 4;
	r = open & 15u;
	return (int32_t)(((uint32_t)tab[i] * (16u - r) + (uint32_t)tab[i + 1u] * r) >> 4);
}

typedef struct {
	int32_t z[2][2];          /* [channel][pole] */
} st_mash_xf_t;

/* What the renderer needs for one block, worked out once. */
typedef struct {
	uint8_t mask;             /* lanes that are not simply open */
	uint8_t prime;            /* ...of which: starting from open on this block */
	int32_t a_q15[ST_MASH_STEMS];
	int32_t g0_q15[ST_MASH_STEMS];    /* gain at the block's first frame */
	int32_t dg_q15[ST_MASH_STEMS];    /* ...and how far it moves across the block */
} st_mash_xf_prep_t;

/* The gain ramp is exact because the block is a power of two long: the gain
 * at frame f is g0 + dg * f / 2^SHIFT, carried with SHIFT more fractional
 * bits so that is a multiply and not a divide per frame, and frame 2^SHIFT
 * lands on the next block's g0 to the bit. main.c asserts the block is this
 * long. */
#define ST_MASH_BLOCK_SHIFT 8

/*
 * ONE FRAME OF ONE LANE. Two one-poles in series and a gain; `f` is the
 * frame's index in its block, for the gain ramp. Called only for a lane in
 * prep->mask, so a lane that is open costs nothing at all.
 */
ST_MASH_INLINE void st_mash_xf_frame(st_mash_xf_t *x, const st_mash_xf_prep_t *p, uint32_t lane,
				      uint32_t f, int32_t *l, int32_t *r)
{
	const int32_t a = p->a_q15[lane];
	const int32_t g = p->g0_q15[lane] * (1 << ST_MASH_BLOCK_SHIFT) +
			  p->dg_q15[lane] * (int32_t)f;      /* Q23 */

	x->z[0][0] += (int32_t)(((int64_t)a * (*l - x->z[0][0])) >> 15);
	x->z[0][1] += (int32_t)(((int64_t)a * (x->z[0][0] - x->z[0][1])) >> 15);
	x->z[1][0] += (int32_t)(((int64_t)a * (*r - x->z[1][0])) >> 15);
	x->z[1][1] += (int32_t)(((int64_t)a * (x->z[1][0] - x->z[1][1])) >> 15);
	*l = (int32_t)(((int64_t)x->z[0][1] * g) >> (15 + ST_MASH_BLOCK_SHIFT));
	*r = (int32_t)(((int64_t)x->z[1][1] * g) >> (15 + ST_MASH_BLOCK_SHIFT));
}

/* ------------------------------------------------------------------ */
/* THE ENGINE (audio thread)                                           */
/* ------------------------------------------------------------------ */

typedef struct {
	uint32_t arms;
	uint32_t completes;
	uint32_t cancels;
	uint32_t switches;        /* a lane pointed at the other song */
	uint32_t resyncs;         /* a foreign lane put back on the map by a seek */
	uint32_t turns;           /* ...of which: because the transport turned round */
	uint32_t parks;           /* a lane's mapped position left its own song */
	uint32_t flips;           /* the clock moved to the other song */
	uint32_t flip_cancels;    /* ...taking a pending loop wrap with it */
	uint32_t err_max_q16;     /* worst distance from the map while slaved */
	uint32_t lat_last;        /* blocks from a switch to that lane's first audio */
	uint32_t lat_max;
	uint32_t silent_runs;     /* a foreign lane that should sound, rendered silent */
} st_mash_diag_t;

/* How far a slaved lane may be from the map before it is moved rather than
 * steered. The servo holds it to a small fraction of a frame; anything near a
 * whole frame is a jump of the clock's, not drift. */
#define ST_MASH_TOL_Q16 (2 * 65536)
/* The servo's correction is spread over one block. */
#define ST_MASH_SERVO_SHIFT 8

typedef struct {
	bool     active;
	uint8_t  home;                        /* the deck of the song that is "the song" */
	uint8_t  clock;                       /* the deck the master lane plays */
	uint8_t  lane_deck[ST_MASH_STEMS];
	uint8_t  lane_off[ST_MASH_STEMS];     /* mapped position is outside its song */
	uint8_t  lane_wait[ST_MASH_STEMS];    /* switched; its audio has not arrived */
	uint8_t  lane_res[ST_MASH_STEMS];     /* resident in the last run rendered */
	int8_t   lane_dir[ST_MASH_STEMS];     /* the direction its cursor is spelled in */
	uint16_t lane_lat[ST_MASH_STEMS];
	uint16_t open[ST_MASH_STEMS];         /* 0..256, what is being rendered */
	uint16_t pos_q8;
	int32_t  lane_err[ST_MASH_STEMS];     /* map - lane, Q16, for the servo */
	uint32_t mul_q16[2];                  /* each song's speed against its own tempo */
	st_mash_song_t song[2];
	st_mash_map_t map;
	st_mash_xf_t xf[ST_MASH_STEMS];
	st_mash_diag_t d;
} st_mash_t;

static inline void st_mash_reset(st_mash_t *m)
{
	uint32_t k;

	m->active = false;
	m->home   = 0u;
	m->clock  = 0u;
	m->pos_q8 = 0u;
	m->mul_q16[0] = ST_RS_ONE;
	m->mul_q16[1] = ST_RS_ONE;
	for (k = 0u; k < ST_MASH_STEMS; k++) {
		m->lane_deck[k] = 0u;
		m->lane_off[k]  = 0u;
		m->lane_wait[k] = 0u;
		m->lane_res[k]  = 0u;
		m->lane_dir[k]  = 0;
		m->lane_lat[k]  = 0u;
		m->lane_err[k]  = 0;
		m->open[k]      = (uint16_t)ST_MASH_OPEN_FULL;
		m->xf[k].z[0][0] = m->xf[k].z[0][1] = 0;
		m->xf[k].z[1][0] = m->xf[k].z[1][1] = 0;
	}
}

/* The song that is playing, when nothing else is. */
static inline void st_mash_set_home(st_mash_t *m, const st_mash_song_t *song)
{
	st_mash_reset(m);
	m->song[0] = *song;
}

static inline uint32_t st_mash_incoming(const st_mash_t *m)
{
	return (uint32_t)m->home ^ 1u;
}

/* The speed, against the performer's own rate, of the lanes of the clock. */
static inline uint32_t st_mash_mul_clock(const st_mash_t *m)
{
	return m->mul_q16[m->active ? m->clock : m->home];
}

/* ...and the largest any lane is being asked for: what a ceiling on the
 * performer's rate has to be divided by. */
static inline uint32_t st_mash_mul_max(const st_mash_t *m)
{
	const uint32_t a = m->mul_q16[m->home];
	const uint32_t b = m->mul_q16[m->home ^ 1u];

	return (m->active && b > a) ? b : a;
}

/*
 * THE PERFORMER'S RATE, held inside what the tape may be read at once it has
 * been multiplied for whichever song needs the most. With every multiplier at
 * one this returns `rate_q16` untouched.
 */
static inline uint32_t st_mash_rate_limit(const st_mash_t *m, uint32_t rate_q16, uint32_t ceil_q16)
{
	const uint32_t mx = st_mash_mul_max(m);
	uint32_t cap;

	if (mx <= ST_RS_ONE) {
		return rate_q16;
	}
	cap = (uint32_t)(((uint64_t)ceil_q16 << 16) / mx);
	return (rate_q16 > cap) ? cap : rate_q16;
}

static inline uint32_t st_mash_rate_of(uint32_t rate_q16, uint32_t mul_q16)
{
	if (mul_q16 == ST_RS_ONE) {
		return rate_q16;
	}
	return (uint32_t)(((uint64_t)rate_q16 * mul_q16) >> 16);
}

/*
 * ARM. The incoming song takes the other deck; every lane stays where it is,
 * on the outgoing song, fully open; the position is zero. Nothing is audible
 * and nothing is read: a lane only asks storage for the incoming song when
 * it is switched to it.
 */
static inline void st_mash_arm(st_mash_t *m, const st_mash_song_t *to, uint32_t mul_to_q16,
				const st_mash_map_t *map)
{
	const uint32_t in = st_mash_incoming(m);
	uint32_t k;

	m->song[in]    = *to;
	m->mul_q16[in] = mul_to_q16;
	m->map         = *map;
	m->clock       = m->home;
	m->pos_q8      = 0u;
	for (k = 0u; k < ST_MASH_STEMS; k++) {
		m->lane_deck[k] = m->home;
		m->lane_off[k]  = 0u;
		m->lane_wait[k] = 0u;
		m->lane_dir[k]  = 0;
		m->lane_err[k]  = 0;
		m->open[k]      = (uint16_t)ST_MASH_OPEN_FULL;
	}
	m->active = true;
	m->d.arms++;
}

/*
 * ONE BLOCK OF THE TRANSITION. Moves the rendered position towards where the
 * performer has put it, works out what each stem's filter and gain are doing
 * across this block, and says which lanes are standing silent on the wrong
 * song -- the caller switches those (st_mash_switch_lane()) before it
 * renders.
 *
 * A LANE IS NEVER OPENED ON AUDIO THAT IS NOT THERE. While its deck is not
 * the one its place in the transition asks for, its target is silence; once
 * switched it stays silent until it has been resident for a run (or its
 * mapped position is outside its song, where there is nothing to wait for).
 */
static inline uint32_t st_mash_env_step(st_mash_t *m, uint32_t pos_target_q8,
					 st_mash_xf_prep_t *prep)
{
	uint32_t k, due = 0u;

	prep->mask  = 0u;
	prep->prime = 0u;
	if (!m->active) {
		return 0u;
	}
	if (pos_target_q8 > ST_MASH_POS_MAX) {
		pos_target_q8 = ST_MASH_POS_MAX;
	}
	m->pos_q8 = (uint16_t)pos_target_q8;

	for (k = 0u; k < ST_MASH_STEMS; k++) {
		const uint32_t phase = st_mash_phase(m->pos_q8, k);
		const uint32_t want = st_mash_phase_incoming(phase) ? st_mash_incoming(m) : m->home;
		const uint32_t was = m->open[k];
		uint32_t target = st_mash_phase_open(phase);
		uint32_t now;

		if (m->lane_wait[k] != 0u) {
			if (m->lane_res[k] != 0u || m->lane_off[k] != 0u) {
				m->lane_wait[k] = 0u;
				m->d.lat_last = m->lane_lat[k];
				if (m->lane_lat[k] > m->d.lat_max) {
					m->d.lat_max = m->lane_lat[k];
				}
			} else if (m->lane_lat[k] < UINT16_MAX) {
				m->lane_lat[k]++;
			}
		}
		if (m->lane_deck[k] != want || m->lane_wait[k] != 0u) {
			target = 0u;
		}
		if (target > was) {
			now = (target - was > ST_MASH_OPEN_STEP) ? (was + ST_MASH_OPEN_STEP) : target;
		} else {
			now = (was - target > ST_MASH_OPEN_STEP) ? (was - ST_MASH_OPEN_STEP) : target;
		}
		m->open[k] = (uint16_t)now;
		if (m->lane_deck[k] != want && now == 0u && was == 0u) {
			/* Silent for a whole block already: nothing of the old
			 * source is left in the filter or on its way out. */
			due |= 1u << k;
		}
		if (was == ST_MASH_OPEN_FULL && now == ST_MASH_OPEN_FULL) {
			continue;       /* open: not in the mask, not touched */
		}
		prep->mask |= (uint8_t)(1u << k);
		if (was == ST_MASH_OPEN_FULL) {
			prep->prime |= (uint8_t)(1u << k);
		}
		prep->a_q15[k]  = st_mash_coef_q15(now);
		prep->g0_q15[k] = st_mash_gain_q15(was);
		prep->dg_q15[k] = st_mash_gain_q15(now) - st_mash_gain_q15(was);
	}
	return due;
}

/* A lane's own loop window: the control's window carried into the lane's
 * song. `ctl` is the deck the control's frames are in. */
static inline bool st_mash_window(const st_mash_t *m, uint32_t deck, uint32_t ctl,
				   bool lp_on, uint32_t lp_lo, uint32_t lp_hi,
				   uint32_t *lo, uint32_t *hi)
{
	if (!lp_on) {
		*lo = 0u;
		*hi = 0u;
		return false;
	}
	if (!m->active || deck == ctl) {
		*lo = lp_lo;
		*hi = lp_hi;
		return true;
	}
	*lo = st_mash_map_frame(&m->map, deck, lp_lo, m->song[deck].frames);
	*hi = st_mash_map_frame(&m->map, deck, lp_hi, m->song[deck].frames);
	return *hi > *lo;
}

/* ---- the lanes of the other song --------------------------------- */

static inline bool st_mash_live(const st_stream_t *st)
{
	return st->state == ST_STREAM_PLAYING || st->state == ST_STREAM_UNDERRUN;
}

/* Put a lane at (pos, frac) of its own song, keeping what it holds if that is
 * the sector it is already in. */
static inline void st_mash_place(st_stream_t *st, uint32_t pos)
{
	if (st_mash_live(st)) {
		st_stream_nudge(st, pos);
	} else {
		(void)st_stream_seek(st, pos);
	}
}

/*
 * EVERY FOREIGN LANE THAT IS NOT REVERSED STANDS WHERE THE MAP SAYS. Called
 * each run, after the clock has done any jumping it is going to do: a lane
 * within tolerance is left alone and steered (lane_err feeds its rate); one
 * that is not -- the clock wrapped, sought or turned -- is put there, on the
 * same run, with the fraction the map gives so its phase is exact too.
 *
 * A mapped position outside the lane's own song parks it: it renders silence
 * and holds nothing until the map brings it back inside.
 *
 * A REVERSED foreign lane is an excursion, as a reversed lane always is; it
 * is not touched here. It rejoins the map when it is released.
 */
static inline void st_mash_lane_converge(st_mash_t *m, st_stream_t s[], uint32_t tr,
					  uint32_t frac[], bool prev_valid[], int xdir)
{
	const int64_t xm = st_mash_spell(s[tr].song_frame, frac[tr], xdir);
	uint32_t k;

	if (!m->active) {
		return;
	}
	for (k = 0u; k < ST_MASH_STEMS; k++) {
		int64_t want, have, err, p;
		uint32_t f;

		if (!s[k].foreign || s[k].reverse) {
			continue;
		}
		want = st_mash_map_q16(&m->map, m->lane_deck[k], xm);
		st_mash_unspell(want, xdir, &p, &f);
		if (p < 0 || p >= (int64_t)s[k].frames) {
			if (m->lane_off[k] == 0u) {
				m->lane_off[k] = 1u;
				m->d.parks++;
				st_stream_drop_sector(&s[k]);
			}
			m->lane_err[k] = 0;
			continue;
		}
		have = st_mash_spell(s[k].song_frame, frac[k], m->lane_dir[k]);
		err = want - have;
		if (m->lane_off[k] != 0u || (int)m->lane_dir[k] != xdir ||
		    err > ST_MASH_TOL_Q16 || err < -ST_MASH_TOL_Q16) {
			if (m->lane_off[k] == 0u && m->lane_dir[k] != 0 &&
			    (int)m->lane_dir[k] != xdir) {
				m->d.turns++;
			}
			m->d.resyncs++;
			st_mash_place(&s[k], (uint32_t)p);
			frac[k]        = f;
			prev_valid[k]  = false;
			m->lane_off[k] = 0u;
			m->lane_dir[k] = (int8_t)xdir;
			m->lane_err[k] = 0;
		} else {
			const uint32_t mag = (uint32_t)((err < 0) ? -err : err);

			if (mag > m->d.err_max_q16) {
				m->d.err_max_q16 = mag;
			}
			m->lane_err[k] = (int32_t)err;
		}
	}
}

/*
 * A REVERSED FOREIGN LANE AND A LOOP THAT JUST GOT SHORTER: st_xport_resize_rev()
 * for a lane whose window is in another song's frames.
 */
static inline void st_mash_lane_resize_rev(st_mash_t *m, st_stream_t s[], uint32_t ctl,
					    uint32_t lp_lo, uint32_t lp_hi, uint32_t frac[],
					    bool prev_valid[])
{
	uint32_t k;

	if (!m->active) {
		return;
	}
	for (k = 0u; k < ST_MASH_STEMS; k++) {
		uint32_t lo, hi;

		if (!s[k].foreign || !s[k].reverse ||
		    !st_mash_window(m, m->lane_deck[k], ctl, true, lp_lo, lp_hi, &lo, &hi)) {
			continue;
		}
		if (s[k].song_frame >= hi && st_stream_seek(&s[k], hi - 1u)) {
			prev_valid[k] = false;
			frac[k]       = 0u;
		}
	}
}

/*
 * WHAT EACH FOREIGN LANE MAY BE ASKED FOR IN THIS RUN: where it reads inside
 * its group, which way, how many source frames it has, and its own rate.
 * Returns `out_n` shortened to what the shortest of them can supply -- never
 * to nothing: a foreign lane does not stop the clock.
 *
 * `base_q16` is the performer's rate BEFORE any song's multiplier (zero when
 * the run is a hold at an edge). `rate[]` is written for EVERY lane, the
 * clock's own included, so the renderer has one array to walk.
 */
static inline uint32_t st_mash_lane_bounds(st_mash_t *m, const st_stream_t s[],
					    const bool resident[], const uint32_t needed[],
					    uint32_t ctl, bool lp_on, uint32_t lp_lo, uint32_t lp_hi,
					    int xdir, uint32_t base_q16, uint32_t rate_q16,
					    const uint32_t frac[], uint32_t fis[], int8_t dirs[],
					    uint32_t run_k[], uint32_t rate[], uint32_t out_n)
{
	uint32_t k;

	for (k = 0u; k < ST_MASH_STEMS; k++) {
		const uint32_t pos = s[k].song_frame;
		uint32_t rk, o, r;

		if (!s[k].foreign) {
			rate[k] = rate_q16;
			continue;
		}
		r = st_mash_rate_of(base_q16, m->mul_q16[m->lane_deck[k]]);
		if (r > ST_RS_RATE_MAX) {
			r = ST_RS_RATE_MAX;
		}
		fis[k] = pos - needed[k] * ST11_FRAMES_PER_SECTOR;
		if (s[k].reverse) {
			uint32_t lo, hi;

			dirs[k] = -1;
			rk = fis[k] + 1u;
			if (rk > pos + 1u) {
				rk = pos + 1u;
			}
			if (st_mash_window(m, m->lane_deck[k], ctl, lp_on, lp_lo, lp_hi, &lo, &hi) &&
			    pos >= lo && pos < hi && rk > pos - lo + 1u) {
				rk = pos - lo + 1u;
			}
			if (!resident[k]) {
				/* Starved or at the start of its song: silence, and
				 * the clock is not held to it. */
				fis[k]   = 0u;
				dirs[k]  = 1;
				run_k[k] = ST11_FRAMES_PER_SECTOR;
				rate[k]  = r;
				continue;
			}
		} else {
			if (m->lane_off[k] != 0u) {
				fis[k]   = 0u;
				dirs[k]  = 1;
				run_k[k] = ST11_FRAMES_PER_SECTOR;
				rate[k]  = 0u;
				continue;
			}
			if (xdir < 0) {
				dirs[k] = -1;
				rk = fis[k] + 1u;
				if (rk > pos) {
					rk = pos;       /* stops ON frame 0, as the group does */
				}
			} else {
				const uint32_t left = (s[k].frames > pos) ? (s[k].frames - pos) : 0u;

				dirs[k] = 1;
				rk = ST11_FRAMES_PER_SECTOR - fis[k];
				if (rk > left) {
					rk = left;
				}
			}
			if (base_q16 != 0u) {
				/* THE SERVO: take this block to close the distance
				 * to the map. Forward a lane that is behind runs
				 * faster; backward it runs slower. */
				const int32_t corr = m->lane_err[k] / (1 << ST_MASH_SERVO_SHIFT);
				const int32_t lim = (int32_t)(r >> 5) + 1;
				int32_t c = (xdir < 0) ? -corr : corr;

				if (c > lim) {
					c = lim;
				} else if (c < -lim) {
					c = -lim;
				}
				if ((int32_t)r + c > 0) {
					r = (uint32_t)((int32_t)r + c);
				}
				if (r > ST_RS_RATE_MAX) {
					r = ST_RS_RATE_MAX;
				}
			}
		}
		if (rk == 0u) {
			rk = 1u;        /* at the edge of its song: hold its last frame */
			r = 0u;
		}
		run_k[k] = rk;
		rate[k]  = r;
		if (r != 0u) {
			o = st_rs_out_frames(rk, frac[k], r);
			if (o < out_n) {
				out_n = o;
			}
		}
	}
	return out_n;
}

/*
 * MOVE EVERY FOREIGN LANE BY WHAT ITS CURSOR CONSUMED. A slaved lane moves
 * whether or not it had audio -- it is following the clock, and the clock
 * moved -- and one that runs off the end of its song is parked there. A
 * reversed one is an ordinary reversed head in its own song.
 *
 * `quiet[k]` is true for a lane that is silent on purpose (the stem scratch
 * has it): it is not an underrun and is not counted as one.
 */
static inline void st_mash_lane_commit(st_mash_t *m, st_stream_t s[], const uint32_t used[],
					const bool resident[], const bool quiet[],
					uint32_t frac[], bool prev_valid[], int xdir)
{
	uint32_t k;

	if (!m->active) {
		return;
	}
	for (k = 0u; k < ST_MASH_STEMS; k++) {
		m->lane_res[k] = resident[k] ? 1u : 0u;
		if (!s[k].foreign) {
			continue;
		}
		if (s[k].reverse) {
			if (resident[k] &&
			    st_stream_advance_frames(&s[k], used[k]) == ST_STREAM_TICK_START_REACHED) {
				prev_valid[k] = false;
				frac[k]       = 0u;
			}
			continue;
		}
		if (m->lane_off[k] != 0u || !st_mash_live(&s[k])) {
			continue;
		}
		if (!resident[k] && !quiet[k]) {
			if (m->open[k] != 0u) {
				m->d.silent_runs++;
			}
			st_stream_mark_underrun(&s[k]);
		} else if (resident[k] && s[k].state == ST_STREAM_UNDERRUN) {
			s[k].state = ST_STREAM_PLAYING;
		}
		if (xdir < 0) {
			s[k].song_frame = (used[k] > s[k].song_frame) ? 0u
								     : (s[k].song_frame - used[k]);
		} else if (used[k] >= s[k].frames - s[k].song_frame) {
			/* Off the end of its own song: park on the last frame.
			 * st_mash_lane_converge() decides, next run, whether the
			 * map still has it there. */
			s[k].song_frame   = s[k].frames - 1u;
			s[k].ready_sector = ST_STREAM_NO_SECTOR;
			m->lane_off[k]    = 1u;
			m->d.parks++;
		} else {
			s[k].song_frame += used[k];
		}
	}
}

/* A reversed foreign lane that has backed out of the bottom of its window
 * goes round to the top of it: st_xport_backstop()'s rule, in its own song. */
static inline void st_mash_lane_backstop(st_mash_t *m, st_stream_t s[], uint32_t ctl,
					  bool lp_on, uint32_t lp_lo, uint32_t lp_hi,
					  uint32_t frac[], bool prev_valid[])
{
	uint32_t k;

	if (!m->active || !lp_on) {
		return;
	}
	for (k = 0u; k < ST_MASH_STEMS; k++) {
		uint32_t lo, hi;

		if (!s[k].foreign || !s[k].reverse ||
		    !st_mash_window(m, m->lane_deck[k], ctl, true, lp_lo, lp_hi, &lo, &hi)) {
			continue;
		}
		if (s[k].song_frame < lo && st_stream_seek(&s[k], hi - 1u)) {
			prev_valid[k] = false;
			frac[k]       = 0u;
		}
	}
}

/*
 * HOW MUCH TAPE THE FOREIGN LANES HAVE IN MEMORY, in the CLOCK's frames, for
 * the scratch governor: st_xport_runway() for lanes it skips. `pinned` is
 * asked per lane, because a foreign lane's pins are its own. Returns
 * UINT32_MAX when no foreign lane has a say.
 */
typedef bool (*st_mash_pin_fn)(uint32_t lane, uint32_t sector);

static inline uint32_t st_mash_lane_runway(const st_mash_t *m, const st_stream_t s[],
					    const st_stem_mbox_t mb[], int dir,
					    st_mash_pin_fn pinned)
{
	uint32_t least = UINT32_MAX;
	uint32_t k;

	if (!m->active || dir == 0) {
		return least;
	}
	for (k = 0u; k < ST_MASH_STEMS; k++) {
		const int d = s[k].reverse ? -1 : dir;
		const uint32_t sec = s[k].song_frame / ST11_FRAMES_PER_SECTOR;
		const uint32_t fis = s[k].song_frame - sec * ST11_FRAMES_PER_SECTOR;
		uint32_t run, n;
		uint64_t in_clock;

		if (!s[k].foreign || s[k].reverse || m->lane_off[k] != 0u ||
		    m->open[k] == 0u || !st_mash_live(&s[k])) {
			continue;       /* silent anyway: it cannot be heard starving */
		}
		if (!(s[k].ready_sector == sec || st_stem_mbox_peek(&mb[k], sec) ||
		      (pinned != NULL && pinned(k, sec)))) {
			return 0u;
		}
		run = (d < 0) ? (fis + 1u) : (ST11_FRAMES_PER_SECTOR - fis);
		for (n = 1u; n < ST_STEM_MBOX_SLOTS; n++) {
			uint32_t nx;

			if (d < 0) {
				if (sec < n) {
					break;
				}
				nx = sec - n;
			} else {
				nx = sec + n;
				if (nx >= s[k].sector_count) {
					break;
				}
			}
			if (!(st_stem_mbox_peek(&mb[k], nx) ||
			      (pinned != NULL && pinned(k, nx)))) {
				break;
			}
			run += ST11_FRAMES_PER_SECTOR;
		}
		/* This lane's frames, as frames of the clock's song. */
		in_clock = ((uint64_t)run * m->map.k_q28[m->clock]) >> 28;
		if (in_clock < least) {
			least = (uint32_t)in_clock;
		}
	}
	return least;
}

/* ---- switching a lane, and the clock ----------------------------- */

/*
 * THE CLOCK MOVES TO THE OTHER SONG. `nm` is a lane of that song that is not
 * reversed: it was slaved to the old clock a moment ago and so is standing
 * where the old clock's position maps to, and from this instant it IS the
 * clock. Nothing is sought to get here -- the song the transport belongs to
 * changes, the place it is at does not.
 *
 * Every other lane of that song that is not reversed joins `nm` exactly, as
 * the lanes of the clock's song always stand together; the lanes of the song
 * the clock left become the foreign ones.
 *
 * A loop wrap that was armed is let go -- its targets were the old song's
 * frames -- and arms again on the next run, in the new song's.
 */
static inline void st_mash_flip(st_mash_t *m, st_stream_t s[], uint32_t nm, uint32_t frac[],
				 bool prev_valid[], uint8_t *pend, st_seam_t *seam)
{
	uint32_t k;

	m->clock = m->lane_deck[nm];
	for (k = 0u; k < ST_MASH_STEMS; k++) {
		s[k].foreign = (m->lane_deck[k] != m->clock);
		m->lane_dir[k] = 0;
		m->lane_err[k] = 0;
		if (k == nm || s[k].foreign || s[k].reverse) {
			continue;
		}
		if (s[k].song_frame != s[nm].song_frame || frac[k] != frac[nm]) {
			st_mash_place(&s[k], s[nm].song_frame);
			frac[k]       = frac[nm];
			prev_valid[k] = false;
		}
		m->lane_off[k] = 0u;
	}
	if (*pend != 0u) {
		*pend = 0u;
		st_seam_cancel(seam);
		m->d.flip_cancels++;
	}
	m->d.flips++;
}

/*
 * WHO IS THE MASTER. The lowest lane of the clock's song that is not
 * reversed, as it always was; and if the clock's song has no such lane left
 * -- its last one was reversed, or switched away -- the lowest lane of the
 * other song that is not reversed, and the clock goes with it. Returns the
 * master; `*flipped` says whether the clock moved.
 *
 * `leaving` is a lane about to be switched away from the clock's song
 * (ST_MASH_STEMS for none): it is not a candidate.
 */
static inline uint32_t st_mash_master(st_mash_t *m, st_stream_t s[], uint32_t tr,
				       uint32_t leaving, uint32_t frac[], bool prev_valid[],
				       uint8_t *pend, st_seam_t *seam, bool *flipped)
{
	uint32_t k;

	*flipped = false;
	if (!m->active) {
		return tr;
	}
	for (k = 0u; k < ST_MASH_STEMS; k++) {
		if (k != leaving && !s[k].reverse && m->lane_deck[k] == m->clock) {
			return k;
		}
	}
	for (k = 0u; k < ST_MASH_STEMS; k++) {
		if (k != leaving && !s[k].reverse) {
			st_mash_flip(m, s, k, frac, prev_valid, pend, seam);
			*flipped = true;
			return k;
		}
	}
	return tr;
}

/*
 * POINT LANE `k` AT THE OTHER SONG. It is silent (st_mash_env_step() only
 * names a lane that is), so nothing of this is heard: the head takes the
 * other song's geometry at the place the map gives, the ring's generation
 * moves on so nothing read for the old song can ever be played as the new
 * (st_stem_bufmbox.h), and the lane waits, silent, for its audio.
 *
 * `*tr` is the master and may change: a lane that was the master hands the
 * clock on before it goes (st_mash_master()).
 *
 * Returns false, having changed nothing, only if the other song's geometry
 * does not check out -- which st_mash_match()'s caller has already ruled out.
 */
static inline bool st_mash_switch_lane(st_mash_t *m, st_stream_t s[], st_stem_mbox_t mb[],
					uint32_t k, uint32_t *tr, uint32_t frac[],
					bool prev_valid[], int xdir, uint8_t *pend,
					st_seam_t *seam, bool *flipped)
{
	const uint32_t d = (uint32_t)m->lane_deck[k] ^ 1u;
	const st_mash_song_t *const g = &m->song[d];
	const uint32_t old_deck = m->lane_deck[k];
	int64_t x, p;
	uint32_t f, at;
	bool off = false;

	*flipped = false;
	if (!s[k].reverse && old_deck == m->clock) {
		/* It is one of the clock's lanes: the clock is handed on first. */
		*tr = st_mash_master(m, s, *tr, k, frac, prev_valid, pend, seam, flipped);
		if (*tr == k) {
			return false;   /* nobody to hand it to: stay */
		}
	}
	if (s[k].reverse) {
		/* An excursion keeps its own place, carried across. */
		x = st_mash_map_q16(&m->map, d, st_mash_spell(s[k].song_frame, frac[k], -1));
		st_mash_unspell(x, -1, &p, &f);
	} else if (d == m->clock) {
		p = (int64_t)s[*tr].song_frame;
		f = frac[*tr];
	} else {
		x = st_mash_map_q16(&m->map, d, st_mash_spell(s[*tr].song_frame, frac[*tr], xdir));
		st_mash_unspell(x, xdir, &p, &f);
	}
	if (p < 0 || p >= (int64_t)g->frames) {
		off = true;
		at = (p < 0) ? 0u : (g->frames - 1u);
		f = 0u;
	} else {
		at = (uint32_t)p;
	}
	if (!st_stream_resource(&s[k], g->song_start_block, g->song_block_count, g->frames,
				g->sector_count, at)) {
		return false;
	}
	st_stem_mbox_switch_source(&mb[k], at / ST11_FRAMES_PER_SECTOR);
	m->lane_deck[k] = (uint8_t)d;
	s[k].foreign    = (d != m->clock);
	/* A reversed lane that lands outside the other song is simply at one
	 * end of it; only a slaved lane is "parked". */
	m->lane_off[k]  = (off && !s[k].reverse) ? 1u : 0u;
	m->lane_dir[k]  = (int8_t)(s[k].reverse ? -1 : xdir);
	m->lane_err[k]  = 0;
	m->lane_wait[k] = 1u;
	m->lane_res[k]  = 0u;
	m->lane_lat[k]  = 0u;
	frac[k]         = f;
	prev_valid[k]   = false;
	m->xf[k].z[0][0] = m->xf[k].z[0][1] = 0;
	m->xf[k].z[1][0] = m->xf[k].z[1][1] = 0;
	m->d.switches++;
	return true;
}

/* Is every lane on `deck`, open, and is that the clock's song? */
static inline bool st_mash_settled_on(const st_mash_t *m, uint32_t deck)
{
	uint32_t k;

	if (!m->active || m->clock != deck) {
		return false;
	}
	for (k = 0u; k < ST_MASH_STEMS; k++) {
		if (m->lane_deck[k] != deck || m->open[k] != ST_MASH_OPEN_FULL ||
		    m->lane_wait[k] != 0u) {
			return false;
		}
	}
	return true;
}

/*
 * THE TRANSITION IS OVER, one way or the other: every lane is on `deck` and
 * that song becomes simply the song. Its speed stays what the match made it
 * -- there is no jump of tempo or pitch at the end of a transition -- until
 * the performer resets it (st_mash_mul_reset()).
 */
static inline bool st_mash_finish(st_mash_t *m, st_stream_t s[], uint32_t deck)
{
	uint32_t k;

	if (!st_mash_settled_on(m, deck)) {
		return false;
	}
	if (deck == m->home) {
		m->d.cancels++;
	} else {
		m->d.completes++;
	}
	m->home   = (uint8_t)deck;
	m->active = false;
	m->pos_q8 = 0u;
	for (k = 0u; k < ST_MASH_STEMS; k++) {
		s[k].foreign    = false;
		m->lane_off[k]  = 0u;
		m->lane_dir[k]  = 0;
		m->lane_err[k]  = 0;
	}
	return true;
}

/* The performer's reset: the song goes back to its own tempo. Refused while
 * a transition is in progress, where the two speeds are what keep the songs
 * together. */
static inline bool st_mash_mul_reset(st_mash_t *m)
{
	if (m->active || m->mul_q16[m->home] == ST_RS_ONE) {
		return false;
	}
	m->mul_q16[m->home] = ST_RS_ONE;
	return true;
}

/* ------------------------------------------------------------------ */
/* THE GESTURES (control thread)                                       */
/* ------------------------------------------------------------------ */

/* FUNCTION + VOL+ held this long arms the next song; let go sooner and it is
 * the ordinary "next song". FUNCTION + VOL- held this long, with a transition
 * armed, cancels it. */
#define ST_MASH_HOLD_MS 500u
/* The bare rocker held this long, with a transition armed, moves it. It is
 * inside the pitch click's own double-click window (st_pitch.h), so the click
 * the press began has not been committed yet and is withdrawn. */
#define ST_MASH_ROCKER_HOLD_MS 300u
/* One stem takes this long to cross with the rocker held. */
#define ST_MASH_STEM_MS 2000u

typedef struct {
	uint8_t  plus_down;       /* FUNCTION + VOL+ is being timed */
	uint8_t  plus_fired;      /* ...and has already armed */
	uint8_t  minus_down;
	uint8_t  minus_fired;
	uint32_t plus_t0;
	uint32_t minus_t0;
	int8_t   rk_dir;          /* the rocker direction being timed */
	uint8_t  rk_moving;       /* ...and it is past the hold: moving */
	uint32_t rk_t0;
	uint32_t rk_last;         /* when the position was last advanced */
	uint32_t pos_q16;         /* the position, with the integrator's fraction */
	uint8_t  cancelling;      /* walking back to zero on its own */
} st_mash_gest_t;

typedef struct {
	int8_t nav_dir;           /* an ordinary song change: +1 next, -1 previous */
	bool   arm;
	bool   cancel;
} st_mash_gest_out_t;

static inline void st_mash_gest_reset(st_mash_gest_t *g)
{
	g->plus_down = g->plus_fired = 0u;
	g->minus_down = g->minus_fired = 0u;
	g->plus_t0 = g->minus_t0 = 0u;
	g->rk_dir = 0;
	g->rk_moving = 0u;
	g->rk_t0 = g->rk_last = 0u;
	g->pos_q16 = 0u;
	g->cancelling = 0u;
}

/*
 * FUNCTION + VOLUME, while that pair belongs to song navigation
 * (st_fnvol_owner() == ST_FNVOL_NAV; `owner_nav`). Call every control pass
 * with FUNCTION held.
 *
 *   VOL+   let go inside ST_MASH_HOLD_MS    next song, on the release
 *          still down at ST_MASH_HOLD_MS    ARM, once; the release does nothing
 *   VOL-   no transition armed              `minus_fire` passes straight
 *                                           through: exactly what it was
 *          armed, let go inside the hold    previous / restart, on the release
 *          armed, still down at the hold    CANCEL, once
 *
 * If the pair stops belonging to navigation while a button is down, the
 * press is forgotten: it is somebody else's press now.
 */
static inline void st_mash_gest_fnvol(st_mash_gest_t *g, bool owner_nav, bool plus, bool minus,
				       bool minus_fire, bool armed, uint32_t now_ms,
				       st_mash_gest_out_t *out)
{
	out->nav_dir = 0;
	out->arm     = false;
	out->cancel  = false;

	if (!owner_nav) {
		g->plus_down = g->plus_fired = 0u;
		g->minus_down = g->minus_fired = 0u;
		return;
	}
	if (plus) {
		if (g->plus_down == 0u) {
			g->plus_down  = 1u;
			g->plus_fired = 0u;
			g->plus_t0    = now_ms;
		} else if (g->plus_fired == 0u &&
			   (uint32_t)(now_ms - g->plus_t0) >= ST_MASH_HOLD_MS) {
			g->plus_fired = 1u;
			out->arm = true;
		}
	} else if (g->plus_down != 0u) {
		if (g->plus_fired == 0u) {
			out->nav_dir = 1;
		}
		g->plus_down = 0u;
	}
	if (!armed) {
		g->minus_down = g->minus_fired = 0u;
		if (minus_fire && out->nav_dir == 0) {
			out->nav_dir = -1;
		}
		return;
	}
	if (minus) {
		if (g->minus_down == 0u) {
			g->minus_down  = 1u;
			g->minus_fired = 0u;
			g->minus_t0    = now_ms;
		} else if (g->minus_fired == 0u &&
			   (uint32_t)(now_ms - g->minus_t0) >= ST_MASH_HOLD_MS) {
			g->minus_fired = 1u;
			out->cancel = true;
		}
	} else if (g->minus_down != 0u) {
		if (g->minus_fired == 0u && out->nav_dir == 0) {
			out->nav_dir = -1;
		}
		g->minus_down = 0u;
	}
}

/* FUNCTION was let go: a press in progress is not a tap and not a hold. */
static inline void st_mash_gest_fn_up(st_mash_gest_t *g)
{
	g->plus_down = g->plus_fired = 0u;
	g->minus_down = g->minus_fired = 0u;
}

/*
 * THE BARE ROCKER, with a transition armed. `dir` is +1 up, -1 down, 0 at
 * rest, debounced, FUNCTION not held. Returns true on the pass the press
 * turns into a HOLD -- the caller withdraws the pitch click that press began
 * (it is still pending: ST_MASH_ROCKER_HOLD_MS is inside the click's own
 * window) -- and from then on advances the position while the rocker stays
 * down. A press let go sooner is the pitch click it always was, and this does
 * nothing at all.
 *
 * With no transition armed this is never called; the rocker is the pitch.
 */
static inline bool st_mash_gest_rocker(st_mash_gest_t *g, int dir, uint32_t now_ms)
{
	bool became_hold = false;

	if (dir == 0 || (g->rk_dir != 0 && dir != (int)g->rk_dir)) {
		g->rk_dir    = 0;
		g->rk_moving = 0u;
		if (dir == 0) {
			return false;
		}
	}
	if (g->rk_dir == 0) {
		g->rk_dir = (int8_t)dir;
		g->rk_t0  = now_ms;
		return false;
	}
	if (g->rk_moving == 0u && (uint32_t)(now_ms - g->rk_t0) >= ST_MASH_ROCKER_HOLD_MS) {
		g->rk_moving  = 1u;
		g->rk_last    = now_ms;
		g->cancelling = 0u;     /* the performer has taken it back */
		became_hold   = true;
	}
	return became_hold;
}

/*
 * WHERE THE TRANSITION IS, advanced by the time that has passed: towards the
 * incoming song while the rocker is held up, back while it is held down, and
 * back on its own while a cancel is walking it home. Returns the position in
 * Q8 for the audio thread.
 */
static inline uint32_t st_mash_gest_pos(st_mash_gest_t *g, uint32_t now_ms)
{
	const uint32_t max_q16 = ST_MASH_POS_MAX << 8;
	int dir = 0;
	uint32_t dt, step;

	if (g->cancelling != 0u) {
		dir = -1;
	} else if (g->rk_moving != 0u) {
		dir = (int)g->rk_dir;
	}
	dt = (uint32_t)(now_ms - g->rk_last);
	g->rk_last = now_ms;
	if (dir == 0) {
		return g->pos_q16 >> 8;
	}
	if (dt > 100u) {
		dt = 100u;              /* a stalled pass is not a leap */
	}
	step = (dt * (ST_MASH_POS_ONE << 8)) / ST_MASH_STEM_MS;
	if (dir > 0) {
		g->pos_q16 = (max_q16 - g->pos_q16 < step) ? max_q16 : (g->pos_q16 + step);
	} else {
		g->pos_q16 = (g->pos_q16 < step) ? 0u : (g->pos_q16 - step);
	}
	return g->pos_q16 >> 8;
}

static inline void st_mash_gest_cancel(st_mash_gest_t *g, uint32_t now_ms)
{
	g->cancelling = 1u;
	g->rk_moving  = 0u;
	g->rk_last    = now_ms;
}

#endif /* STEMTAPE_PLAYER_ST_MASH_H_ */
