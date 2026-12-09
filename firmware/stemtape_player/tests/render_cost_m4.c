/*
 * render_cost_m4.c -- WHAT A RENDER PATH COSTS, on the processor it runs on.
 *
 * Compiles the production cursor, decode, mix and transition-filter code
 * (st_rs_cursor.h, st_planar.h, st_stem_mix.h, st_mash.h) for Cortex-M4 and
 * counts the instructions one 256-frame block takes down each path, in QEMU.
 * st84 exists because of this table: docs/stem-tape-transitions-st84.md, 3.
 *
 * IT IS A COUNT OF INSTRUCTIONS, NOT OF MICROSECONDS. The device's cycle cost
 * depends on its flash, its cache and everything else in the audio block.
 * What the table is good for is its RATIOS, against paths the device has
 * already answered for (the locked and grouped walks are clean on hardware;
 * four independent walks overran at +2 semitones in st65).
 *
 * NOT PART OF CI and not part of the firmware. To run it (arm-none-eabi-gcc,
 * newlib headers, qemu-system-arm):
 *
 *   cd firmware/stemtape_player
 *   arm-none-eabi-gcc -mcpu=cortex-m4 -mthumb -mfloat-abi=soft -Os \
 *       -ffreestanding -nostdlib -Isrc -T tests/render_cost_m4.ld \
 *       tests/render_cost_m4.c src/st_planar.c src/st_sector_v11.c \
 *       src/st_crc32.c src/st_checksum32.c -o /tmp/render_cost.elf -lgcc
 *   qemu-system-arm -M mps2-an386 -cpu cortex-m4 -nographic \
 *       -semihosting-config enable=on,target=native -icount shift=0 \
 *       -kernel /tmp/render_cost.elf
 *
 * With -icount shift=0 one instruction is one nanosecond of virtual time and
 * the board's SysTick runs at 25 MHz, so one tick is 40 instructions.
 */
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include "st_planar.h"
#include "st_rs_cursor.h"
#include "st_stem_mix.h"
#include "st_mash.h"

#define SYST_CSR (*(volatile uint32_t *)0xE000E010u)
#define SYST_RVR (*(volatile uint32_t *)0xE000E014u)
#define SYST_CVR (*(volatile uint32_t *)0xE000E018u)

static int semi(int op, void *arg)
{
	register int r0 __asm__("r0") = op;
	register void *r1 __asm__("r1") = arg;
	__asm__ volatile("bkpt 0xAB" : "+r"(r0) : "r"(r1) : "memory");
	return r0;
}
static void puts0(const char *s) { semi(0x04, (void *)s); }
static void putu(uint32_t v)
{
	char b[12]; int i = 11; b[i] = 0;
	do { b[--i] = (char)('0' + v % 10u); v /= 10u; } while (v);
	puts0(&b[i]);
}

static uint8_t GRP[4][ST_PL_GROUP_BYTES] __attribute__((aligned(4)));
static st11_audio_frame_t PREV;
static bool PV[4];
static uint32_t FRAC[4];
static int16_t OUT[2 * 256];
static st_mash_xf_t XF[4];
static st_mash_xf_prep_t XP;

enum { P_UNITY, P_LOCKED, P_GROUP, P_INDEP, P_MULTI, P_PAIR };

__attribute__((optimize("O2"), noinline, noclone))
static void render(int path, const uint32_t fig[4], const int8_t dirs[4], const uint32_t avail[4],
		   uint32_t rate_q16, const uint32_t mrate[4], uint32_t n, uint32_t xf_mask,
		   const st_stem_mix_prepared_t *prep)
{
	const uint8_t *grp[4] = { GRP[0], GRP[1], GRP[2], GRP[3] };
	uint8_t members[4] = { 0, 0, 0, 0 };
	uint32_t frac[4], cur[4], idx[4], used[4], sp, k;
	const bool multi = path == P_MULTI || path == P_PAIR, unity = path == P_UNITY;
	st_rs_pair_t pp;
	bool pair = false;
	bool locked = false;
	uint32_t g_lead = 0u, group = 0u;

	for (sp = 0; sp < 4; sp++) { frac[sp] = FRAC[sp]; cur[sp] = 0u; }
	if (multi) st_rs_cursor_part(fig, dirs, avail, frac, PV, mrate, members);
	if (path == P_PAIR) pair = st_rs_cursor_pair_begin(&pp, members, fig, dirs, avail, frac, mrate);
	if (path == P_LOCKED) locked = st_rs_cursor_locked(fig, dirs, avail, frac, PV);
	if (path == P_GROUP) group = st_rs_cursor_group(fig, dirs, avail, frac, PV, &g_lead);
	for (k = 0; k < n; k++) {
		st11_audio_frame_t frame;
		int16_t l, r;

		if (unity) {
			st_pl_decode_frame_shared(grp, fig[0] + k, &frame);
		} else if (pair) {
			st11_audio_frame_t nxt;

			st_rs_cursor_pair_fetch(&pp, grp, &nxt);
			if (k == 0u) st_rs_cursor_prime(&nxt, &PREV, PV, false);
			for (sp = 0; sp < 4; sp++) {
				const int32_t pl = PREV.stem_l[sp], pr = PREV.stem_r[sp];
				const int32_t fr = (int32_t)st_rs_cursor_pair_frac(&pp, sp);

				frame.stem_l[sp] = pl + (int32_t)(((int64_t)(nxt.stem_l[sp] - pl) * fr) >> 16);
				frame.stem_r[sp] = pr + (int32_t)(((int64_t)(nxt.stem_r[sp] - pr) * fr) >> 16);
			}
			st_rs_cursor_pair_advance(&pp, grp, &nxt, &PREV);
		} else {
			st11_audio_frame_t nxt;

			if (multi) st_rs_cursor_index_m(fig, dirs, avail, cur, idx, members);
			else if (group != 0u) st_rs_cursor_index_g(fig, dirs, avail, cur, idx, group, g_lead);
			else st_rs_cursor_index(fig, dirs, avail, cur, idx, locked);
			if (multi || group != 0u) st_rs_cursor_fetch_g(grp, idx, &nxt);
			else st_rs_cursor_fetch(grp, idx, &nxt, locked);
			st_rs_cursor_prime(&nxt, &PREV, PV, locked);
			for (sp = 0; sp < 4; sp++) {
				const int32_t pl = PREV.stem_l[sp], pr = PREV.stem_r[sp];

				frame.stem_l[sp] = pl + (int32_t)(((int64_t)(nxt.stem_l[sp] - pl) * (int32_t)frac[sp]) >> 16);
				frame.stem_r[sp] = pr + (int32_t)(((int64_t)(nxt.stem_r[sp] - pr) * (int32_t)frac[sp]) >> 16);
			}
			if (multi) st_rs_cursor_advance_m(grp, fig, dirs, avail, idx, &nxt, mrate, frac, cur, &PREV, members);
			else if (group != 0u) st_rs_cursor_advance_g(grp, fig, dirs, avail, idx, &nxt, rate_q16, frac, cur, &PREV, group, g_lead);
			else st_rs_cursor_advance(grp, fig, dirs, avail, idx, &nxt, rate_q16, frac, cur, &PREV, locked);
		}
		if (xf_mask != 0u) {
			uint32_t xm;

			for (xm = xf_mask; xm != 0u; xm &= xm - 1u) {
				const uint32_t xs = (uint32_t)__builtin_ctz(xm);

				st_mash_xf_frame(&XF[xs], &XP, xs, k, &frame.stem_l[xs], &frame.stem_r[xs]);
			}
		}
		st_stem_mix_frame_prepared_inline(&frame, prep, &l, &r);
		OUT[2 * k] = (int16_t)((l * 256) >> 8);
		OUT[2 * k + 1] = (int16_t)((r * 256) >> 8);
	}
	if (pair) st_rs_cursor_pair_finish(&pp, FRAC, used);
	else if (unity) { for (sp = 0; sp < 4; sp++) PV[sp] = false; }
	else if (group != 0u) st_rs_cursor_finish_g(frac, cur, avail, FRAC, used, group, g_lead);
	else st_rs_cursor_finish(frac, cur, avail, FRAC, used, locked);
}

static void one(const char *name, int path, uint32_t rate, const uint32_t mrate[4], int rev_lane, uint32_t xf_mask)
{
	st_stem_mix_prepared_t prep;
	uint32_t fig[4], avail[4], sp, t0, t1, blk;
	int8_t dirs[4];
	uint32_t total = 0;

	memset(&prep, 0, sizeof(prep));
	for (sp = 0; sp < 4; sp++) prep.gain_q8[sp] = 200;
	for (blk = 0; blk < 8; blk++) {
		for (sp = 0; sp < 4; sp++) {
			dirs[sp] = ((int)sp == rev_lane) ? -1 : 1;
			fig[sp] = (dirs[sp] < 0) ? 500u : 3u;
			avail[sp] = 500u;
			if (blk == 0) { FRAC[sp] = 0; PV[sp] = false; }
		}
		t0 = SYST_CVR;
		render(path, fig, dirs, avail, rate, mrate, 256u, xf_mask, &prep);
		t1 = SYST_CVR;
		if (blk > 0) total += ((t0 - t1) & 0xFFFFFFu) * 40u;
	}
	puts0(name); puts0(": "); putu(total / 7u); puts0(" insn/block, "); putu(total / 7u / 256u); puts0(" /frame\n");
}

void reset_handler(void)
{
	static const uint32_t same[4] = { 75720, 75720, 75720, 75720 };
	static const uint32_t m_a[4] = { 65536, 62415, 62415, 65536 };
	static const uint32_t m_b[4] = { 65536, 68813, 68813, 65536 };
	static const uint32_t m_c[4] = { 72114, 75720, 75720, 72114 };
	static const uint32_t m_d[4] = { 65536, 51000, 51000, 65536 };
	uint32_t i, j;

	for (i = 0; i < 4; i++) for (j = 0; j < ST_PL_GROUP_BYTES; j++) GRP[i][j] = (uint8_t)(j * 7u + i);
	XP.mask = 2; XP.a_q15[1] = 9000; XP.g0_q15[1] = 30000; XP.dg_q15[1] = 100;
	SYST_RVR = 0xFFFFFFu; SYST_CVR = 0; SYST_CSR = 5;
	one("unity                         ", P_UNITY, 65536, same, -1, 0);
	one("locked  +0.5 st               ", P_LOCKED, 67456, same, -1, 0);
	one("locked  +2.5 st               ", P_LOCKED, 75720, same, -1, 0);
	one("locked  -12 st                ", P_LOCKED, 32768, same, -1, 0);
	one("group (1 reversed) +1.5 st    ", P_GROUP, 71468, same, 2, 0);
	one("group (1 reversed) +2.5 st    ", P_GROUP, 75720, same, 2, 0);
	one("indep (4 walks) +1.5 st       ", P_INDEP, 71468, same, -1, 0);
	one("indep (4 walks) +2.0 st       ", P_INDEP, 73562, same, -1, 0);
	one("indep (4 walks) +2.5 st       ", P_INDEP, 75720, same, -1, 0);
	one("st83 mashup 1.000 / 0.952     ", P_MULTI, 65536, m_a, -1, 0);
	one("st83 mashup 1.000 / 1.050     ", P_MULTI, 65536, m_b, -1, 0);
	one("st83 mashup 1.100 / 1.155     ", P_MULTI, 72114, m_c, -1, 0);
	one("st83 mashup 1.000 / 0.778     ", P_MULTI, 65536, m_d, -1, 0);
	one("st83 mashup, a stem crossing  ", P_MULTI, 65536, m_a, -1, 2);
	one("st84 mashup 1.000 / 0.952     ", P_PAIR, 65536, m_a, -1, 0);
	one("st84 mashup 1.000 / 1.050     ", P_PAIR, 65536, m_b, -1, 0);
	one("st84 mashup 1.100 / 1.155     ", P_PAIR, 72114, m_c, -1, 0);
	one("st84 mashup 1.000 / 0.778     ", P_PAIR, 65536, m_d, -1, 0);
	one("st84 mashup, a stem crossing  ", P_PAIR, 65536, m_a, -1, 2);
	one("mashup + a reversed stem      ", P_MULTI, 65536, m_b, 0, 0);
	{ uint32_t blk[2] = { 0x18, 0x20026 }; (void)blk; semi(0x18, (void *)0x20026); }
	for (;;) { }
}

extern uint32_t _estack;
__attribute__((section(".vectors"), used))
static void (*const vectors[])(void) = { (void (*)(void))&_estack, reset_handler };

void *memset(void *d, int c, size_t n) { uint8_t *p = d; while (n--) *p++ = (uint8_t)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { uint8_t *p = d; const uint8_t *q = s; while (n--) *p++ = *q++; return d; }
