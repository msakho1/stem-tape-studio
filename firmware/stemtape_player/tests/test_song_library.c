/*
 * test_song_library.c -- the multi-song library against a RAM disk that can
 * lose power (st78).
 *
 * Links the production st_lib.c / st_lib_proto.c / st_ab_session.c. Every
 * transaction is run to completion and then re-run with the power cut at
 * EVERY write it makes, in three flavours (the write never lands, lands
 * torn, lands as garbage). After each cut the disk is mounted from cold and
 * the library must be exactly the one before the transaction or exactly the
 * one after it -- never a third thing -- and every song it lists must still
 * hash to its record.
 *
 * Nothing here is a model of the eMMC's timing or its real failure modes:
 * it is a model of "a block write either happened, did not, or was
 * damaged", which is what the commit design claims to survive.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "st_checksum32.h"
#include "st_crc32.h"
#include "st_lib.h"
#include "st_lib_proto.h"
#include "st_planar.h"

static int g_checks, g_failures, g_cases;

#define CHECK(cond, ...) do { \
	g_checks++; \
	if (!(cond)) { \
		g_failures++; \
		printf("  FAIL %s:%d: ", __FILE__, __LINE__); \
		printf(__VA_ARGS__); \
		printf("\n"); \
	} \
} while (0)
#define RUN(fn) do { g_cases++; printf("\n-- %s\n", #fn); fn(); } while (0)

/* ---- the device ------------------------------------------------------- */

#define BASE         4096u
#define POOL_SECTORS 80u                       /* 40 + 40, as the layout splits it */
#define DEV_BLOCKS   (BASE + 16u + POOL_SECTORS * 16u)

enum { CUT_NONE = 0, CUT_DROP, CUT_TORN, CUT_GARBAGE };

static uint8_t  disk[DEV_BLOCKS][512];
static uint32_t d_writes;          /* writes attempted since arm */
static int32_t  d_cut_at = -1;     /* the write index that loses power, or -1 */
static int      d_cut_kind;
static bool     d_dead;            /* power is gone: everything fails */
static uint32_t d_flushes;
static uint32_t d_kicks;
static uint32_t d_song_block_writes;  /* writes that landed in the song pool */
static int32_t  d_lie_at = -1;     /* the write index that lands wrong but reports success */

static bool d_read(void *ctx, uint32_t block, uint8_t *buf, uint32_t n)
{
	(void)ctx;
	if (d_dead || block + n > DEV_BLOCKS) {
		return false;
	}
	memcpy(buf, disk[block], (size_t)n * 512u);
	return true;
}

static bool d_write(void *ctx, uint32_t block, const uint8_t *buf, uint32_t n)
{
	uint32_t i;

	(void)ctx;
	if (d_dead || block + n > DEV_BLOCKS) {
		return false;
	}
	for (i = 0; i < n; i++) {
		if (d_cut_at >= 0 && (int32_t)d_writes == d_cut_at) {
			if (d_cut_kind == CUT_TORN) {
				memcpy(disk[block + i], buf + i * 512u, 200u);
			} else if (d_cut_kind == CUT_GARBAGE) {
				uint32_t k;

				for (k = 0; k < 512u; k++) {
					disk[block + i][k] = (uint8_t)(0xA5u ^ (k * 7u));
				}
			}
			d_dead = true;
			return false;
		}
		memcpy(disk[block + i], buf + i * 512u, 512u);
		if (d_lie_at >= 0 && (int32_t)d_writes == d_lie_at) {
			disk[block + i][77] ^= 0x20u;     /* one bit, silently */
		}
		d_writes++;
		if (block + i >= BASE + 16u) {
			d_song_block_writes++;
		}
	}
	return true;
}

static bool d_flush(void *ctx)
{
	(void)ctx;
	if (d_dead) {
		return false;
	}
	d_flushes++;
	return true;
}

static void d_kick(void *ctx)
{
	(void)ctx;
	d_kicks++;
}

static const st_lib_io_t IO = { d_read, d_write, d_flush, d_kick, NULL };

static void arm(int32_t cut_at, int kind)
{
	d_writes = 0u;
	d_cut_at = cut_at;
	d_cut_kind = kind;
	d_dead = false;
	d_lie_at = -1;
}

static void power_on(void)
{
	arm(-1, CUT_NONE);
}

/* ---- the rig ---------------------------------------------------------- */

static st11_region_layout_t LAYOUT;
static st_lib_t            lib;
static st_lib_upload_t     up;
static st_lib_verify_t     ver;
static st_lib_xfer_stats_t stats;
static uint8_t             work[ST11_SECTOR_BYTES];
static st_lib_proto_t      P;

static void mount(void)
{
	st_lib_mount(&lib, &IO, work, &LAYOUT);
	st_lib_upload_abort(&up);
	memset(&ver, 0, sizeof(ver));
	memset(&stats, 0, sizeof(stats));
	P.lib = &lib;
	P.up = &up;
	P.verify = &ver;
	P.stats = &stats;
	P.io = &IO;
	P.work = work;
	P.device_blocks = DEV_BLOCKS;
	P.build_tag = "st78";
	P.changed = false;
}

static void blank_device(void)
{
	memset(disk, 0, sizeof(disk));
	power_on();
	(void)st11_storage_layout_compute(BASE, DEV_BLOCKS - BASE, &LAYOUT);
	mount();
}

/* ---- songs ------------------------------------------------------------ */

typedef struct {
	uint32_t seed;
	uint32_t frames;
} songdef_t;

static int16_t pcm(uint32_t seed, uint32_t stem, uint32_t frame, uint32_t ch)
{
	uint32_t x = seed * 2654435761u + stem * 40503u + frame * 2246822519u + ch * 97u;

	x ^= x >> 15;
	x *= 2246822519u;
	x ^= x >> 13;
	return (int16_t)(x & 0xFFFFu);
}

/* Writes group `g` of `stem` (2048 bytes). Pad frames are zero. */
static void build_group(const songdef_t *d, uint32_t stem, uint32_t g, uint8_t *out)
{
	uint32_t f;

	memset(out, 0, ST_PL_GROUP_BYTES);
	st_pl_write_header(out, stem, g);
	for (f = 0; f < ST_PL_FRAMES_PER_GROUP; f++) {
		const uint32_t frame = g * ST_PL_FRAMES_PER_GROUP + f;
		uint8_t *o = out + st_pl_frame_off(f);
		int16_t l, r;

		if (frame >= d->frames) {
			break;
		}
		l = pcm(d->seed, stem, frame, 0u);
		r = pcm(d->seed, stem, frame, 1u);
		o[0] = (uint8_t)l;
		o[1] = (uint8_t)((uint16_t)l >> 8);
		o[2] = (uint8_t)r;
		o[3] = (uint8_t)((uint16_t)r >> 8);
	}
}

/* Transport sector `seq` of the song image (4 groups, stem-major). */
static void build_sector(const songdef_t *d, uint32_t seq, uint8_t *out)
{
	const uint32_t groups = st_pl_groups_for_frames(d->frames);
	uint32_t i;

	for (i = 0; i < ST_PL_GROUPS_PER_SECTOR; i++) {
		const uint32_t gi = seq * ST_PL_GROUPS_PER_SECTOR + i;

		build_group(d, gi / groups, gi % groups, out + i * ST_PL_GROUP_BYTES);
	}
}

static void describe(const songdef_t *d, st_lib_song_t *s, const char *title)
{
	uint32_t stem, f;
	uint8_t digest[16];

	memset(s, 0, sizeof(*s));
	s->frames = d->frames;
	s->sector_count = st_pl_groups_for_frames(d->frames);
	s->block_count = s->sector_count * 16u;
	s->sample_rate = 48000u;
	s->channels = 2u;
	s->bit_depth = 16u;
	s->bpm_q8 = (100u + d->seed) << 8;
	s->downbeat_frame = d->seed % 100u;
	s->format_major = 1u;
	s->format_minor = 3u;
	for (stem = 0; stem < 4u; stem++) {
		uint32_t h = ST_CHECKSUM32_INIT;

		for (f = 0; f < d->frames; f++) {
			uint8_t b[4];
			const int16_t l = pcm(d->seed, stem, f, 0u), r = pcm(d->seed, stem, f, 1u);

			b[0] = (uint8_t)l;
			b[1] = (uint8_t)((uint16_t)l >> 8);
			b[2] = (uint8_t)r;
			b[3] = (uint8_t)((uint16_t)r >> 8);
			h = st_checksum32_update(h, b, 4u);
		}
		s->stem_checksums[stem] = h;
		s->original_frames[stem] = d->frames;
		digest[4u * stem] = (uint8_t)h;
		digest[4u * stem + 1u] = (uint8_t)(h >> 8);
		digest[4u * stem + 2u] = (uint8_t)(h >> 16);
		digest[4u * stem + 3u] = (uint8_t)(h >> 24);
	}
	s->song_checksum = st_checksum32_compute(digest, sizeof(digest));
	memset(s->content_id, (int)(0x40u + d->seed), sizeof(s->content_id));
	strncpy((char *)s->title, title, sizeof(s->title) - 1u);
	strncpy((char *)s->artist, "Test Artist", sizeof(s->artist) - 1u);
}

/* What main.c's 'U' handler does for one sector: bounds, write, read back,
 * hash. Returns false if the library refused or the device failed. */
static bool put_sector(const songdef_t *d, uint32_t seq, uint32_t dest_block, bool corrupt)
{
	static uint8_t sec[ST11_SECTOR_BYTES];

	build_sector(d, seq, sec);
	if (corrupt) {
		sec[ST_PL_HEADER_BYTES + 17u] ^= 0x01u;   /* one PCM bit */
	}
	if (!st_lib_upload_allows(&up, dest_block, 16u)) {
		return false;
	}
	if (!IO.write(NULL, dest_block, sec, 16u) || !IO.read(NULL, dest_block, sec, 16u)) {
		return false;
	}
	st_lib_upload_sector(&up, seq, sec);
	return true;
}

/* A whole upload through the library API. position 0xFFFF = append. */
static st_lib_status_t upload(const songdef_t *d, const char *title, uint32_t replace_id,
			      uint32_t position, uint32_t *id_out)
{
	st_lib_song_t s;
	st_lib_status_t st;
	uint32_t seq;

	describe(d, &s, title);
	st = st_lib_upload_begin(&lib, &up, &IO, work, s.block_count, replace_id);
	if (st != ST_LIB_OK) {
		return st;
	}
	for (seq = 0; seq < s.sector_count; seq++) {
		if (!put_sector(d, seq, up.start + seq * 16u, false)) {
			return ST_LIB_ERR_IO;
		}
	}
	st = st_lib_upload_commit(&lib, &up, &IO, work, &s, position);
	if (st == ST_LIB_OK && id_out != NULL) {
		*id_out = s.song_id;
	}
	return st;
}

/* Re-hash a listed song from the disk, through the protocol's VERIFY. */
static bool song_audio_ok(uint32_t song_id)
{
	uint8_t req[8], resp[ST_LIBP_MAX_PAYLOAD];
	uint32_t len;
	int guard;

	memset(req, 0, sizeof(req));
	req[0] = (uint8_t)song_id;
	req[1] = (uint8_t)(song_id >> 8);
	req[4] = 7u;        /* seven sectors a call: forces several calls */
	req[6] = 1u;        /* restart */
	for (guard = 0; guard < 1000; guard++) {
		if (st_lib_proto_handle(&P, ST_LIBP_OP_VERIFY, req, 8u, resp, &len) != ST_LIB_OK) {
			return false;
		}
		req[6] = 0u;
		if (resp[0] != ST_LIBP_VERIFY_RUNNING) {
			return resp[0] == ST_LIBP_VERIFY_PASSED;
		}
	}
	return false;
}

/* st_lib_reorder() takes ids as they arrive on the wire. */
static st_lib_status_t reorder(const uint32_t *ids, uint32_t n)
{
	uint8_t le[4u * ST_LIB_MAX_SONGS];
	uint32_t i;

	for (i = 0; i < n && i < ST_LIB_MAX_SONGS; i++) {
		le[4u * i] = (uint8_t)ids[i];
		le[4u * i + 1u] = (uint8_t)(ids[i] >> 8);
		le[4u * i + 2u] = (uint8_t)(ids[i] >> 16);
		le[4u * i + 3u] = (uint8_t)(ids[i] >> 24);
	}
	return st_lib_reorder(&lib, &IO, work, le, n);
}

/* ---- snapshots: "the library is exactly this" ------------------------- */

typedef struct {
	uint8_t  mode;
	uint32_t count;
	uint32_t ids[ST_LIB_MAX_SONGS];
	uint32_t starts[ST_LIB_MAX_SONGS];
	uint32_t blocks[ST_LIB_MAX_SONGS];
	uint32_t sums[ST_LIB_MAX_SONGS];
} snap_t;

static void snap(snap_t *s)
{
	uint32_t i;

	memset(s, 0, sizeof(*s));
	s->mode = lib.mode;
	s->count = lib.song_count;
	for (i = 0; i < lib.song_count; i++) {
		st_lib_song_t song;

		s->ids[i] = st_lib_id_at(&lib, i);
		if (st_lib_get_song(&lib, &IO, work, i, &song) == ST_LIB_OK) {
			s->starts[i] = song.start_block;
			s->blocks[i] = song.block_count;
			s->sums[i] = song.song_checksum;
		}
	}
}

static bool snap_eq(const snap_t *a, const snap_t *b)
{
	return memcmp(a, b, sizeof(*a)) == 0;
}

static bool every_song_verifies(void)
{
	uint32_t i;

	for (i = 0; i < lib.song_count; i++) {
		if (!song_audio_ok(st_lib_id_at(&lib, i))) {
			return false;
		}
	}
	return true;
}

/*
 * THE SWEEP. `txn` is run once on a copy of the disk to learn the after
 * state and how many writes it makes; then once per write, per flavour,
 * with the power cut there.
 */
static uint8_t disk0[DEV_BLOCKS][512];

static int g_sweep_closed;   /* cut points that failed closed (see below) */

/* `closed_ok`: a cut may also leave the device CORRUPT with no songs. That
 * is only ever legitimate for the very first catalog header on storage
 * that has never held a library -- there is nothing to fall back to and
 * nothing to lose -- and the case that allows it says so. */
static void sweep_x(const char *name, st_lib_status_t (*txn)(void), bool closed_ok)
{
	snap_t before, after, got;
	uint32_t writes, k;
	int kind, third = 0, points = 0, became_after = 0, stayed_before = 0;

	g_sweep_closed = 0;

	memcpy(disk0, disk, sizeof(disk));
	power_on();
	mount();
	snap(&before);
	CHECK(txn() == ST_LIB_OK, "%s: the uninterrupted transaction succeeds", name);
	writes = d_writes;
	mount();
	snap(&after);
	CHECK(!snap_eq(&before, &after), "%s: the transaction changes the library", name);
	CHECK(every_song_verifies(), "%s: every song verifies after the transaction", name);

	for (kind = CUT_DROP; kind <= CUT_GARBAGE; kind++) {
		for (k = 0; k < writes; k++) {
			memcpy(disk, disk0, sizeof(disk));
			power_on();
			mount();
			arm((int32_t)k, kind);
			(void)txn();
			power_on();
			mount();
			snap(&got);
			points++;
			if (snap_eq(&got, &before)) {
				stayed_before++;
			} else if (snap_eq(&got, &after)) {
				became_after++;
			} else if (closed_ok && got.mode == ST_LIB_MODE_CORRUPT && got.count == 0u) {
				g_sweep_closed++;
			} else {
				third++;
				printf("  %s: cut at write %u kind %d left a THIRD state "
				       "(mode %u count %u)\n", name, (unsigned)k, kind,
				       (unsigned)got.mode, (unsigned)got.count);
			}
			if (!every_song_verifies()) {
				third++;
				printf("  %s: cut at write %u kind %d left a song that "
				       "does not verify\n", name, (unsigned)k, kind);
			}
		}
	}
	CHECK(third == 0, "%s: %d of %d cut points left neither before nor after", name, third,
	      points);
	CHECK(stayed_before > 0, "%s: some cut left the library as it was", name);
	printf("  %s: %u writes, %d cut points, %d stayed, %d committed, %d torn\n", name,
	       (unsigned)writes, points, stayed_before, became_after, third);

	/* leave the disk in the after state for whoever is next */
	memcpy(disk, disk0, sizeof(disk));
	power_on();
	mount();
	(void)txn();
	mount();
}

static void sweep(const char *name, st_lib_status_t (*txn)(void))
{
	sweep_x(name, txn, false);
}

/* ---- fixtures --------------------------------------------------------- */

static const songdef_t SA = { 1u, 510u * 6u };        /* 6 sectors  */
static const songdef_t SB = { 2u, 510u * 4u + 37u };  /* 5 sectors, ragged */
static const songdef_t SC = { 3u, 510u * 9u };        /* 9 sectors  */
static const songdef_t SD = { 4u, 510u * 3u - 1u };   /* 3 sectors  */
static const songdef_t SBIG = { 9u, 510u * 60u };     /* 60 sectors */

static uint32_t id_a, id_b, id_c;

static void library_of_three(void)
{
	blank_device();
	CHECK(st_lib_init(&lib, &IO, work, 0u) == ST_LIB_OK, "init");
	CHECK(upload(&SA, "Alpha", 0u, 0xFFFFu, &id_a) == ST_LIB_OK, "upload A");
	CHECK(upload(&SB, "Bravo", 0u, 0xFFFFu, &id_b) == ST_LIB_OK, "upload B");
	CHECK(upload(&SC, "Charlie", 0u, 0xFFFFu, &id_c) == ST_LIB_OK, "upload C");
}

/* ---- cases ------------------------------------------------------------ */

static void test_blank_device_mounts_as_empty_legacy(void)
{
	st_lib_space_t sp;

	blank_device();
	CHECK(lib.mode == ST_LIB_MODE_LEGACY, "a blank device is LEGACY, not a library");
	CHECK(lib.legacy_blank == 1u, "and its A/B index is reported blank");
	CHECK(lib.song_count == 0u, "with no songs");
	CHECK(d_writes == 0u, "mounting writes nothing");
	st_lib_space(&lib, &sp);
	CHECK(sp.total_blocks == POOL_SECTORS * 16u, "pool is both regions: %u",
	      (unsigned)sp.total_blocks);
	CHECK(sp.free_blocks == sp.total_blocks && sp.largest_free_blocks == sp.total_blocks,
	      "all of it free, in one extent");
	CHECK(st_lib_delete(&lib, &IO, work, 1u) == ST_LIB_ERR_NOT_LIBRARY,
	      "no catalog operation works before INIT");
	CHECK(st_lib_upload_begin(&lib, &up, &IO, work, 96u, 0u) == ST_LIB_ERR_NOT_LIBRARY,
	      "and no library upload opens");
	CHECK(d_writes == 0u, "none of which wrote");
}

static void test_init_and_store_several_songs(void)
{
	st_lib_space_t sp;
	st_lib_song_t s;
	uint32_t i;

	library_of_three();
	CHECK(lib.mode == ST_LIB_MODE_LIBRARY, "the device is a library");
	CHECK(lib.song_count == 3u, "three songs");
	CHECK(id_a != id_b && id_b != id_c && id_a != id_c && id_a != 0u, "three distinct ids");
	CHECK(st_lib_id_at(&lib, 0u) == id_a && st_lib_id_at(&lib, 1u) == id_b &&
	      st_lib_id_at(&lib, 2u) == id_c, "in upload order");
	st_lib_space(&lib, &sp);
	CHECK(sp.used_blocks == (6u + 5u + 9u) * 16u, "used = the three extents: %u",
	      (unsigned)sp.used_blocks);
	CHECK(sp.free_blocks == sp.total_blocks - sp.used_blocks, "free = total - used");
	CHECK(sp.largest_free_blocks == sp.free_blocks, "unfragmented: one free extent");

	mount();    /* from cold */
	CHECK(lib.mode == ST_LIB_MODE_LIBRARY && lib.song_count == 3u, "survives a remount");
	for (i = 0; i < 3u; i++) {
		CHECK(st_lib_get_song(&lib, &IO, work, i, &s) == ST_LIB_OK, "record %u reads", (unsigned)i);
		CHECK((s.start_block - lib.pool_start) % 16u == 0u, "extent %u sector aligned", (unsigned)i);
	}
	CHECK(st_lib_get_song(&lib, &IO, work, 1u, &s) == ST_LIB_OK &&
	      strcmp((const char *)s.title, "Bravo") == 0 && s.frames == SB.frames &&
	      s.bpm_q8 == (102u << 8) && s.song_id == id_b, "metadata round-trips (title, frames, BPM, id)");
	CHECK(every_song_verifies(), "all three hash to their records from the disk");
	CHECK(st_lib_get_song(&lib, &IO, work, 3u, &s) == ST_LIB_ERR_NOT_FOUND, "no fourth song");
}

static void test_ids_are_stable_and_never_reused(void)
{
	uint32_t ids[3], id_new;

	library_of_three();
	ids[0] = id_c;
	ids[1] = id_a;
	ids[2] = id_b;
	CHECK(reorder(ids, 3u) == ST_LIB_OK, "reorder");
	CHECK(st_lib_pos_of_id(&lib, id_a) == 1 && st_lib_pos_of_id(&lib, id_c) == 0,
	      "ids follow their songs through a reorder");
	CHECK(st_lib_delete(&lib, &IO, work, id_b) == ST_LIB_OK, "delete B");
	CHECK(upload(&SD, "Delta", 0u, 0xFFFFu, &id_new) == ST_LIB_OK, "upload D");
	CHECK(id_new != id_a && id_new != id_b && id_new != id_c, "a deleted id is not handed out again");
	CHECK(id_new > id_c, "ids only go up");
	mount();
	CHECK(st_lib_pos_of_id(&lib, id_new) == 2 && st_lib_pos_of_id(&lib, id_b) < 0,
	      "and that is what a cold mount sees");
}

static void test_reorder_moves_no_audio(void)
{
	uint32_t ids[3];
	snap_t before, after;
	uint32_t writes_before;

	library_of_three();
	snap(&before);
	d_song_block_writes = 0u;
	writes_before = d_writes;
	ids[0] = id_b;
	ids[1] = id_c;
	ids[2] = id_a;
	CHECK(reorder(ids, 3u) == ST_LIB_OK, "reorder");
	CHECK(d_song_block_writes == 0u, "not one block of the song pool was written");
	CHECK(d_writes - writes_before <= 4u, "a reorder is a handful of metadata writes: %u",
	      (unsigned)(d_writes - writes_before));
	mount();
	snap(&after);
	CHECK(after.ids[0] == id_b && after.ids[1] == id_c && after.ids[2] == id_a, "new order persisted");
	CHECK(after.starts[2] == before.starts[0] && after.starts[0] == before.starts[1],
	      "every extent is where it was");
	CHECK(every_song_verifies(), "and every song still verifies");

	ids[0] = id_a;
	ids[1] = id_a;
	ids[2] = id_b;
	CHECK(reorder(ids, 3u) == ST_LIB_ERR_BAD_ORDER, "a duplicate is refused");
	ids[1] = 999u;
	CHECK(reorder(ids, 3u) == ST_LIB_ERR_BAD_ORDER, "an unknown id is refused");
	CHECK(reorder(ids, 2u) == ST_LIB_ERR_BAD_ORDER, "a short list is refused");
}

static void test_delete_frees_space_and_best_fit_reuses_it(void)
{
	static const songdef_t SE = { 5u, 510u * 4u };   /* 4 sectors */
	st_lib_space_t sp;
	st_lib_song_t s;
	uint32_t id_new, id_dd, id_e, start_b, start_d;

	library_of_three();
	CHECK(upload(&SD, "Delta", 0u, 0xFFFFu, &id_dd) == ST_LIB_OK, "upload D (3 sectors)");
	CHECK(upload(&SE, "Echo", 0u, 0xFFFFu, &id_e) == ST_LIB_OK, "upload E (4 sectors)");
	/* A[0,6) B[6,11) C[11,20) D[20,23) E[23,27) */
	CHECK(st_lib_get_song(&lib, &IO, work, 1u, &s) == ST_LIB_OK, "B reads");
	start_b = s.start_block;
	CHECK(st_lib_get_song(&lib, &IO, work, 3u, &s) == ST_LIB_OK, "D reads");
	start_d = s.start_block;
	CHECK(st_lib_delete(&lib, &IO, work, id_b) == ST_LIB_OK, "delete B: a 5-sector hole, low");
	CHECK(st_lib_delete(&lib, &IO, work, id_dd) == ST_LIB_OK, "delete D: a 3-sector hole, higher");
	st_lib_space(&lib, &sp);
	CHECK(sp.used_blocks == (6u + 9u + 4u) * 16u, "their blocks are free again");
	CHECK(sp.largest_free_blocks == sp.total_blocks - 27u * 16u,
	      "largest extent is the tail, not either hole");
	CHECK(sp.free_blocks == sp.largest_free_blocks + 8u * 16u, "fragmented: free > largest");
	/* A 3-sector song fits both holes and the tail. First fit would take
	 * the low 5-sector hole and leave 2 useless sectors; best fit takes the
	 * hole it fills exactly. */
	CHECK(upload(&SD, "Delta again", 0u, 0xFFFFu, &id_new) == ST_LIB_OK, "upload a 3-sector song");
	CHECK(st_lib_get_song(&lib, &IO, work, (uint32_t)st_lib_pos_of_id(&lib, id_new), &s) == ST_LIB_OK &&
	      s.start_block == start_d,
	      "it went into the 3-sector hole (best fit), not the lower 5-sector one");
	CHECK(s.start_block != start_b, "the 5-sector hole is still whole");
	st_lib_space(&lib, &sp);
	CHECK(sp.free_blocks == sp.largest_free_blocks + 5u * 16u, "one 5-sector hole left, plus the tail");
	CHECK(every_song_verifies(), "every song verifies");
	CHECK(st_lib_delete(&lib, &IO, work, 4242u) == ST_LIB_ERR_NOT_FOUND, "deleting nothing is refused");
	(void)id_e;
}

static void test_full_storage_and_too_many_songs(void)
{
	uint32_t i, id;
	static const songdef_t one = { 77u, 510u };     /* 1 sector */

	blank_device();
	CHECK(st_lib_init(&lib, &IO, work, 0u) == ST_LIB_OK, "init");
	CHECK(upload(&SBIG, "Big", 0u, 0xFFFFu, &id) == ST_LIB_OK, "60 of 80 sectors");
	CHECK(st_lib_upload_begin(&lib, &up, &IO, work, 21u * 16u, 0u) == ST_LIB_ERR_NO_SPACE,
	      "21 sectors do not fit in 20");
	CHECK(!up.open, "and no upload was opened");
	CHECK(st_lib_upload_begin(&lib, &up, &IO, work, 20u * 16u, 0u) == ST_LIB_OK, "20 do");
	st_lib_upload_abort(&up);
	CHECK(st_lib_upload_begin(&lib, &up, &IO, work, 0u, 0u) == ST_LIB_ERR_BAD_ARG, "zero blocks is refused");
	CHECK(st_lib_upload_begin(&lib, &up, &IO, work, 24u, 0u) == ST_LIB_ERR_BAD_ARG, "a partial sector is refused");
	/* Replacing needs room for the new copy while the old one stays. */
	CHECK(st_lib_upload_begin(&lib, &up, &IO, work, 60u * 16u, id) == ST_LIB_ERR_NO_SPACE,
	      "replacing a 60-sector song in 20 free sectors is refused");

	blank_device();
	CHECK(st_lib_init(&lib, &IO, work, 0u) == ST_LIB_OK, "init");
	for (i = 0; i < ST_LIB_MAX_SONGS; i++) {
		if (upload(&one, "x", 0u, 0xFFFFu, &id) != ST_LIB_OK) {
			break;
		}
	}
	CHECK(i == ST_LIB_MAX_SONGS, "%u one-sector songs stored", (unsigned)i);
	CHECK(st_lib_upload_begin(&lib, &up, &IO, work, 16u, 0u) == ST_LIB_ERR_FULL,
	      "the 65th is refused as FULL, with space to spare");
	mount();
	CHECK(lib.song_count == ST_LIB_MAX_SONGS, "all %u survive a remount", (unsigned)ST_LIB_MAX_SONGS);
	CHECK(sizeof(st_lib_t) <= 1024u, "library RAM is bounded: %u bytes for %u songs",
	      (unsigned)sizeof(st_lib_t), (unsigned)ST_LIB_MAX_SONGS);
}

static void test_unverified_audio_never_commits(void)
{
	st_lib_song_t s;
	uint32_t seq;
	snap_t before, after;

	library_of_three();
	snap(&before);

	/* one flipped PCM bit */
	describe(&SD, &s, "Damaged");
	CHECK(st_lib_upload_begin(&lib, &up, &IO, work, s.block_count, 0u) == ST_LIB_OK, "begin");
	for (seq = 0; seq < s.sector_count; seq++) {
		(void)put_sector(&SD, seq, up.start + seq * 16u, seq == 1u);
	}
	CHECK(st_lib_upload_commit(&lib, &up, &IO, work, &s, 0xFFFFu) == ST_LIB_ERR_VERIFY_FAILED,
	      "a single wrong bit: VERIFY_FAILED");

	/* a sector short */
	describe(&SD, &s, "Short");
	CHECK(st_lib_upload_begin(&lib, &up, &IO, work, s.block_count, 0u) == ST_LIB_OK, "begin");
	for (seq = 0; seq + 1u < s.sector_count; seq++) {
		(void)put_sector(&SD, seq, up.start + seq * 16u, false);
	}
	CHECK(st_lib_upload_commit(&lib, &up, &IO, work, &s, 0xFFFFu) == ST_LIB_ERR_INCOMPLETE,
	      "a missing sector: INCOMPLETE");

	/* sectors out of order */
	describe(&SD, &s, "Shuffled");
	CHECK(st_lib_upload_begin(&lib, &up, &IO, work, s.block_count, 0u) == ST_LIB_OK, "begin");
	(void)put_sector(&SD, 0u, up.start, false);
	(void)put_sector(&SD, 2u, up.start + 32u, false);
	(void)put_sector(&SD, 1u, up.start + 16u, false);
	CHECK(st_lib_upload_commit(&lib, &up, &IO, work, &s, 0xFFFFu) != ST_LIB_OK,
	      "sectors hashed out of order do not commit");

	/* a descriptor that lies about its length */
	describe(&SD, &s, "Liar");
	CHECK(st_lib_upload_begin(&lib, &up, &IO, work, s.block_count, 0u) == ST_LIB_OK, "begin");
	for (seq = 0; seq < s.sector_count; seq++) {
		(void)put_sector(&SD, seq, up.start + seq * 16u, false);
	}
	s.frames += 600u;
	CHECK(st_lib_upload_commit(&lib, &up, &IO, work, &s, 0xFFFFu) == ST_LIB_ERR_BAD_SONG,
	      "frames that do not match the extent: BAD_SONG");
	describe(&SD, &s, "Liar2");
	s.song_checksum ^= 1u;
	CHECK(st_lib_upload_commit(&lib, &up, &IO, work, &s, 0xFFFFu) == ST_LIB_ERR_BAD_SONG,
	      "a checksum-of-checksums that does not add up: BAD_SONG");

	/* nothing to commit */
	st_lib_upload_abort(&up);
	describe(&SD, &s, "Nothing");
	CHECK(st_lib_upload_commit(&lib, &up, &IO, work, &s, 0xFFFFu) == ST_LIB_ERR_NO_UPLOAD,
	      "COMMIT with no upload open: NO_UPLOAD");

	/* writes outside the extent */
	CHECK(st_lib_upload_begin(&lib, &up, &IO, work, s.block_count, 0u) == ST_LIB_OK, "begin");
	CHECK(!st_lib_upload_allows(&up, up.start - 16u, 16u), "a sector before the extent is refused");
	CHECK(!st_lib_upload_allows(&up, up.start + up.blocks, 16u), "a sector after it is refused");
	CHECK(!st_lib_upload_allows(&up, up.start + up.blocks - 8u, 16u), "a sector straddling its end is refused");
	CHECK(!st_lib_upload_allows(&up, ST_LIB_CAT_A_BLOCK, 1u), "the catalog is not an upload target");
	CHECK(st_lib_upload_allows(&up, up.start + up.blocks - 16u, 16u), "the last sector is allowed");
	st_lib_upload_abort(&up);
	CHECK(!st_lib_upload_allows(&up, up.start, 16u), "and nothing is, once aborted");

	mount();
	snap(&after);
	CHECK(snap_eq(&before, &after), "after all of that the library is exactly what it was");
	CHECK(every_song_verifies(), "and its three songs verify");
}

static void test_replace_keeps_id_and_position(void)
{
	st_lib_song_t s;
	uint32_t id, old_start;

	library_of_three();
	CHECK(st_lib_get_song(&lib, &IO, work, 1u, &s) == ST_LIB_OK, "B reads");
	old_start = s.start_block;
	CHECK(upload(&SD, "Bravo v2", id_b, 0u, &id) == ST_LIB_OK, "replace B with different audio");
	CHECK(id == id_b, "the id is unchanged");
	CHECK(lib.song_count == 3u && st_lib_pos_of_id(&lib, id_b) == 1, "so are the count and the position");
	CHECK(st_lib_get_song(&lib, &IO, work, 1u, &s) == ST_LIB_OK && s.frames == SD.frames &&
	      strcmp((const char *)s.title, "Bravo v2") == 0, "the record is the new song");
	CHECK(s.start_block != old_start, "written beside the old audio, not over it");
	CHECK(every_song_verifies(), "all three verify");
	CHECK(upload(&SD, "nobody", 31337u, 0u, &id) == ST_LIB_ERR_NOT_FOUND, "replacing an unknown id is refused");
}

static void test_insert_at_position(void)
{
	uint32_t id;

	library_of_three();
	CHECK(upload(&SD, "Delta", 0u, 1u, &id) == ST_LIB_OK, "insert at position 1");
	CHECK(st_lib_id_at(&lib, 0u) == id_a && st_lib_id_at(&lib, 1u) == id &&
	      st_lib_id_at(&lib, 2u) == id_b && st_lib_id_at(&lib, 3u) == id_c, "A, D, B, C");
}

static void test_selection_persists_by_song_not_position(void)
{
	uint32_t ids[3];

	library_of_three();
	CHECK(lib.sel_pos == 0u, "a new library selects the first song");
	CHECK(st_lib_select(&lib, &IO, work, 2u, true) == ST_LIB_OK, "select C");
	mount();
	CHECK(st_lib_selected_id(&lib) == id_c, "C is still selected after a power cycle");
	ids[0] = id_c;
	ids[1] = id_b;
	ids[2] = id_a;
	CHECK(reorder(ids, 3u) == ST_LIB_OK, "reorder");
	CHECK(st_lib_selected_id(&lib) == id_c && lib.sel_pos == 0u, "the selection followed the song");
	mount();
	CHECK(st_lib_selected_id(&lib) == id_c, "and does after a power cycle");
	CHECK(st_lib_select(&lib, &IO, work, 1u, true) == ST_LIB_OK, "select B");
	CHECK(st_lib_select(&lib, &IO, work, 2u, true) == ST_LIB_OK, "select A");
	mount();
	CHECK(st_lib_selected_id(&lib) == id_a, "the newest of several selections wins");
	CHECK(st_lib_select(&lib, &IO, work, 3u, true) == ST_LIB_ERR_NOT_FOUND, "no position 3");

	/* deleting a DIFFERENT song: the selection stays on its song */
	CHECK(st_lib_select(&lib, &IO, work, 0u, true) == ST_LIB_OK, "select C (position 0)");
	CHECK(st_lib_select(&lib, &IO, work, 2u, true) == ST_LIB_OK, "select A (position 2)");
	{
		uint32_t id_x;

		CHECK(upload(&SD, "Delta", 0u, 0u, &id_x) == ST_LIB_OK, "insert D at the front");
		CHECK(st_lib_selected_id(&lib) == id_a && lib.sel_pos == 3u,
		      "an insert ahead of it: still A, now at position 3");
		CHECK(st_lib_delete(&lib, &IO, work, id_x) == ST_LIB_OK, "delete D again");
		CHECK(st_lib_selected_id(&lib) == id_a && lib.sel_pos == 2u,
		      "a delete ahead of it: still A, back at position 2");
	}

	/* deleting the selected song selects what took its place */
	CHECK(st_lib_delete(&lib, &IO, work, id_a) == ST_LIB_OK, "delete the selected (last) song");
	CHECK(lib.sel_pos == 1u && st_lib_selected_id(&lib) == id_b, "selection moves to the new last song");
	mount();
	CHECK(st_lib_selected_id(&lib) == id_b, "persisted");

	/* a selection written with no persist is RAM only */
	CHECK(st_lib_select(&lib, &IO, work, 0u, false) == ST_LIB_OK, "select C without persisting");
	mount();
	CHECK(st_lib_selected_id(&lib) == id_b, "which a power cycle forgets");

	/* a damaged state block falls back to the other */
	CHECK(st_lib_select(&lib, &IO, work, 0u, true) == ST_LIB_OK, "select C, persisted");
	disk[lib.state_copy == 0u ? ST_LIB_STATE_A_BLOCK : ST_LIB_STATE_B_BLOCK][9] ^= 0xFFu;
	mount();
	CHECK(st_lib_selected_id(&lib) == id_b, "a corrupt newest state falls back to the previous one");
	memset(disk[ST_LIB_STATE_A_BLOCK], 0xFF, 512u);
	memset(disk[ST_LIB_STATE_B_BLOCK], 0xFF, 512u);
	mount();
	CHECK(lib.sel_pos == 0u && lib.mode == ST_LIB_MODE_LIBRARY,
	      "with no readable state the first song is selected and the library is intact");
}

/* ---- the power-cut sweeps -------------------------------------------- */

static st_lib_status_t txn_init_blank(void)
{
	return st_lib_init(&lib, &IO, work, 0u);
}

static st_lib_status_t txn_upload_d(void)
{
	return upload(&SD, "Delta", 0u, 1u, NULL);
}

static st_lib_status_t txn_delete_b(void)
{
	return st_lib_delete(&lib, &IO, work, id_b);
}

static st_lib_status_t txn_replace_b(void)
{
	return upload(&SD, "Bravo v2", id_b, 0u, NULL);
}

static st_lib_status_t txn_reorder(void)
{
	uint32_t ids[3] = { id_c, id_a, id_b };

	return reorder(ids, 3u);
}

static void test_power_cut_during_upload(void)
{
	library_of_three();
	sweep("upload", txn_upload_d);
}

static void test_power_cut_during_delete(void)
{
	library_of_three();
	sweep("delete", txn_delete_b);
}

static void test_power_cut_during_replace(void)
{
	library_of_three();
	sweep("replace", txn_replace_b);
}

static void test_power_cut_during_reorder(void)
{
	library_of_three();
	sweep("reorder", txn_reorder);
}

static void test_power_cut_across_many_generations(void)
{
	/* Both copies have been the current one several times by now, so the
	 * sweep exercises a commit into a copy holding an OLDER valid
	 * generation, not a blank one. */
	uint32_t ids[3];
	int i;

	library_of_three();
	for (i = 0; i < 5; i++) {
		ids[0] = st_lib_id_at(&lib, 1u);
		ids[1] = st_lib_id_at(&lib, 2u);
		ids[2] = st_lib_id_at(&lib, 0u);
		CHECK(reorder(ids, 3u) == ST_LIB_OK, "rotate %d", i);
	}
	CHECK(st_lib_id_at(&lib, 0u) == id_c && st_lib_id_at(&lib, 1u) == id_a, "playlist is C, A, B");
	sweep("delete after rotations", txn_delete_b);
	sweep("upload after rotations", txn_upload_d);
}

/* ---- migration -------------------------------------------------------- */

/* Puts a v1.3 A/B song on the device exactly as the old workflow would:
 * audio at the start of region `slot`, a committed STIX record in index
 * `slot`. */
static void legacy_song(const songdef_t *d, uint32_t slot, uint32_t generation)
{
	st_stix_record_t r;
	st_lib_song_t s;
	uint8_t blk[512];
	static uint8_t sec[ST11_SECTOR_BYTES];
	const uint32_t start = (slot == 0u) ? LAYOUT.song_a_start : LAYOUT.song_b_start;
	uint32_t seq, i;

	describe(d, &s, "Legacy Song");
	for (seq = 0; seq < s.sector_count; seq++) {
		build_sector(d, seq, sec);
		memcpy(disk[start + seq * 16u], sec, sizeof(sec));
	}
	memset(&r, 0, sizeof(r));
	r.magic = ST11_INDEX_MAGIC;
	r.index_version = ST11_STIX_VERSION;
	r.format_major = 1u;
	r.format_minor = 3u;
	r.slot_identity = (uint8_t)slot;
	r.song_slot = (uint8_t)slot;
	r.flags = ST11_IX_FLAG_SONG_PRESENT;
	r.generation_lo = generation;
	r.song_start_block = start;
	r.song_block_count = s.block_count;
	r.frames = s.frames;
	r.sector_count = s.sector_count;
	r.sample_rate = 48000u;
	r.channels = 2u;
	r.bit_depth = 16u;
	r.bpm_q8 = s.bpm_q8;
	r.downbeat_frame = s.downbeat_frame;
	for (i = 0; i < 4u; i++) {
		r.original_frames[i] = s.original_frames[i];
		r.stem_checksums[i] = s.stem_checksums[i];
	}
	r.song_checksum = s.song_checksum;
	strncpy(r.title, "Legacy Song", sizeof(r.title) - 1u);
	strncpy(r.artist, "Old Workflow", sizeof(r.artist) - 1u);
	r.crc32 = 0u;
	st_stix_serialize(&r, blk);
	r.crc32 = st_stix_block_crc(blk);
	st_stix_serialize(&r, blk);
	memcpy(disk[slot == 0u ? LAYOUT.index_a_start : LAYOUT.index_b_start], blk, 512u);
}

static st_lib_status_t txn_migrate(void)
{
	return st_lib_init(&lib, &IO, work, ST_LIB_INIT_ADOPT_LEGACY);
}

static void migration_from(uint32_t slot)
{
	st_lib_song_t s;
	uint32_t id;
	const uint32_t start = (slot == 0u) ? LAYOUT.song_a_start : LAYOUT.song_b_start;

	blank_device();
	legacy_song(&SC, slot, 7u);
	mount();
	CHECK(lib.mode == ST_LIB_MODE_LEGACY && lib.song_count == 1u && lib.legacy_blank == 0u,
	      "slot %u: the v1.3 song mounts as a one-song library, nothing migrated", (unsigned)slot);
	CHECK(d_writes == 0u, "slot %u: and mounting it wrote nothing", (unsigned)slot);
	CHECK(st_lib_get_song(&lib, &IO, work, 0u, &s) == ST_LIB_OK && s.song_id == 1u &&
	      s.start_block == start && strcmp((const char *)s.title, "Legacy Song") == 0,
	      "slot %u: readable in place, as song id 1", (unsigned)slot);
	CHECK(song_audio_ok(1u), "slot %u: its audio verifies before migration", (unsigned)slot);

	d_song_block_writes = 0u;
	CHECK(txn_migrate() == ST_LIB_OK, "slot %u: migrate", (unsigned)slot);
	CHECK(d_song_block_writes == 0u, "slot %u: migration moved no audio", (unsigned)slot);
	mount();
	CHECK(lib.mode == ST_LIB_MODE_LIBRARY && lib.song_count == 1u,
	      "slot %u: now a library of one", (unsigned)slot);
	CHECK(st_lib_get_song(&lib, &IO, work, 0u, &s) == ST_LIB_OK && s.song_id == 1u &&
	      s.start_block == start && s.frames == SC.frames &&
	      strcmp((const char *)s.title, "Legacy Song") == 0,
	      "slot %u: same song, same extent, same title", (unsigned)slot);
	CHECK(song_audio_ok(1u), "slot %u: and it still verifies", (unsigned)slot);
	CHECK(disk[LAYOUT.index_a_start][0] == 0u && disk[LAYOUT.index_b_start][0] == 0u,
	      "slot %u: the v1.3 index is retired", (unsigned)slot);
	CHECK(upload(&SA, "Second", 0u, 0xFFFFu, &id) == ST_LIB_OK && id == 2u,
	      "slot %u: a second song goes in beside it, as id 2", (unsigned)slot);
	CHECK(st_lib_get_song(&lib, &IO, work, 1u, &s) == ST_LIB_OK &&
	      (s.start_block + s.block_count <= start || s.start_block >= start + SC.frames / 510u * 16u),
	      "slot %u: without overlapping the adopted extent", (unsigned)slot);
	CHECK(every_song_verifies(), "slot %u: both verify", (unsigned)slot);
}

static void test_migration_from_either_slot(void)
{
	migration_from(0u);
	migration_from(1u);
}

/* A v1.3 song the library's own rules would not accept is not adopted: the
 * device says so and stays exactly as it was, still playing it the old way. */
static void test_migration_refuses_what_it_could_not_hold(void)
{
	st_stix_record_t r;
	uint8_t blk[512];
	snap_t before, after;
	uint32_t writes;

	blank_device();
	legacy_song(&SC, 0u, 4u);
	/* a record v1.3 accepts whose checksum-of-checksums does not add up */
	st_stix_deserialize(disk[LAYOUT.index_a_start], &r);
	r.song_checksum ^= 0x00010000u;
	r.crc32 = 0u;
	st_stix_serialize(&r, blk);
	r.crc32 = st_stix_block_crc(blk);
	st_stix_serialize(&r, blk);
	memcpy(disk[LAYOUT.index_a_start], blk, 512u);
	mount();
	CHECK(lib.mode == ST_LIB_MODE_LEGACY && lib.song_count == 1u, "it mounts as v1.3 storage with its song");
	snap(&before);
	writes = d_writes;
	CHECK(st_lib_init(&lib, &IO, work, ST_LIB_INIT_ADOPT_LEGACY) == ST_LIB_ERR_LEGACY_UNSAFE,
	      "INIT + ADOPT: LEGACY_UNSAFE");
	CHECK(d_writes == writes, "and nothing was written");
	mount();
	snap(&after);
	CHECK(snap_eq(&before, &after) && lib.mode == ST_LIB_MODE_LEGACY, "the device is exactly as it was");
}

static void test_power_cut_during_migration(void)
{
	blank_device();
	legacy_song(&SC, 1u, 3u);
	mount();
	/* before = LEGACY with the song; after = LIBRARY with the song. The
	 * sweep's "every song verifies" holds the audio through all of it. */
	sweep("migrate", txn_migrate);
	CHECK(lib.mode == ST_LIB_MODE_LIBRARY && lib.song_count == 1u, "migrated");

	/* The first header ever written to blank storage has no older copy
	 * behind it. Torn, it leaves a catalog magic and nothing valid: the
	 * device says CORRUPT and offers no song, rather than guess. Nothing
	 * was lost -- there was nothing -- and INIT with FORCE clears it. */
	blank_device();
	sweep_x("init blank", txn_init_blank, true);
	CHECK(g_sweep_closed <= 1, "at most the one torn first-header write fails closed: %d",
	      g_sweep_closed);
	blank_device();
	arm(2, CUT_TORN);
	(void)txn_init_blank();
	power_on();
	mount();
	CHECK(lib.mode == ST_LIB_MODE_CORRUPT && lib.song_count == 0u,
	      "a torn first header on blank storage: CORRUPT, no songs");
	CHECK(st_lib_init(&lib, &IO, work, ST_LIB_INIT_FORCE) == ST_LIB_OK, "FORCE init recovers it");
	mount();
	CHECK(lib.mode == ST_LIB_MODE_LIBRARY && lib.song_count == 0u && lib.mirror_ok == 1u,
	      "to an empty, mirrored library");
}

static void test_init_refusals(void)
{
	library_of_three();
	CHECK(st_lib_init(&lib, &IO, work, 0u) == ST_LIB_ERR_ALREADY_INIT,
	      "INIT on a library is refused without FORCE");
	CHECK(lib.song_count == 3u, "and changes nothing");
	CHECK(st_lib_init(&lib, &IO, work, ST_LIB_INIT_FORCE) == ST_LIB_OK, "with FORCE it erases");
	mount();
	CHECK(lib.mode == ST_LIB_MODE_LIBRARY && lib.song_count == 0u, "an empty library");

	/* a legacy song declined: INIT without ADOPT starts empty */
	blank_device();
	legacy_song(&SA, 0u, 1u);
	mount();
	CHECK(st_lib_init(&lib, &IO, work, 0u) == ST_LIB_OK, "INIT without ADOPT");
	mount();
	CHECK(lib.song_count == 0u, "does not carry the v1.3 song over");
}

/* ---- corruption ------------------------------------------------------- */

static void test_corrupt_catalog_falls_back_or_fails_closed(void)
{
	snap_t good, got;
	uint32_t cur, old;

	library_of_three();
	CHECK(st_lib_delete(&lib, &IO, work, id_a) == ST_LIB_OK, "delete A");
	mount();
	CHECK(lib.mirror_ok == 1u, "at rest both copies describe the same library");
	snap(&good);
	cur = lib.active_copy == 0u ? ST_LIB_CAT_A_BLOCK : ST_LIB_CAT_B_BLOCK;
	old = lib.active_copy == 0u ? ST_LIB_CAT_B_BLOCK : ST_LIB_CAT_A_BLOCK;

	/* a rotted record in the newest copy: the other copy is the library */
	disk[cur + 1u + lib.playlist[0]][40] ^= 0x10u;
	mount();
	snap(&got);
	CHECK(snap_eq(&good, &got), "a rotted record: the other copy mounts, and it is the SAME library");
	CHECK(lib.mirror_ok == 0u, "which knows it no longer has a mirror");
	CHECK(every_song_verifies(), "and every song it lists verifies");
	/* ...and the next upload repairs the mirror before taking space */
	CHECK(st_lib_upload_begin(&lib, &up, &IO, work, 48u, 0u) == ST_LIB_OK && lib.mirror_ok == 1u,
	      "BEGIN re-mirrors first");
	st_lib_upload_abort(&up);
	mount();
	snap(&got);
	CHECK(snap_eq(&good, &got) && lib.mirror_ok == 1u, "both copies are good again");

	/* a rotted header */
	cur = lib.active_copy == 0u ? ST_LIB_CAT_A_BLOCK : ST_LIB_CAT_B_BLOCK;
	old = lib.active_copy == 0u ? ST_LIB_CAT_B_BLOCK : ST_LIB_CAT_A_BLOCK;
	disk[cur][30] ^= 0x01u;
	mount();
	snap(&got);
	CHECK(snap_eq(&good, &got), "a rotted header: the other copy mounts, the same library");

	/* both copies gone: CORRUPT, fail closed, nothing playable */
	disk[old][30] ^= 0x01u;
	mount();
	CHECK(lib.mode == ST_LIB_MODE_CORRUPT, "both copies damaged: CORRUPT");
	CHECK(lib.song_count == 0u, "no song is offered");
	CHECK(st_lib_upload_begin(&lib, &up, &IO, work, 96u, 0u) == ST_LIB_ERR_CORRUPT, "no upload opens");
	CHECK(st_lib_init(&lib, &IO, work, 0u) == ST_LIB_ERR_CORRUPT, "INIT needs FORCE");
	CHECK(st_lib_init(&lib, &IO, work, ST_LIB_INIT_FORCE) == ST_LIB_OK, "FORCE re-initialises");
	mount();
	CHECK(lib.mode == ST_LIB_MODE_LIBRARY && lib.song_count == 0u, "to an empty library");
}

/*
 * THE FALLBACK IS NEVER A LIBRARY WHOSE AUDIO HAS BEEN OVERWRITTEN.
 *
 * Delete a song, lose power before the mirror, and the older copy still
 * lists it. If the device then handed its extent to an upload and the newer
 * copy were later lost, a mount would fall back to a catalog pointing at
 * someone else's audio. So space is not handed out until the mirror is
 * done -- and until then the older copy's song is still intact.
 */
static void test_freed_space_is_not_reused_while_an_older_copy_claims_it(void)
{
	st_lib_song_t s;
	uint32_t b_start, cur, seq, gen0;

	library_of_three();
	CHECK(st_lib_get_song(&lib, &IO, work, 1u, &s) == ST_LIB_OK, "B reads");
	b_start = s.start_block;
	gen0 = lib.generation;

	/* delete B; the power goes after the commit, before the mirror */
	arm(1, CUT_DROP);
	(void)st_lib_delete(&lib, &IO, work, id_b);
	power_on();
	mount();
	CHECK(lib.song_count == 2u && st_lib_pos_of_id(&lib, id_b) < 0, "the delete committed");
	CHECK(lib.mirror_ok == 0u, "but the mirror did not happen");
	/* The new catalog must be NEWER than the one it replaced, not merely
	 * different: which of two equal generations a mount takes is nobody's
	 * decision. */
	CHECK(lib.generation == gen0 + 1u, "and it is one generation on (%u -> %u)", (unsigned)gen0,
	      (unsigned)lib.generation);

	/* lose the newer copy now: the older one lists B, and B is intact */
	cur = lib.active_copy == 0u ? ST_LIB_CAT_A_BLOCK : ST_LIB_CAT_B_BLOCK;
	disk[cur][30] ^= 0x01u;
	mount();
	CHECK(lib.song_count == 3u && st_lib_pos_of_id(&lib, id_b) == 1, "fallback: B is listed again");
	CHECK(every_song_verifies(), "and B's audio is still B's audio");
	disk[cur][30] ^= 0x01u;
	mount();
	CHECK(lib.song_count == 2u && lib.mirror_ok == 0u, "newer copy restored: two songs, unmirrored");

	/* an upload that will land in B's old extent: the mirror goes first */
	describe(&SD, &s, "Delta");
	CHECK(st_lib_upload_begin(&lib, &up, &IO, work, s.block_count, 0u) == ST_LIB_OK, "BEGIN");
	CHECK(lib.mirror_ok == 1u, "BEGIN completed the mirror before allocating");
	CHECK(up.start == b_start, "and only then handed out B's old extent");
	for (seq = 0; seq < s.sector_count; seq++) {
		(void)put_sector(&SD, seq, up.start + seq * 16u, false);
	}
	/* power cut mid-upload, then lose the newest copy as well */
	power_on();
	mount();
	cur = lib.active_copy == 0u ? ST_LIB_CAT_A_BLOCK : ST_LIB_CAT_B_BLOCK;
	disk[cur][30] ^= 0x01u;
	mount();
	CHECK(lib.mode == ST_LIB_MODE_LIBRARY && lib.song_count == 2u && st_lib_pos_of_id(&lib, id_b) < 0,
	      "the copy it falls back to does not list B either");
	CHECK(every_song_verifies(), "so every song it lists is still its own audio");

	/* a device that cannot write cannot mirror, and gets no space */
	library_of_three();
	arm(1, CUT_DROP);
	(void)st_lib_delete(&lib, &IO, work, id_b);
	power_on();
	mount();
	arm(0, CUT_DROP);
	CHECK(st_lib_upload_begin(&lib, &up, &IO, work, 48u, 0u) == ST_LIB_ERR_IO && !up.open,
	      "if the mirror cannot be written, BEGIN fails and allocates nothing");
	power_on();
}

/*
 * A WRITE THAT REPORTS SUCCESS AND LANDS WRONG. The library reads back every
 * catalog block it writes; what it then reports must be what a cold mount
 * finds. "OK" with the old library on the disk would be the worst outcome
 * there is: a host told its upload committed, and a song that is not there.
 */
static void lie_sweep(const char *name, st_lib_status_t (*txn)(void))
{
	snap_t before, after, got;
	uint32_t writes, k;
	int bad = 0, ok_runs = 0, refused = 0;

	memcpy(disk0, disk, sizeof(disk));
	power_on();
	mount();
	snap(&before);
	(void)txn();
	writes = d_writes;
	mount();
	snap(&after);

	for (k = 0; k < writes; k++) {
		st_lib_status_t st;

		memcpy(disk, disk0, sizeof(disk));
		power_on();
		mount();
		arm(-1, CUT_NONE);
		d_lie_at = (int32_t)k;
		st = txn();
		power_on();
		mount();
		snap(&got);
		if (st == ST_LIB_OK) {
			ok_runs++;
			if (!snap_eq(&got, &after)) {
				bad++;
				printf("  %s: write %u lied, the transaction said OK, and a cold "
				       "mount does not find it\n", name, (unsigned)k);
			}
		} else {
			refused++;
			if (!snap_eq(&got, &before)) {
				bad++;
				printf("  %s: write %u lied, the transaction failed, and the "
				       "library changed anyway\n", name, (unsigned)k);
			}
		}
		if (!every_song_verifies()) {
			bad++;
		}
	}
	CHECK(bad == 0, "%s: %d of %u lying writes left the report and the disk disagreeing", name, bad,
	      (unsigned)writes);
	CHECK(refused > 0, "%s: a lying catalog write is caught and the transaction refused (%d)", name, refused);
	printf("  %s: %u lying writes, %d refused, %d reported OK and were\n", name, (unsigned)writes,
	       refused, ok_runs);
	memcpy(disk, disk0, sizeof(disk));
	power_on();
	mount();
}

static void test_a_write_that_lies_is_caught(void)
{
	library_of_three();
	lie_sweep("delete", txn_delete_b);
	lie_sweep("reorder", txn_reorder);
}

/* A record block that is whole and well formed but is NOT the one the header
 * vouches for -- here, the previous record of a slot that has since been
 * replaced. Only the header's own CRC of the record tells them apart. */
static void test_a_stale_record_is_not_the_library(void)
{
	static uint8_t old_rec[512];
	snap_t good, got;
	uint32_t cur, slot;

	library_of_three();
	slot = lib.playlist[1];
	cur = lib.active_copy == 0u ? ST_LIB_CAT_A_BLOCK : ST_LIB_CAT_B_BLOCK;
	memcpy(old_rec, disk[cur + 1u + slot], 512u);          /* B's record, as it is now */
	CHECK(upload(&SD, "Bravo v2", id_b, 0u, NULL) == ST_LIB_OK, "replace B");
	mount();
	snap(&good);
	cur = lib.active_copy == 0u ? ST_LIB_CAT_A_BLOCK : ST_LIB_CAT_B_BLOCK;
	memcpy(disk[cur + 1u + slot], old_rec, 512u);          /* put the old one back */
	mount();
	snap(&got);
	printf("  dbg mode=%u count=%u mirror=%u gen=%u active=%u starts %u/%u sums %x/%x blocks %u/%u\n",
	       lib.mode, lib.song_count, lib.mirror_ok, lib.generation, lib.active_copy,
	       got.starts[1], good.starts[1], got.sums[1], good.sums[1], got.blocks[1], good.blocks[1]);
	CHECK(lib.mode == ST_LIB_MODE_LIBRARY && snap_eq(&good, &got),
	      "a stale record under a newer header: that copy is refused, the mirror mounts");
	CHECK(lib.mirror_ok == 0u, "and it is known to be the only good copy");
	CHECK(every_song_verifies(), "every song it lists is its own audio");
}

static void test_catalog_for_another_pool_is_not_mounted(void)
{
	st11_region_layout_t other = LAYOUT;

	library_of_three();
	/* the same bytes, a device that reports a different size */
	other.song_a_blocks -= 16u;
	other.song_b_start -= 16u;
	other.song_b_blocks -= 16u;
	st_lib_mount(&lib, &IO, work, &other);
	CHECK(lib.mode == ST_LIB_MODE_CORRUPT && lib.song_count == 0u,
	      "a catalog written for a different pool is refused, not trusted");
	mount();
	CHECK(lib.mode == ST_LIB_MODE_LIBRARY && lib.song_count == 3u, "the right pool mounts it");
}

static void test_corrupt_song_data_is_caught_by_verify(void)
{
	st_lib_song_t s;

	library_of_three();
	CHECK(st_lib_get_song(&lib, &IO, work, 1u, &s) == ST_LIB_OK, "B reads");
	disk[s.start_block + 20u][100] ^= 0x04u;      /* one PCM bit, somewhere in B */
	CHECK(!song_audio_ok(id_b), "one flipped bit in B's audio: VERIFY fails");
	CHECK(song_audio_ok(id_a) && song_audio_ok(id_c), "A and C are unaffected");
	disk[s.start_block + 20u][100] ^= 0x04u;
	CHECK(song_audio_ok(id_b), "restored: B verifies");
	disk[s.start_block][0] ^= 0xFFu;              /* a group header */
	CHECK(!song_audio_ok(id_b), "a damaged group header: VERIFY fails");
}

/* ---- the wire --------------------------------------------------------- */

static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static st_lib_status_t call(uint8_t op, const uint8_t *req, uint32_t len, uint8_t *resp,
			    uint32_t *rlen)
{
	return st_lib_proto_handle(&P, op, req, len, resp, rlen);
}

static void test_protocol_round_trip(void)
{
	uint8_t req[ST_LIBP_MAX_PAYLOAD], resp[ST_LIBP_MAX_PAYLOAD];
	uint8_t frame[ST_LIBP_REPLY_MAX];
	uint32_t rlen, n, seq, new_id, gen, old_gen;
	st_lib_song_t s, back;

	blank_device();
	legacy_song(&SA, 0u, 1u);
	mount();

	/* INFO on legacy storage */
	CHECK(call(ST_LIBP_OP_INFO, req, 0u, resp, &rlen) == ST_LIB_OK && rlen == ST_LIBP_INFO_BYTES,
	      "INFO: 64 bytes");
	CHECK(resp[0] == 1u && resp[1] == 0u, "INFO: protocol version 1");
	CHECK(resp[2] == ST_LIB_MODE_LEGACY && resp[3] == 64u, "INFO: mode LEGACY, max 64 songs");
	CHECK(resp[4] == 1u && rd32(resp + 8u) == 1u, "INFO: one song, id 1 selected");
	CHECK(rd32(resp + 20u) == POOL_SECTORS * 16u && rd32(resp + 24u) == 6u * 16u,
	      "INFO: total and used blocks");
	CHECK(rd32(resp + 36u) == DEV_BLOCKS, "INFO: device blocks");
	CHECK(memcmp(resp + 48u, "st78\0\0\0\0", 8u) == 0, "INFO: build tag");
	CHECK(call(ST_LIBP_OP_INFO, req, 1u, resp, &rlen) == ST_LIB_ERR_BAD_LENGTH, "INFO with a payload: BAD_LENGTH");

	/* the legacy song is listable and gettable before any migration */
	CHECK(call(ST_LIBP_OP_LIST, req, 0u, resp, &rlen) == ST_LIB_OK && rlen == 12u &&
	      resp[4] == 1u && rd32(resp + 8u) == 1u, "LIST on legacy storage: [1]");
	wr32(req, 1u);
	CHECK(call(ST_LIBP_OP_GET, req, 4u, resp, &rlen) == ST_LIB_OK && rlen == 4u + ST_LIB_SONG_BYTES,
	      "GET 1: 324 bytes");
	CHECK(st_lib_song_deserialize(resp + 4u, &back) && back.frames == SA.frames, "GET: descriptor CRC and content");

	/* mutations refused until INIT */
	wr32(req, 0u);
	wr32(req + 4u, 96u);
	wr32(req + 8u, 0u);
	CHECK(call(ST_LIBP_OP_BEGIN, req, 12u, resp, &rlen) == ST_LIB_ERR_NOT_LIBRARY, "BEGIN before INIT: NOT_LIBRARY");
	wr32(req + 4u, 1u);
	CHECK(call(ST_LIBP_OP_DELETE, req, 8u, resp, &rlen) == ST_LIB_ERR_NOT_LIBRARY, "DELETE before INIT: NOT_LIBRARY");
	CHECK(!P.changed, "nothing has asked for a reload yet");

	/* INIT, adopting */
	wr32(req, ST_LIB_INIT_ADOPT_LEGACY);
	CHECK(call(ST_LIBP_OP_INIT, req, 4u, resp, &rlen) == ST_LIB_OK && rlen == 8u &&
	      rd32(resp) >= 1u && rd32(resp + 4u) == 1u, "INIT: a generation, adopted id 1");
	gen = rd32(resp);
	CHECK(P.changed, "INIT asks for a reload");
	CHECK(call(ST_LIBP_OP_INIT, req, 4u, resp, &rlen) == ST_LIB_ERR_ALREADY_INIT, "INIT twice: ALREADY_INIT");

	/* an upload, start to finish */
	describe(&SB, &s, "Wire Song");
	wr32(req, gen);                /* expect the generation INIT reported */
	wr32(req + 4u, s.block_count);
	wr32(req + 8u, 0u);
	CHECK(call(ST_LIBP_OP_BEGIN, req, 12u, resp, &rlen) == ST_LIB_OK && rlen == 12u &&
	      rd32(resp + 4u) == s.block_count && rd32(resp + 8u) == s.sector_count, "BEGIN: extent and sector count");
	n = rd32(resp);
	CHECK(n >= lib.pool_start && (n - lib.pool_start) % 16u == 0u, "BEGIN: an aligned start block in the pool");
	for (seq = 0; seq < s.sector_count; seq++) {
		CHECK(put_sector(&SB, seq, n + seq * 16u, false), "sector %u accepted", (unsigned)seq);
	}
	CHECK(call(ST_LIBP_OP_UPLOAD_STATUS, req, 0u, resp, &rlen) == ST_LIB_OK && rlen == 20u &&
	      resp[0] == 1u && resp[1] == 1u && rd32(resp + 12u) == s.sector_count,
	      "UPLOAD_STATUS: open, valid, every sector hashed");
	memset(req, 0, 4u);
	req[0] = 0u;                   /* position 0 */
	st_lib_song_serialize(&s, req + 4u);
	req[4u + 100u] ^= 1u;
	CHECK(call(ST_LIBP_OP_COMMIT, req, 4u + ST_LIB_SONG_BYTES, resp, &rlen) == ST_LIB_ERR_BAD_CRC,
	      "COMMIT with a damaged descriptor: BAD_CRC");
	req[4u + 100u] ^= 1u;
	CHECK(call(ST_LIBP_OP_COMMIT, req, 4u + ST_LIB_SONG_BYTES, resp, &rlen) == ST_LIB_OK && rlen == 12u,
	      "COMMIT");
	new_id = rd32(resp);
	CHECK(new_id == 2u && rd32(resp + 4u) > gen && resp[8] == 0u,
	      "COMMIT: id 2, a later generation, position 0");
	old_gen = gen;
	gen = rd32(resp + 4u);
	CHECK(call(ST_LIBP_OP_COMMIT, req, 4u + ST_LIB_SONG_BYTES, resp, &rlen) == ST_LIB_ERR_NO_UPLOAD,
	      "COMMIT twice: NO_UPLOAD");
	CHECK(call(ST_LIBP_OP_LIST, req, 0u, resp, &rlen) == ST_LIB_OK && rlen == 16u &&
	      rd32(resp) == gen && rd32(resp + 8u) == 2u && rd32(resp + 12u) == 1u,
	      "LIST: the generation COMMIT reported, [2, 1]");

	/* stale views are refused */
	wr32(req, old_gen);
	wr32(req + 4u, 2u);
	CHECK(call(ST_LIBP_OP_DELETE, req, 8u, resp, &rlen) == ST_LIB_ERR_STALE, "DELETE at an old generation: STALE");
	wr32(req, old_gen);
	req[4] = 2u; req[5] = 0u; req[6] = 0u; req[7] = 0u;
	wr32(req + 8u, 1u);
	wr32(req + 12u, 2u);
	CHECK(call(ST_LIBP_OP_REORDER, req, 16u, resp, &rlen) == ST_LIB_ERR_STALE, "REORDER at an old generation: STALE");
	wr32(req, gen);
	CHECK(call(ST_LIBP_OP_REORDER, req, 16u, resp, &rlen) == ST_LIB_OK && rd32(resp) > gen,
	      "REORDER at the current one: a later generation");
	wr32(req, gen);
	CHECK(call(ST_LIBP_OP_REORDER, req, 12u, resp, &rlen) == ST_LIB_ERR_BAD_LENGTH, "REORDER with a short payload: BAD_LENGTH");

	/* SELECT */
	wr32(req, 2u);
	CHECK(call(ST_LIBP_OP_SELECT, req, 4u, resp, &rlen) == ST_LIB_OK && resp[0] == 1u, "SELECT 2: position 1");
	wr32(req, 99u);
	CHECK(call(ST_LIBP_OP_SELECT, req, 4u, resp, &rlen) == ST_LIB_ERR_NOT_FOUND, "SELECT 99: NOT_FOUND");
	mount();
	CHECK(st_lib_selected_id(&lib) == 2u, "the selection survived a power cycle");

	/* NO_SPACE says what would fit */
	wr32(req, 0u);
	wr32(req + 4u, 80u * 16u);
	wr32(req + 8u, 0u);
	CHECK(call(ST_LIBP_OP_BEGIN, req, 12u, resp, &rlen) == ST_LIB_ERR_NO_SPACE && rlen == 8u &&
	      rd32(resp) == (80u - 11u) * 16u, "BEGIN too big: NO_SPACE with the free block count");

	/* a delete cannot pull the rug from under a replacement */
	wr32(req, 0u);
	wr32(req + 4u, 96u);
	wr32(req + 8u, 2u);
	CHECK(call(ST_LIBP_OP_BEGIN, req, 12u, resp, &rlen) == ST_LIB_OK, "BEGIN replacing 2");
	wr32(req, 0u);
	wr32(req + 4u, 2u);
	CHECK(call(ST_LIBP_OP_DELETE, req, 8u, resp, &rlen) == ST_LIB_ERR_BUSY, "DELETE 2 meanwhile: BUSY");
	CHECK(call(ST_LIBP_OP_ABORT, req, 0u, resp, &rlen) == ST_LIB_OK && !up.open, "ABORT");
	CHECK(call(ST_LIBP_OP_DELETE, req, 8u, resp, &rlen) == ST_LIB_OK, "DELETE 2 after the abort");

	/* unknown op, and the reply frame */
	CHECK(call(0x7Fu, req, 0u, resp, &rlen) == ST_LIB_ERR_UNKNOWN_OP && rlen == 0u, "unknown op: UNKNOWN_OP");
	resp[0] = 0xAAu;
	resp[1] = 0xBBu;
	n = st_libp_build_reply(ST_LIBP_OP_LIST, ST_LIB_OK, resp, 2u, frame);
	CHECK(n == 5u + 2u + 4u && frame[0] == 'l' && frame[1] == ST_LIBP_OP_LIST && frame[2] == 0u &&
	      frame[3] == 2u && frame[4] == 0u && frame[5] == 0xAAu && frame[6] == 0xBBu,
	      "reply frame: 'l' op status len payload");
	CHECK(rd32(frame + 7u) == st_crc32_compute(frame + 1u, 6u), "reply CRC covers op, status, len, payload");
	{
		const uint8_t raw[] = { ST_LIBP_OP_GET, 4u, 0u, 1u, 0u, 0u, 0u };
		const uint8_t pl[] = { 1u, 0u, 0u, 0u };

		CHECK(st_libp_request_crc(ST_LIBP_OP_GET, pl, 4u) == st_crc32_compute(raw, sizeof(raw)),
		      "request CRC covers op, len, payload");
	}

	/* STATS reports what the 'U' handler recorded */
	stats.sectors_ok = 100u;
	stats.elapsed_ms = 2000u;
	CHECK(call(ST_LIBP_OP_STATS, req, 0u, resp, &rlen) == ST_LIB_OK && rlen == ST_LIBP_STATS_BYTES &&
	      rd32(resp) == 100u && rd32(resp + 36u) == 100u * 8192u / 2u, "STATS: 409600 bytes/s");
}

static void test_metadata_write_bounds(void)
{
	static uint8_t zero[512], data[512];

	library_of_three();
	data[0] = 1u;
	CHECK(st_lib_meta_write_allowed(&lib, ST_LIB_CAT_A_BLOCK, data), "the first catalog block");
	CHECK(st_lib_meta_write_allowed(&lib, ST_LIB_STATE_B_BLOCK, data), "the last (state B)");
	CHECK(!st_lib_meta_write_allowed(&lib, ST_LIB_AREA_BLOCK - 1u, data), "not the block before the area");
	CHECK(!st_lib_meta_write_allowed(&lib, ST_LIB_AREA_END, data), "not the block after it");
	CHECK(!st_lib_meta_write_allowed(&lib, 0u, data), "not the inherited metadata");
	CHECK(!st_lib_meta_write_allowed(&lib, lib.pool_start, data), "not the song pool");
	CHECK(st_lib_meta_write_allowed(&lib, LAYOUT.index_a_start, zero), "the v1.3 index, with zeros");
	CHECK(!st_lib_meta_write_allowed(&lib, LAYOUT.index_a_start, data), "the v1.3 index, with anything else: no");
	CHECK(!st_lib_meta_write_allowed(&lib, LAYOUT.index_b_start + 1u, zero), "the block after the index pair: no");
}

/* tests/test_fast_upload.c (st79) includes this file for its rig. */
#ifndef TSL_NO_MAIN
int main(void)
{
	RUN(test_blank_device_mounts_as_empty_legacy);
	RUN(test_init_and_store_several_songs);
	RUN(test_ids_are_stable_and_never_reused);
	RUN(test_reorder_moves_no_audio);
	RUN(test_delete_frees_space_and_best_fit_reuses_it);
	RUN(test_full_storage_and_too_many_songs);
	RUN(test_unverified_audio_never_commits);
	RUN(test_replace_keeps_id_and_position);
	RUN(test_insert_at_position);
	RUN(test_selection_persists_by_song_not_position);
	RUN(test_power_cut_during_upload);
	RUN(test_power_cut_during_delete);
	RUN(test_power_cut_during_replace);
	RUN(test_power_cut_during_reorder);
	RUN(test_power_cut_across_many_generations);
	RUN(test_migration_from_either_slot);
	RUN(test_migration_refuses_what_it_could_not_hold);
	RUN(test_power_cut_during_migration);
	RUN(test_init_refusals);
	RUN(test_corrupt_catalog_falls_back_or_fails_closed);
	RUN(test_freed_space_is_not_reused_while_an_older_copy_claims_it);
	RUN(test_a_write_that_lies_is_caught);
	RUN(test_a_stale_record_is_not_the_library);
	RUN(test_catalog_for_another_pool_is_not_mounted);
	RUN(test_corrupt_song_data_is_caught_by_verify);
	RUN(test_protocol_round_trip);
	RUN(test_metadata_write_bounds);

	printf("\n%d cases, %d checks, %d failures\n", g_cases, g_checks, g_failures);
	if (g_failures == 0) {
		printf("SONG LIBRARY: every transaction is atomic under power loss\n");
	}
	return g_failures ? 1 : 0;
}
#endif /* TSL_NO_MAIN */
