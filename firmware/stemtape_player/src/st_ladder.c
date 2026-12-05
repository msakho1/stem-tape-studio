/*
 * st_ladder.c — see st_ladder.h for the measured provenance, the band rule,
 * and why the st15 slew guard is gone. PURE: no Zephyr, no ADC, no clock.
 */

#include "st_ladder.h"

/*
 * THE BAND TABLE. Ascending by voltage -- which on this hardware is also
 * ascending by mask value, so row index == mask for every Track row.
 *
 * Every lo/hi below is centre +/- min(25, 40% of the nearest neighbour gap),
 * from the physical capture in docs/ladder-measured.json. The centres are in
 * the comment column so a bench reading can be compared directly;
 * tests/test_ladder.c re-derives the whole table from those centres and fails
 * if a row here has been hand-edited away from the measurement.
 *
 * PLAY's row is open-ended upward: nothing on this ladder reads higher than
 * PLAY, so a reading above its centre is PLAY, not an unclaimed voltage.
 */
const st_ladder_band_t st_ladder_bands[ST_LADDER_ROWS] = {
	/*   lo    hi   mask play        centre  combination        */
	{  180,  230,  0x1u, 0u },   /*   205   T1                  */
	{  375,  425,  0x2u, 0u },   /*   400   T2                  */
	{  545,  595,  0x3u, 0u },   /*   570   T1+T2               */
	{  702,  752,  0x4u, 0u },   /*   727   T3                  */
	{  843,  893,  0x5u, 0u },   /*   868   T1+T3               */
	{  968, 1018,  0x6u, 0u },   /*   993   T2+T3               */
	{ 1079, 1129,  0x7u, 0u },   /*  1104   T1+T2+T3            */
	{ 1188, 1238,  0x8u, 0u },   /*  1213   T4                  */
	{ 1284, 1334,  0x9u, 0u },   /*  1309   T1+T4               */
	{ 1371, 1421,  0xAu, 0u },   /*  1396   T2+T4               */
	{ 1455, 1505,  0xBu, 0u },   /*  1480   T1+T2+T4            */
	{ 1534, 1584,  0xCu, 0u },   /*  1559   T3+T4               */
	{ 1603, 1653,  0xDu, 0u },   /*  1628   T1+T3+T4            */
	{ 1671, 1719,  0xEu, 0u },   /*  1695   T2+T3+T4            */
	{ 1732, 1778,  0xFu, 0u },   /*  1755   all four            */
	{ 1790, 4095,  0x0u, 1u },   /*  1813   PLAY                */
};

/*
 * THE PLAY ROWS (st71). Everything at or above ST_LADDER_PLAY_FLOOR is PLAY;
 * these say which Track, if any, is down with it.
 *
 * Centres: V = F * G / (1 + G) with F = 3636 (docs/ladder-measured.json,
 * model_refit) and G = g(PLAY) + g(Track), g(v) = v / (F - v) taken from each
 * button's own MEASURED single reading. PLAY alone is measured (1813); the
 * other four are that formula and have not been captured on a device.
 *
 * Widths: the same rule as the Track table -- min(25, 40% of the gap to the
 * nearest state the ladder can physically produce), where the neighbours
 * include the PLAY + two-Track voltages this table does not claim (1968 above
 * PLAY+T2, 2061 above PLAY+T3, 2140 below and 2214 above PLAY+T4).
 * tests/test_ladder.c re-derives every number here.
 */
const st_ladder_band_t st_ladder_play_bands[ST_LADDER_PLAY_ROWS] = {
	/*   lo    hi   mask play        centre  combination        */
	{ 1790, 1834,  0x0u, 1u },   /*  1813   PLAY       measured  */
	{ 1845, 1887,  0x1u, 1u },   /*  1866   PLAY + T1  predicted */
	{ 1900, 1938,  0x2u, 1u },   /*  1919   PLAY + T2  predicted */
	{ 1999, 2033,  0x4u, 1u },   /*  2016   PLAY + T3  predicted */
	{ 2165, 2193,  0x8u, 1u },   /*  2179   PLAY + T4  predicted */
};

void st_ladder_reset(st_ladder_t *l)
{
	l->settled_mask = 0u;
	l->settled_play = false;
	l->play_mask_known = false;
	l->cand_cls     = ST_LADDER_IDLE;
	l->cand_mask    = 0u;
	l->cand_count   = 0u;
}

/* Which PLAY row a reading at or above the PLAY floor names, if any. */
static void classify_play(int raw, uint8_t settled_mask, bool settled_play,
			  st_ladder_read_t *r)
{
	uint32_t i;

	r->cls = ST_LADDER_PLAY;
	r->mask = 0u;
	r->mask_known = false;
	for (i = 0u; i < ST_LADDER_PLAY_ROWS; i++) {
		int lo = (int)st_ladder_play_bands[i].lo;
		int hi = (int)st_ladder_play_bands[i].hi;

		/* Only the row already held is widened, as for the Tracks. The
		 * PLAY-alone row's floor is the PLAY floor itself and is not
		 * moved: what is PLAY at all is decided by the caller. */
		if (settled_play && st_ladder_play_bands[i].mask == settled_mask) {
			if (i != 0u) {
				lo -= ST_LADDER_HYSTERESIS;
			}
			hi += ST_LADDER_HYSTERESIS;
		}
		if (raw >= lo && raw <= hi) {
			r->mask = st_ladder_play_bands[i].mask;
			r->mask_known = true;
			return;
		}
	}
}

st_ladder_read_t st_ladder_classify(int raw, uint8_t settled_mask, bool settled_play)
{
	st_ladder_read_t r = { ST_LADDER_UNKNOWN, 0u, true };
	uint32_t i;

	/* ADC error. NOT idle: a single failed conversion must not drop a chord
	 * the player is still physically holding. */
	if (raw < 0) {
		return r;
	}

	/* Below the floor is idle. CLASSIFICATION is unconditional; the
	 * ST_LADDER_RELEASE_READS confirmation that actually clears a held
	 * state lives in st_ladder_update(), which is the only place any
	 * debounce belongs. */
	if (raw <= ST_LADDER_IDLE_MAX) {
		r.cls = ST_LADDER_IDLE;
		return r;
	}

	for (i = 0u; i < ST_LADDER_ROWS; i++) {
		int lo = (int)st_ladder_bands[i].lo;
		int hi = (int)st_ladder_bands[i].hi;
		bool is_settled_row = st_ladder_bands[i].play
			? settled_play
			: (!settled_play && settled_mask != 0u &&
			   st_ladder_bands[i].mask == settled_mask);

		/* Only the settled row is widened; every other row keeps its
		 * narrow, fail-safe width. */
		if (is_settled_row) {
			lo -= ST_LADDER_HYSTERESIS;
			hi += ST_LADDER_HYSTERESIS;
		}
		if (raw >= lo && raw <= hi) {
			if (st_ladder_bands[i].play) {
				/* st71: PLAY -- and which Track is down with
				 * it, when the voltage says. */
				classify_play(raw, settled_mask, settled_play, &r);
			} else {
				r.cls  = ST_LADDER_TRACKS;
				r.mask = st_ladder_bands[i].mask;
			}
			return r;
		}
	}
	return r;   /* guard zone: unclaimed by design */
}

void st_ladder_update(st_ladder_t *l, int raw)
{
	st_ladder_read_t r = st_ladder_classify(raw, l->settled_mask, l->settled_play);

	if (r.cls == ST_LADDER_UNKNOWN) {
		/* A NON-VOTE, not a veto and not a vote against. Hold the
		 * settled state and leave the pending candidate exactly as it
		 * was.
		 *
		 * It carries no evidence for any particular state, so it must
		 * not be allowed to argue either way. Clearing the candidate
		 * would let 50%-duty coupling stall the decoder forever (the
		 * count would oscillate and never reach the settle threshold),
		 * which is the same class of deadlock the removed slew guard
		 * caused. Eroding it is the same bug with a longer fuse. And it
		 * cannot build a FALSE candidate either: only a positively
		 * in-band reading ever names one, so guard-zone noise can never
		 * accumulate agreement for a mask the player is not holding.
		 * Idle -- which IS evidence -- still clears everything below. */
		return;
	}

	if (r.cls == ST_LADDER_IDLE) {
		/* A CONFIRMED release, not a single sample. One idle reading is
		 * exactly what a coupled dip looks like, and dropping a held
		 * chord on it would make a two-finger solo flicker mid-phrase.
		 * ST_LADDER_RELEASE_READS agreeing idles clear it -- ~16 ms at
		 * main.c's cadence, well inside the response budget, and still
		 * far quicker than the press path because restoring the full
		 * four-stem mix must feel immediate. */
		if (l->settled_mask == 0u && !l->settled_play) {
			l->cand_cls   = ST_LADDER_IDLE;
			l->cand_mask  = 0u;
			l->cand_count = 0u;
			return;
		}
		if (l->cand_cls == ST_LADDER_IDLE) {
			l->cand_count++;
		} else {
			l->cand_cls   = ST_LADDER_IDLE;
			l->cand_mask  = 0u;
			l->cand_count = 1u;
		}
		if (l->cand_count >= ST_LADDER_RELEASE_READS) {
			l->settled_mask = 0u;
			l->settled_play = false;
			l->play_mask_known = false;
			l->cand_count   = 0u;
		}
		return;
	}

	/* st71: A PLAY READING THAT NAMES NO PLAY ROW. PLAY is down -- that is
	 * never in doubt at this voltage -- but which Tracks are under it
	 * cannot be told. As a candidate it carries the mask ST_LADDER_HELD:
	 * "PLAY, and whatever the Tracks were". */
	if (r.cls == ST_LADDER_PLAY && !r.mask_known) {
		r.mask = ST_LADDER_HELD;
	}

	/* Already what we hold: nothing to earn. With PLAY settled, a reading
	 * that cannot name the Tracks is not evidence about them either way
	 * and changes nothing -- the mask is held, exactly as PLAY has always
	 * held it. */
	if ((r.cls == ST_LADDER_PLAY && l->settled_play &&
	     (r.mask == ST_LADDER_HELD ||
	      (l->play_mask_known && r.mask == l->settled_mask))) ||
	    (r.cls == ST_LADDER_TRACKS && !l->settled_play &&
	     r.mask == l->settled_mask)) {
		l->cand_cls   = r.cls;
		l->cand_mask  = r.mask;
		l->cand_count = 0u;
		return;
	}

	if (r.cls == l->cand_cls && r.mask == l->cand_mask) {
		if (++l->cand_count >= ST_LADDER_SETTLE_READS) {
			if (r.cls == ST_LADDER_PLAY) {
				l->settled_play = true;
				if (r.mask != ST_LADDER_HELD) {
					l->settled_mask    = r.mask;
					l->play_mask_known = true;
				} else {
					/* the Tracks keep their last value */
					l->play_mask_known = false;
				}
			} else {
				l->settled_play    = false;
				l->play_mask_known = false;
				l->settled_mask    = r.mask;
			}
			l->cand_count = 0u;
		}
	} else {
		l->cand_cls   = r.cls;
		l->cand_mask  = r.mask;
		l->cand_count = 1u;
	}
}
