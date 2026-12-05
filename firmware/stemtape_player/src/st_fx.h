/*
 * st_fx.h — THE one FX rack. Four effects, one instance, no allocation.
 *
 * PURE: no Zephyr, no malloc, no clock. Host-testable in full.
 *
 * ======================================================================
 * ONE RACK, TWO SCOPES
 * ======================================================================
 * There is exactly one instance of this struct in the firmware. In STEM scope
 * it processes one selected stem before the fader and the mix; in GLOBAL scope
 * it processes the finished audible mix. Moving the target moves this rack --
 * the stem it leaves returns to dry immediately, and no second rack exists to
 * allocate.
 *
 * ======================================================================
 * THE RACK NEVER TOUCHES THE TRANSPORT
 * ======================================================================
 * It is handed samples and hands samples back. It is not given a song
 * position, a stream or a ring, and st69 removed the one thing it used to
 * derive from the playhead (the gate's phase). The stutter repeats audio it
 * captured from its own input; the song keeps playing underneath, unheard on
 * that insertion, and is exactly where it should be when the effect is let
 * go. Nothing here can displace a stem.
 *
 * ======================================================================
 * SIGNAL ORDER IS NOT BUTTON ORDER
 * ======================================================================
 *      source -> Stutter -> Filter -> Distortion -> Echo -> out
 *      T4        T1        T3            T2
 *
 * The stutter is FIRST because it is a source effect: it replaces the incoming
 * audio with a repeating fragment of it, and the three after it keep working
 * on the repeats -- a filter swept over a held stutter is the point. (st68's
 * amplitude gate sat third; a gate chops whatever reaches it, a stutter has to
 * capture before anything else colours the capture.) The echo is LAST so it
 * repeats the completed sound.
 *
 * ======================================================================
 * SAMPLE DOMAIN
 * ======================================================================
 * The rack works in Q23: sign-extended 24-bit, |x| <= 8388607. A stored
 * sample is lifted into it by ST_FX_STEM_SHIFT and the mixed int16 of GLOBAL
 * scope by 8, and both saturate back down on the way out. The two buffers
 * that hold audio across time -- the echo line and the stutter capture --
 * store Q15 int16 mono; see their own notes for what that costs.
 *
 * ======================================================================
 * ONE PARAMETER PER EFFECT, 0..20
 * ======================================================================
 * st_fx_ctl.h owns the gesture and the storage; this file owns the meaning.
 * v = position / 20.
 *
 *   Filter      lowpass, 12 dB/oct, Q 1.25. Cutoff 18000 * 100^-v Hz: wide
 *               open at 0, 1.8 kHz at the default 10, 180 Hz at 20. The
 *               committed reference's own sweep (banks.ts:104), glided.
 *   Echo        repeats of the source UNDER the source. Time by quarter of
 *               the range: 3/4, 1/2, 3/8, 1/4 beat; feedback 0.18 + 0.5 v.
 *               Default 10: 3/8 beat, feedback 0.43 (banks.ts:460-463).
 *   Distortion  tanh saturation, drive 1.5 * 16^v (x1.5 .. x24), with the
 *               output trimmed so a nominal signal leaves as loud as it
 *               arrived. Default 7: x3.96.
 *   Stutter     a captured fragment retriggered. Length by seventh of the
 *               range: 1/8, 1/8T, 1/16, 1/16T, 1/32, 1/32T, 1/64 note.
 *               Default 7: 1/16.
 */

#ifndef ST_FX_H_
#define ST_FX_H_

#include <stdbool.h>
#include <stdint.h>

#include "st_v11_format.h"

#include "st_fx_ctl.h"   /* ST_FX_FILTER/ECHO/DIRT/STUTTER, ST_FX_COUNT, macros */

/* ---- sample domain ---------------------------------------------------- */
#define ST_FX_SHIFT     23
#define ST_FX_FULLSCALE (1 << ST_FX_SHIFT)   /* 8388608 */

/* ---- engagement ------------------------------------------------------- */
/* FX_ENGAGE_S 0.012 at 48 kHz. Sample-level and exact -- not a block count. */
#define ST_FX_ENGAGE_FRAMES 576u
#define ST_FX_WET_SHIFT 15
#define ST_FX_WET_UNITY (1 << ST_FX_WET_SHIFT)   /* 32768 */

/*
 * STORED-SAMPLE DOMAIN -> RACK DOMAIN, derived rather than a literal 8 so it
 * cannot drift from the stored width. At v1.3's 16 bits it is 8; passing a
 * stored sample through unshifted would put it in the bottom 1/256 of the
 * distortion curve, where it is linear -- silent wrongness.
 */
#define ST_FX_STEM_SHIFT (ST_FX_SHIFT - (ST11_PCM_BIT_DEPTH - 1u))
_Static_assert(ST_FX_SHIFT >= (ST11_PCM_BIT_DEPTH - 1u),
		"a stored sample must not be wider than the FX rack's own domain");

/* The most frames one st_fx_process_block() call may be given: one audio
 * block. The per-block glides (filter cutoff, distortion drive) are spread
 * over exactly this many frames. */
#define ST_FX_BLOCK_FRAMES 256u

/* ---- tempo ------------------------------------------------------------ */
/* Unity playback rate, Q16 (st_resample.h's ST_RS_ONE, restated here so this
 * header stays free of the resampler). */
#define ST_FX_RATE_ONE 65536u

/* ---- filter ----------------------------------------------------------- */
/* Glide of the cutoff position, in 1/256ths of a parameter step per block.
 * 12 crosses one step in 21.3 blocks = 114 ms, just under the gesture's
 * 120 ms repeat, so a held Volume button is one continuous sweep and a single
 * tap arrives in about a tenth of a second instead of as a jump. */
#define ST_FX_FILTER_GLIDE_PER_BLOCK 12

/* ---- distortion -------------------------------------------------------- */
/* The first parameter position that evaluates the curve twice per sample
 * (st_fx.c, dirt_run()). Drive there is x5.2. */
#define ST_FX_DIRT_PAIR_FROM 9u

/* ---- echo ------------------------------------------------------------- */
/* 16384 frames, mono, Q15: 32,768 B. A power of two so the two index wraps
 * are masks. It bounds the delay at 341 ms: a division that does not fit at
 * the song's tempo is halved until it does (3/4 beat needs 132 BPM or more;
 * 1/2 beat, 88; 3/8 beat, 66). */
#define ST_FX_ECHO_MAX_FRAMES 16384u
#define ST_FX_ECHO_MASK (ST_FX_ECHO_MAX_FRAMES - 1u)
/* Contract ceiling on the feedback gain, Q31 (0.72). The parameter's own top
 * is 0.68; this is asserted against the table, not relied on at run time. */
#define ST_FX_ECHO_FEEDBACK_MAX_Q31 1546188227
/* How loud the first repeat is against the source, Q31: 0.6 = -4.4 dB. Each
 * later repeat is that times the feedback. */
#define ST_FX_ECHO_SEND_Q31 1288490189

/* ---- stutter ---------------------------------------------------------- */
/* The capture: 8192 frames, mono, Q15 = 16,384 B. It holds a 1/16 note down
 * to 88 BPM and a 1/32 down to 44; a division that does not fit is halved
 * until it does. Mono because stereo at this length is another 16 KB the
 * free-RAM floor does not have -- docs/stem-tape-fx.md has the arithmetic. */
#define ST_FX_STUTTER_FRAMES 8192u
/* The splice between one repeat and the next, in frames: a linear crossfade
 * from the audio that followed the fragment into the fragment's own start.
 * 2.7 ms, and never more than a quarter of the fragment. */
#define ST_FX_STUTTER_SPLICE 128u
/* The shortest fragment admitted. */
#define ST_FX_STUTTER_MIN 256u

/* ---- stage plan bits (st_fx_t.live) ----------------------------------- */
#define ST_FX_LIVE_STUTTER 0x01u
#define ST_FX_LIVE_FILTER  0x02u
#define ST_FX_LIVE_DIRT    0x04u
#define ST_FX_LIVE_ECHO    0x08u

typedef enum {
	ST_FX_STUT_IDLE = 0,
	ST_FX_STUT_FIRST,     /* first pass: heard live, being captured */
	ST_FX_STUT_REPEAT,    /* repeating the capture */
} st_fx_stut_state_t;

/* ---- state ------------------------------------------------------------ */
typedef struct {
	/* engage ramps, one per effect, in BUTTON order */
	uint16_t wet[ST_FX_COUNT];       /* 0..ST_FX_WET_UNITY */
	uint8_t  active;                 /* last active mask seen */
	uint8_t  live;                   /* ST_FX_LIVE_*: stages with work to do */
	uint8_t  macro[ST_FX_COUNT];     /* last parameters seen */
	bool     primed;                 /* parameters have been applied once */
	uint16_t glide_left;             /* frames of per-block glide remaining */

	/* tempo, refreshed once per block */
	uint32_t frames_per_beat;        /* song frames */
	uint32_t rate_q16;               /* playback rate */
	uint32_t beat_out;               /* OUTPUT frames per beat, 0 = no tempo */

	/* filter: TPT state-variable lowpass, per channel */
	int32_t  f_ic1[2], f_ic2[2];     /* integrator states, Q28 */
	int32_t  f_a[3];                 /* a1, a2, a3 in use, Q31 */
	int32_t  f_at[3];                /* this block's target */
	int32_t  f_da[3];                /* per-frame increment toward it */
	int32_t  f_pos;                  /* glide position, parameter << 8 */

	/* distortion */
	int32_t  d_drive, d_drive_t, d_ddrive;   /* Q26 */
	int32_t  d_trim, d_trim_t, d_dtrim;      /* Q25 */
	int32_t  d_prev[2];                      /* last input, for the midpoint */
	int32_t  d_lp1[2], d_lp2[2];             /* the two taming one-poles */

	/* stutter */
	uint8_t  s_state;                /* st_fx_stut_state_t */
	uint32_t s_len;                  /* fragment length captured */
	uint32_t s_play;                 /* length being retriggered, <= s_len */
	uint32_t s_want;                 /* length the parameter asks for */
	uint32_t s_pos;                  /* position inside the current pass */
	uint32_t s_fill;                 /* frames captured so far */
	uint32_t s_cont;                 /* where the previous pass ended: the
					  * splice fades from the audio there */
	uint32_t s_repeats;              /* completed retriggers (diagnostic) */

	/* echo */
	uint32_t e_w;                    /* write index */
	uint32_t e_len;                  /* delay in output frames, 0 = none */
	uint32_t e_len_old;              /* the tap being faded out */
	uint32_t e_xfade;                /* frames of that fade remaining */
	uint32_t e_written;              /* frames written since the line was
					  * last empty, saturating */
	uint32_t e_tail;                 /* frames left to ring after release */
	int32_t  e_fb, e_fb_t, e_dfb;    /* feedback gain in use / target /
					  * per-frame step, Q26 */
	int32_t  e_lp;                   /* damping lowpass state, Q23 */
	int32_t  e_hp;                   /* low-cut state, Q23 */

	int16_t  stutter_buf[ST_FX_STUTTER_FRAMES];   /* Q15 mono */
	int16_t  echo_line[ST_FX_ECHO_MAX_FRAMES];    /* Q15 mono */
} st_fx_t;

void st_fx_reset(st_fx_t *fx);

/*
 * ---- WHAT THE RACK IS DOING, FOR THE LIGHTS (st70, re-ranged in st71) ----
 *
 * One 32-bit word per audio block, read out of state the kernels already
 * keep. Nothing here feeds back into the audio: st_fx_visual() takes the rack
 * const, and a rack that is never asked for it processes every sample exactly
 * as before.
 *
 * What each field is MEASURED from -- the lights are to follow what is heard,
 * not a timer that started with the button:
 *
 *   FILTER   the lowpass's own output state (f_ic2): the filtered signal --
 *            st74: where it stands against its recent peak AND against its
 *            running average, averaged (st_fx_visual() in the .c).
 *   ECHO     the repeats being read back off the delay line during this
 *            block (the taps the kernel read, sampled every 32 frames) and
 *            the last repeat sample it produced.
 *   DIRT     st74: what the distortion is FED (d_prev, the last input
 *            sample of the block, peak-held) against its running average.
 *            (st70..st73: its output state d_lp2 -- which a saturator has
 *            already flattened; see vis_crest() in the .c.)
 *   STUTTER  the retrigger state machine: which pass it is in, how far
 *            through the fragment the playhead is, and how many retriggers
 *            there have been.
 *
 * st71: THE THREE LEVELS ARE RELATIVE, 0..ST_FX_VIS_REL_MAX.
 *
 * st70 published absolute levels and the LED code mapped a fixed -33..-3 dBFS
 * window onto the light. On the device the effect lights were reported as
 * failing: a stem that sits at -25 dBFS moved its light through a fifth of
 * the range, and a quiet one not at all. So each level now carries its own
 * slow reference -- the loudest it has recently been, falling 1.5 dB every 32
 * blocks (about 9 dB/s; every 128 blocks, about 2 dB/s, for the filter, so a
 * parameter sweep outruns it) -- and what is published is where it stands in
 * the 24 dB below that reference. The loudest recent moment is always full
 * brightness, whatever the stem's absolute level; a repeat 10 dB down is 58 %;
 * closing the filter drops the light at once and it finds its range again
 * over the next second or two.
 *
 * Under an absolute floor (-66 dBFS) the answer is 0: silence is dark, not
 * "as loud as it has recently been".
 *
 * st73: THE DISTORTION'S LEVEL IS RELATIVE TO ITS RUNNING AVERAGE INSTEAD
 * (vis_crest() in the .c): a driven signal is flattened by construction and
 * sat at the top of a peak-relative window, so its light was nearly static
 * on the device. A steady signal now reads at the middle of the range, an
 * arriving note above it and a dying one below.
 *
 * The peak holds fall 3 dB per block for the echo (the gap between two
 * repeats must be dark) and 1.5 dB per two blocks for the filter and the
 * distortion (a light that follows the envelope, not the waveform).
 *
 * st71: THE STUTTER'S PHASE SPANS A VISIBLE FLASH. A fragment shorter than
 * about 100 ms retriggers faster than a light can be seen to flash (a 1/64
 * note at 120 BPM is 31 ms), so the phase is taken over 2, 4 or 8 retriggers
 * -- the smallest count that makes one flash at least 100 ms. The flash still
 * starts ON a retrigger and its rate still halves and doubles with the
 * parameter; it is every second or fourth retrigger rather than a blur.
 *
 * COST: one call per block -- eleven loads, a few compares, three CLZ, one
 * divide for the stutter -- and eight bytes of state. Nothing per sample.
 */
#define ST_FX_VIS_LEVEL_MAX 63u      /* st_fx_vis_level(): 1.5 dB steps */
#define ST_FX_VIS_REL_MAX   16u      /* the published window: 24 dB */
#define ST_FX_VIS_LEVEL_FLOOR 20u    /* -66 dBFS: below this is silence */
/* the shortest visible flash period, in output frames (100 ms) */
#define ST_FX_VIS_FLASH_MIN 4800u

typedef struct {
	uint8_t hold[3];                 /* filter, echo, dirt: fast peak hold */
	uint8_t ref[3];                  /* ...and each one's slow reference
					  * (the distortion's: its average) */
	uint8_t tick;                    /* block counter for the slow decays */
	uint8_t avg_f;                   /* st74: the filter's running average,
					  * beside its peak reference */
} st_fx_vis_t;

/* The packed word. Levels are 0..ST_FX_VIS_REL_MAX. */
#define ST_FX_VIS_FILTER(w)     ((uint8_t)((w) & 0x1Fu))
#define ST_FX_VIS_ECHO(w)       ((uint8_t)(((w) >> 5) & 0x1Fu))
#define ST_FX_VIS_DIRT(w)       ((uint8_t)(((w) >> 10) & 0x1Fu))
/* how far through one visible flash the stutter is, in sixteenths */
#define ST_FX_VIS_STUT_PHASE(w) ((uint8_t)(((w) >> 15) & 0xFu))
/* st_fx_stut_state_t */
#define ST_FX_VIS_STUT_STATE(w) ((uint8_t)(((w) >> 19) & 0x3u))
/* which effects have work to do, in BUTTON order (bit ST_FX_FILTER, ...) --
 * an echo still ringing after release is live here and nowhere else */
#define ST_FX_VIS_LIVE(w)       ((uint8_t)(((w) >> 21) & 0xFu))
/* completed retriggers, low four bits */
#define ST_FX_VIS_STUT_COUNT(w) ((uint8_t)(((w) >> 25) & 0xFu))
/* retriggers per visible flash: 1, 2, 4 or 8, as a shift */
#define ST_FX_VIS_STUT_DIV(w)   ((uint8_t)(((w) >> 29) & 0x3u))

/* |x| in Q23 -> 0..ST_FX_VIS_LEVEL_MAX, 1.5 dB per step (four per octave). */
uint8_t st_fx_vis_level(int32_t x);

/*
 * st74: THE WORD IS WRITTEN 187 TIMES A SECOND AND READ ABOUT 40.
 *
 * Until st74 the lights took whichever word was current when they next drew.
 * The three peak holds fall between blocks by design -- the echo's by 3 dB a
 * block, so that the gap between two repeats is dark -- which means a repeat
 * that arrived a few blocks before the lights looked was shown several dB
 * down, in a 24 dB window, under a square law. Measured on the production
 * rack at a 25 ms cadence from every phase the two clocks can stand in
 * (tests/test_led_compose_gate.c): an 11 ms sound's first repeat, a flash of
 * 255, was drawn anywhere from 167 to 255; its second, 187, anywhere from 75;
 * and its third, from some phases, not at all. Each repeat's flash was a
 * different height for no musical reason. The stem meters never had this
 * problem: they are a peak the audio thread accumulates and the lights read
 * and clear.
 *
 * This is that, for the word. The audio thread folds each block's word into
 * a second, held one with st_fx_vis_merge() -- the three LEVELS are the
 * larger of the two, everything else is the newer -- and the lights read and
 * clear the held one, then merge it once more with the current word, so a
 * look that lands twice inside one block cannot read an emptied hold as
 * silence. A flash is as high as it was, once, on the next frame drawn.
 */
static inline uint32_t st_fx_vis_merge(uint32_t held, uint32_t w)
{
	const uint32_t f0 = held & 0x1Fu, f1 = w & 0x1Fu;
	const uint32_t e0 = (held >> 5) & 0x1Fu, e1 = (w >> 5) & 0x1Fu;
	const uint32_t d0 = (held >> 10) & 0x1Fu, d1 = (w >> 10) & 0x1Fu;

	return (w & ~0x7FFFu) | (f0 > f1 ? f0 : f1) | ((e0 > e1 ? e0 : e1) << 5) |
	       ((d0 > d1 ? d0 : d1) << 10);
}

/* Once per audio block, after the block's last st_fx_process_block(). Returns
 * 0, and clears its state, when the rack is not running. */
uint32_t st_fx_visual(const st_fx_t *fx, st_fx_vis_t *v);

/*
 * Once per audio block. Latches the active mask and the four parameters,
 * recomputes the tempo-derived lengths, and moves the glides one block on.
 *
 * `frames_per_beat` is in SONG frames (the STIX record's tempo); `rate_q16`
 * is the playback rate (65536 = unity), so the echo and the stutter follow
 * the tempo that is actually heard when the pitch is moved. 0 for
 * `frames_per_beat` means no trustworthy tempo: the two tempo-locked effects
 * pass their input through rather than invent a grid.
 */
void st_fx_prepare(st_fx_t *fx, uint32_t frames_per_beat, uint32_t rate_q16,
		    uint8_t active_mask, const uint8_t macro[ST_FX_COUNT]);

/*
 * True when the rack has anything to do. When this is false the caller must
 * skip the rack entirely -- that is what keeps FX off the CPU budget when
 * nothing is engaged.
 */
bool st_fx_running(const st_fx_t *fx);

/*
 * A RUN OF FRAMES, in place: `io` is n interleaved L,R pairs, Q23 in and Q23
 * out, n <= ST_FX_BLOCK_FRAMES. Splitting a block into runs of any lengths
 * gives the same samples as one call for the whole block.
 */
void st_fx_process_block(st_fx_t *fx, int32_t *io, uint32_t n);

/* ---- exposed for the gates -------------------------------------------- */
/* The saturation curve at a given drive (Q26) and trim (Q25): Q23 -> Q23. */
int32_t st_fx_shape_dirt(int32_t x_q23, int32_t drive_q26, int32_t trim_q25);
/* The tables a parameter position selects. */
int32_t  st_fx_dirt_drive_q26(uint8_t macro);
int32_t  st_fx_dirt_trim_q25(uint8_t macro);
int32_t  st_fx_filter_g_q28(uint8_t macro);
int32_t  st_fx_echo_feedback_q31(uint8_t macro);
/* The echo delay and stutter fragment, in output frames, a parameter gives at
 * `beat_out` output frames per beat (0 = no tempo). */
uint32_t st_fx_echo_frames(uint8_t macro, uint32_t beat_out);
uint32_t st_fx_stutter_frames(uint8_t macro, uint32_t beat_out);

#endif /* ST_FX_H_ */
