/*
 * st_lib.c -- see st_lib.h. Pure C; every byte of I/O is the caller's.
 */
#include "st_lib.h"

#include <string.h>

#include "st_checksum32.h"
#include "st_crc32.h"
#include "st_planar.h"

/* ---- little-endian ---------------------------------------------------- */

static uint32_t g32(const uint8_t *p, uint32_t off)
{
	return (uint32_t)p[off] | ((uint32_t)p[off + 1u] << 8) | ((uint32_t)p[off + 2u] << 16) |
	       ((uint32_t)p[off + 3u] << 24);
}

static uint16_t g16(const uint8_t *p, uint32_t off)
{
	return (uint16_t)((uint16_t)p[off] | ((uint16_t)p[off + 1u] << 8));
}

static void p32(uint8_t *p, uint32_t off, uint32_t v)
{
	p[off] = (uint8_t)v;
	p[off + 1u] = (uint8_t)(v >> 8);
	p[off + 2u] = (uint8_t)(v >> 16);
	p[off + 3u] = (uint8_t)(v >> 24);
}

static void p16(uint8_t *p, uint32_t off, uint16_t v)
{
	p[off] = (uint8_t)v;
	p[off + 1u] = (uint8_t)(v >> 8);
}

static void kick(const st_lib_io_t *io)
{
	if (io->kick != NULL) {
		io->kick(io->ctx);
	}
}

static uint32_t copy_base(uint32_t copy)
{
	return copy == 0u ? ST_LIB_CAT_A_BLOCK : ST_LIB_CAT_B_BLOCK;
}

/* ---- descriptor ------------------------------------------------------- */

void st_lib_song_serialize(const st_lib_song_t *s, uint8_t out[ST_LIB_SONG_BYTES])
{
	uint32_t i;

	memset(out, 0, ST_LIB_SONG_BYTES);
	p32(out, ST_LIB_SONG_OFF_ID, s->song_id);
	p32(out, ST_LIB_SONG_OFF_START, s->start_block);
	p32(out, ST_LIB_SONG_OFF_BLOCKS, s->block_count);
	p32(out, ST_LIB_SONG_OFF_FRAMES, s->frames);
	p32(out, ST_LIB_SONG_OFF_SECTORS, s->sector_count);
	p32(out, ST_LIB_SONG_OFF_RATE, s->sample_rate);
	p16(out, ST_LIB_SONG_OFF_CHANNELS, s->channels);
	p16(out, ST_LIB_SONG_OFF_DEPTH, s->bit_depth);
	p32(out, ST_LIB_SONG_OFF_BPM_Q8, s->bpm_q8);
	p32(out, ST_LIB_SONG_OFF_DOWNBEAT, s->downbeat_frame);
	for (i = 0; i < ST11_STEM_COUNT; i++) {
		p32(out, ST_LIB_SONG_OFF_ORIG + 4u * i, s->original_frames[i]);
		p32(out, ST_LIB_SONG_OFF_STEM_SUM + 4u * i, s->stem_checksums[i]);
	}
	p32(out, ST_LIB_SONG_OFF_SONG_SUM, s->song_checksum);
	p16(out, ST_LIB_SONG_OFF_FMT_MAJOR, s->format_major);
	p16(out, ST_LIB_SONG_OFF_FMT_MINOR, s->format_minor);
	p32(out, ST_LIB_SONG_OFF_ADDED_GEN, s->added_generation);
	memcpy(out + ST_LIB_SONG_OFF_CONTENT_ID, s->content_id, ST_LIB_CONTENT_ID_BYTES);
	memcpy(out + ST_LIB_SONG_OFF_TITLE, s->title, ST_LIB_TEXT_BYTES);
	memcpy(out + ST_LIB_SONG_OFF_ARTIST, s->artist, ST_LIB_TEXT_BYTES);
	p32(out, ST_LIB_SONG_OFF_CRC, st_crc32_compute(out, ST_LIB_SONG_OFF_CRC));
}

bool st_lib_song_deserialize(const uint8_t in[ST_LIB_SONG_BYTES], st_lib_song_t *out)
{
	uint32_t i;

	memset(out, 0, sizeof(*out));
	if (st_crc32_compute(in, ST_LIB_SONG_OFF_CRC) != g32(in, ST_LIB_SONG_OFF_CRC)) {
		return false;
	}
	out->song_id = g32(in, ST_LIB_SONG_OFF_ID);
	out->start_block = g32(in, ST_LIB_SONG_OFF_START);
	out->block_count = g32(in, ST_LIB_SONG_OFF_BLOCKS);
	out->frames = g32(in, ST_LIB_SONG_OFF_FRAMES);
	out->sector_count = g32(in, ST_LIB_SONG_OFF_SECTORS);
	out->sample_rate = g32(in, ST_LIB_SONG_OFF_RATE);
	out->channels = g16(in, ST_LIB_SONG_OFF_CHANNELS);
	out->bit_depth = g16(in, ST_LIB_SONG_OFF_DEPTH);
	out->bpm_q8 = g32(in, ST_LIB_SONG_OFF_BPM_Q8);
	out->downbeat_frame = g32(in, ST_LIB_SONG_OFF_DOWNBEAT);
	for (i = 0; i < ST11_STEM_COUNT; i++) {
		out->original_frames[i] = g32(in, ST_LIB_SONG_OFF_ORIG + 4u * i);
		out->stem_checksums[i] = g32(in, ST_LIB_SONG_OFF_STEM_SUM + 4u * i);
	}
	out->song_checksum = g32(in, ST_LIB_SONG_OFF_SONG_SUM);
	out->format_major = g16(in, ST_LIB_SONG_OFF_FMT_MAJOR);
	out->format_minor = g16(in, ST_LIB_SONG_OFF_FMT_MINOR);
	out->added_generation = g32(in, ST_LIB_SONG_OFF_ADDED_GEN);
	memcpy(out->content_id, in + ST_LIB_SONG_OFF_CONTENT_ID, ST_LIB_CONTENT_ID_BYTES);
	memcpy(out->title, in + ST_LIB_SONG_OFF_TITLE, ST_LIB_TEXT_BYTES);
	memcpy(out->artist, in + ST_LIB_SONG_OFF_ARTIST, ST_LIB_TEXT_BYTES);
	return true;
}

static uint32_t digest_of(const uint32_t stem_checksums[ST11_STEM_COUNT])
{
	uint8_t digest[4u * ST11_STEM_COUNT];
	uint32_t i;

	for (i = 0; i < ST11_STEM_COUNT; i++) {
		p32(digest, 4u * i, stem_checksums[i]);
	}
	return st_checksum32_compute(digest, sizeof(digest));
}

bool st_lib_song_check(const st_lib_song_t *s, uint32_t pool_start, uint32_t pool_blocks)
{
	if (s->format_major != ST11_FORMAT_MAJOR || s->format_minor != ST11_FORMAT_MINOR) {
		return false;
	}
	if (s->sample_rate != ST11_SAMPLE_RATE_HZ || s->channels != ST11_CHANNELS_PER_STEM ||
	    s->bit_depth != ST11_BIT_DEPTH_FOR_FORMAT(s->format_minor)) {
		return false;
	}
	if (s->frames == 0u || s->sector_count == 0u ||
	    s->sector_count != st_pl_groups_for_frames(s->frames)) {
		return false;
	}
	/* sector_count * 16 must not wrap, and must be the extent exactly. */
	if (s->sector_count > 0xFFFFFFFFu / ST11_BLOCKS_PER_SECTOR ||
	    s->block_count != s->sector_count * ST11_BLOCKS_PER_SECTOR) {
		return false;
	}
	if (s->start_block < pool_start || s->block_count > pool_blocks ||
	    s->start_block - pool_start > pool_blocks - s->block_count) {
		return false;
	}
	if ((s->start_block - pool_start) % ST11_BLOCKS_PER_SECTOR != 0u) {
		return false;
	}
	if (s->downbeat_frame >= s->frames) {
		return false;
	}
	return digest_of(s->stem_checksums) == s->song_checksum;
}

void st_lib_song_from_stix(const st_stix_record_t *r, st_lib_song_t *out)
{
	uint32_t i;

	memset(out, 0, sizeof(*out));
	out->song_id = 1u;
	out->start_block = r->song_start_block;
	out->block_count = r->song_block_count;
	out->frames = r->frames;
	out->sector_count = r->sector_count;
	out->sample_rate = r->sample_rate;
	out->channels = r->channels;
	out->bit_depth = r->bit_depth;
	out->bpm_q8 = r->bpm_q8;
	out->downbeat_frame = r->downbeat_frame;
	for (i = 0; i < ST11_STEM_COUNT; i++) {
		out->original_frames[i] = r->original_frames[i];
		out->stem_checksums[i] = r->stem_checksums[i];
	}
	out->song_checksum = r->song_checksum;
	out->format_major = r->format_major;
	out->format_minor = r->format_minor;
	memcpy(out->title, r->title, ST11_INDEX_TEXT_BYTES);
	memcpy(out->artist, r->artist, ST11_INDEX_TEXT_BYTES);
}

_Static_assert(ST11_INDEX_TEXT_BYTES <= ST_LIB_TEXT_BYTES, "a v1.3 title must fit a library title");

/* ---- record block ----------------------------------------------------- */

static void rec_build(uint8_t blk[ST_LIB_BLOCK_BYTES], uint32_t slot, const st_lib_song_t *s)
{
	memset(blk, 0, ST_LIB_BLOCK_BYTES);
	p32(blk, ST_LIB_REC_OFF_MAGIC, ST_LIB_REC_MAGIC);
	p16(blk, ST_LIB_REC_OFF_VERSION, (uint16_t)ST_LIB_VERSION);
	blk[ST_LIB_REC_OFF_SLOT] = (uint8_t)slot;
	st_lib_song_serialize(s, blk + ST_LIB_REC_OFF_SONG);
	p32(blk, ST_LIB_REC_OFF_CRC, st_crc32_compute(blk, ST_LIB_REC_OFF_CRC));
}

/* A record block is good if it is whole, is for this slot, and describes a
 * song this pool can hold. */
static bool rec_parse(const uint8_t blk[ST_LIB_BLOCK_BYTES], uint32_t slot, uint32_t pool_start,
		      uint32_t pool_blocks, st_lib_song_t *out)
{
	if (g32(blk, ST_LIB_REC_OFF_MAGIC) != ST_LIB_REC_MAGIC ||
	    g16(blk, ST_LIB_REC_OFF_VERSION) != ST_LIB_VERSION ||
	    blk[ST_LIB_REC_OFF_SLOT] != (uint8_t)slot || blk[ST_LIB_REC_OFF_FLAGS] != 0u) {
		return false;
	}
	if (st_crc32_compute(blk, ST_LIB_REC_OFF_CRC) != g32(blk, ST_LIB_REC_OFF_CRC)) {
		return false;
	}
	if (!st_lib_song_deserialize(blk + ST_LIB_REC_OFF_SONG, out)) {
		return false;
	}
	return out->song_id != 0u && st_lib_song_check(out, pool_start, pool_blocks);
}

/* The identity of a record block -- which song, where -- without unpacking
 * the whole descriptor. For carrying a record that was fully validated at
 * mount from one copy to the other: both CRCs prove it has not changed
 * since. Keeps 300 bytes off the stack at the deepest point of a commit. */
static bool rec_ident(const uint8_t blk[ST_LIB_BLOCK_BYTES], uint32_t slot, st_lib_ext_t *out)
{
	const uint8_t *const d = blk + ST_LIB_REC_OFF_SONG;

	if (g32(blk, ST_LIB_REC_OFF_MAGIC) != ST_LIB_REC_MAGIC ||
	    g16(blk, ST_LIB_REC_OFF_VERSION) != ST_LIB_VERSION ||
	    blk[ST_LIB_REC_OFF_SLOT] != (uint8_t)slot || blk[ST_LIB_REC_OFF_FLAGS] != 0u) {
		return false;
	}
	if (st_crc32_compute(blk, ST_LIB_REC_OFF_CRC) != g32(blk, ST_LIB_REC_OFF_CRC) ||
	    st_crc32_compute(d, ST_LIB_SONG_OFF_CRC) != g32(d, ST_LIB_SONG_OFF_CRC)) {
		return false;
	}
	out->id = g32(d, ST_LIB_SONG_OFF_ID);
	out->start = g32(d, ST_LIB_SONG_OFF_START);
	out->blocks = g32(d, ST_LIB_SONG_OFF_BLOCKS);
	return out->id != 0u;
}

/* ---- header block ----------------------------------------------------- */

static bool hdr_plausible(const uint8_t h[ST_LIB_BLOCK_BYTES], uint32_t pool_start,
			  uint32_t pool_blocks)
{
	uint32_t count, i, j;

	if (g32(h, ST_LIB_HDR_OFF_MAGIC) != ST_LIB_HDR_MAGIC ||
	    g16(h, ST_LIB_HDR_OFF_VERSION) != ST_LIB_VERSION ||
	    g16(h, ST_LIB_HDR_OFF_MAX_SONGS) != ST_LIB_MAX_SONGS) {
		return false;
	}
	if (st_crc32_compute(h, ST_LIB_HDR_OFF_CRC) != g32(h, ST_LIB_HDR_OFF_CRC)) {
		return false;
	}
	if (g32(h, ST_LIB_HDR_OFF_GENERATION) == 0u || g32(h, ST_LIB_HDR_OFF_NEXT_ID) == 0u) {
		return false;
	}
	/* A catalog written for a different pool describes a different device. */
	if (g32(h, ST_LIB_HDR_OFF_POOL_START) != pool_start ||
	    g32(h, ST_LIB_HDR_OFF_POOL_BLOCKS) != pool_blocks) {
		return false;
	}
	count = g16(h, ST_LIB_HDR_OFF_COUNT);
	if (count > ST_LIB_MAX_SONGS) {
		return false;
	}
	for (i = 0; i < ST_LIB_MAX_SONGS; i++) {
		const uint8_t s = h[ST_LIB_HDR_OFF_PLAYLIST + i];

		if (i >= count) {
			if (s != ST_LIB_NO_SLOT) {
				return false;
			}
			continue;
		}
		if (s >= ST_LIB_MAX_SONGS) {
			return false;
		}
		for (j = 0; j < i; j++) {
			if (h[ST_LIB_HDR_OFF_PLAYLIST + j] == s) {
				return false;   /* one slot, two positions */
			}
		}
	}
	return true;
}

static bool extents_overlap(uint32_t a_start, uint32_t a_blocks, uint32_t b_start,
			    uint32_t b_blocks)
{
	return a_start < b_start + b_blocks && b_start < a_start + a_blocks;
}

static void lib_clear_catalog(st_lib_t *lib)
{
	lib->song_count = 0u;
	lib->sel_pos = 0u;
	lib->generation = 0u;
	lib->next_song_id = 1u;
	memset(lib->playlist, ST_LIB_NO_SLOT, sizeof(lib->playlist));
	memset(lib->ext, 0, sizeof(lib->ext));
}

/* Loads catalog copy `copy` into lib. work[0] = header, work[1] = record.
 * On false, lib's catalog fields are cleared. */
static bool load_copy(st_lib_t *lib, const st_lib_io_t *io, uint8_t *work, uint32_t copy)
{
	uint8_t *const h = work;
	uint8_t *const r = work + ST_LIB_BLOCK_BYTES;
	const uint32_t base = copy_base(copy);
	uint32_t count, i, j;

	lib_clear_catalog(lib);
	if (!io->read(io->ctx, base, h, 1u) ||
	    !hdr_plausible(h, lib->pool_start, lib->pool_blocks)) {
		return false;
	}
	count = g16(h, ST_LIB_HDR_OFF_COUNT);
	for (i = 0; i < count; i++) {
		const uint32_t slot = h[ST_LIB_HDR_OFF_PLAYLIST + i];
		st_lib_song_t s;

		kick(io);
		if (!io->read(io->ctx, base + 1u + slot, r, 1u) ||
		    g32(r, ST_LIB_REC_OFF_SONG + ST_LIB_SONG_OFF_CRC) !=
			    g32(h, ST_LIB_HDR_OFF_REC_CRC + 4u * slot) ||
		    !rec_parse(r, slot, lib->pool_start, lib->pool_blocks, &s) ||
		    s.song_id >= g32(h, ST_LIB_HDR_OFF_NEXT_ID)) {
			lib_clear_catalog(lib);
			return false;
		}
		for (j = 0; j < i; j++) {
			const st_lib_ext_t *o = &lib->ext[lib->playlist[j]];

			if (o->id == s.song_id ||
			    extents_overlap(o->start, o->blocks, s.start_block, s.block_count)) {
				lib_clear_catalog(lib);
				return false;
			}
		}
		lib->playlist[i] = (uint8_t)slot;
		lib->ext[slot].id = s.song_id;
		lib->ext[slot].start = s.start_block;
		lib->ext[slot].blocks = s.block_count;
	}
	lib->song_count = (uint8_t)count;
	lib->generation = g32(h, ST_LIB_HDR_OFF_GENERATION);
	lib->next_song_id = g32(h, ST_LIB_HDR_OFF_NEXT_ID);
	lib->active_copy = (uint8_t)copy;
	return true;
}

/* ---- selection state -------------------------------------------------- */

static bool state_parse(const uint8_t *b, uint32_t *seq, uint32_t *song_id)
{
	if (g32(b, ST_LIB_STATE_OFF_MAGIC) != ST_LIB_STATE_MAGIC ||
	    st_crc32_compute(b, ST_LIB_STATE_OFF_CRC) != g32(b, ST_LIB_STATE_OFF_CRC)) {
		return false;
	}
	*seq = g32(b, ST_LIB_STATE_OFF_SEQ);
	*song_id = g32(b, ST_LIB_STATE_OFF_SONG_ID);
	return true;
}

static void state_load(st_lib_t *lib, const st_lib_io_t *io, uint8_t *work)
{
	uint32_t seq[2] = { 0u, 0u }, id[2] = { 0u, 0u };
	bool ok[2];
	uint32_t pick;
	int pos;

	ok[0] = io->read(io->ctx, ST_LIB_STATE_A_BLOCK, work, 1u) &&
		state_parse(work, &seq[0], &id[0]);
	ok[1] = io->read(io->ctx, ST_LIB_STATE_B_BLOCK, work, 1u) &&
		state_parse(work, &seq[1], &id[1]);
	lib->state_seq = 0u;
	lib->state_copy = 1u;      /* so the first write lands in A */
	lib->sel_pos = 0u;
	if (!ok[0] && !ok[1]) {
		return;
	}
	pick = (ok[1] && (!ok[0] || seq[1] > seq[0])) ? 1u : 0u;
	lib->state_seq = seq[pick];
	lib->state_copy = (uint8_t)pick;
	pos = st_lib_pos_of_id(lib, id[pick]);
	if (pos >= 0) {
		lib->sel_pos = (uint8_t)pos;
	}
}

/* ---- legacy ----------------------------------------------------------- */

/* Reads the v1.3 A/B index. work[0], work[1] = the two blocks. */
static bool legacy_read(const st_lib_t *lib, const st_lib_io_t *io, uint8_t *work,
			st_stix_library_state_t *out)
{
	const uint32_t half = lib->pool_blocks / 2u;

	if (!io->read(io->ctx, lib->legacy_index_a, work, 1u) ||
	    !io->read(io->ctx, lib->legacy_index_b, work + ST_LIB_BLOCK_BYTES, 1u)) {
		return false;
	}
	st_stix_read_library(work, work + ST_LIB_BLOCK_BYTES, lib->pool_start, half,
			      lib->pool_start + half, half, out);
	return true;
}

static void mount_legacy(st_lib_t *lib, const st_lib_io_t *io, uint8_t *work)
{
	st_stix_library_state_t st;

	lib_clear_catalog(lib);
	lib->mode = ST_LIB_MODE_LEGACY;
	lib->legacy_blank = 1u;
	if (!legacy_read(lib, io, work, &st) || st.status != ST_STIX_LIB_OK) {
		return;
	}
	lib->legacy_blank = 0u;
	if ((st.active.flags & ST11_IX_FLAG_SONG_PRESENT) == 0u) {
		return;
	}
	lib->playlist[0] = 0u;
	lib->ext[0].id = 1u;
	lib->ext[0].start = st.active.song_start_block;
	lib->ext[0].blocks = st.active.song_block_count;
	lib->song_count = 1u;
	lib->next_song_id = 2u;
}

/* ---- mount ------------------------------------------------------------ */

/* Do the two copies describe the same library? Same songs in the same
 * order from the same records -- everything but the generation. */
static bool headers_agree(const st_lib_io_t *io, uint8_t *work)
{
	uint8_t *const a = work;
	uint8_t *const b = work + ST_LIB_BLOCK_BYTES;

	if (!io->read(io->ctx, ST_LIB_CAT_A_BLOCK, a, 1u) ||
	    !io->read(io->ctx, ST_LIB_CAT_B_BLOCK, b, 1u)) {
		return false;
	}
	if (st_crc32_compute(a, ST_LIB_HDR_OFF_CRC) != g32(a, ST_LIB_HDR_OFF_CRC) ||
	    st_crc32_compute(b, ST_LIB_HDR_OFF_CRC) != g32(b, ST_LIB_HDR_OFF_CRC)) {
		return false;
	}
	return g32(a, ST_LIB_HDR_OFF_MAGIC) == ST_LIB_HDR_MAGIC &&
	       g32(b, ST_LIB_HDR_OFF_MAGIC) == ST_LIB_HDR_MAGIC &&
	       memcmp(a + ST_LIB_HDR_OFF_NEXT_ID, b + ST_LIB_HDR_OFF_NEXT_ID,
		      ST_LIB_HDR_OFF_CRC - ST_LIB_HDR_OFF_NEXT_ID) == 0;
}

void st_lib_mount(st_lib_t *lib, const st_lib_io_t *io, uint8_t *work,
		  const st11_region_layout_t *layout)
{
	uint32_t gen[2] = { 0u, 0u };
	bool magic_seen = false;
	uint32_t c, first;

	memset(lib, 0, sizeof(*lib));
	lib_clear_catalog(lib);
	lib->mode = ST_LIB_MODE_UNAVAILABLE;
	/* The pool is the two v1.3 song regions as one. They are computed
	 * adjacent and equal; anything else is not a layout this knows. */
	if (layout->song_a_blocks == 0u || layout->song_a_blocks != layout->song_b_blocks ||
	    layout->song_b_start != layout->song_a_start + layout->song_a_blocks ||
	    layout->song_a_start < ST_LIB_AREA_END) {
		return;
	}
	lib->pool_start = layout->song_a_start;
	lib->pool_blocks = layout->song_a_blocks + layout->song_b_blocks;
	lib->legacy_index_a = layout->index_a_start;
	lib->legacy_index_b = layout->index_b_start;

	for (c = 0; c < 2u; c++) {
		if (io->read(io->ctx, copy_base(c), work, 1u)) {
			if (g32(work, ST_LIB_HDR_OFF_MAGIC) == ST_LIB_HDR_MAGIC) {
				magic_seen = true;
			}
			if (hdr_plausible(work, lib->pool_start, lib->pool_blocks)) {
				gen[c] = g32(work, ST_LIB_HDR_OFF_GENERATION);
			}
		}
	}
	/* Newest first; the older one only if the newer does not hold up. */
	first = (gen[1] > gen[0]) ? 1u : 0u;
	for (c = 0; c < 2u; c++) {
		const uint32_t copy = (c == 0u) ? first : (first ^ 1u);

		if (gen[copy] != 0u && load_copy(lib, io, work, copy)) {
			lib->mode = ST_LIB_MODE_LIBRARY;
			/* A mirror only if this is the copy that was tried
			 * first: having had to fall back means the other
			 * one is known bad, whatever its header says. */
			lib->mirror_ok = (c == 0u && headers_agree(io, work)) ? 1u : 0u;
			state_load(lib, io, work);
			return;
		}
	}
	mount_legacy(lib, io, work);
	if (magic_seen && lib->legacy_blank != 0u) {
		/* There was a catalog, nothing validates, and there is no
		 * v1.3 song to fall back on. Fail closed. */
		lib->mode = ST_LIB_MODE_CORRUPT;
	}
}

/* ---- queries ---------------------------------------------------------- */

int st_lib_pos_of_id(const st_lib_t *lib, uint32_t song_id)
{
	uint32_t i;

	if (song_id == 0u) {
		return -1;
	}
	for (i = 0; i < lib->song_count; i++) {
		if (lib->ext[lib->playlist[i]].id == song_id) {
			return (int)i;
		}
	}
	return -1;
}

uint32_t st_lib_id_at(const st_lib_t *lib, uint32_t pos)
{
	return (pos < lib->song_count) ? lib->ext[lib->playlist[pos]].id : 0u;
}

uint32_t st_lib_selected_id(const st_lib_t *lib)
{
	return st_lib_id_at(lib, lib->sel_pos);
}

/* The lowest-addressed extent starting at or after `cursor`, or NULL. */
static const st_lib_ext_t *next_extent(const st_lib_t *lib, uint32_t cursor)
{
	const st_lib_ext_t *best = NULL;
	uint32_t i;

	for (i = 0; i < lib->song_count; i++) {
		const st_lib_ext_t *e = &lib->ext[lib->playlist[i]];

		if (e->start >= cursor && (best == NULL || e->start < best->start)) {
			best = e;
		}
	}
	return best;
}

/* Walks the free gaps in address order. Returns false when there are no
 * more; otherwise the gap (start, blocks) and an advanced cursor. */
static bool next_gap(const st_lib_t *lib, uint32_t *cursor, uint32_t *gap_start,
		     uint32_t *gap_blocks)
{
	const uint32_t end = lib->pool_start + lib->pool_blocks;

	while (*cursor < end) {
		const st_lib_ext_t *e = next_extent(lib, *cursor);
		const uint32_t stop = (e != NULL) ? e->start : end;

		*gap_start = *cursor;
		*gap_blocks = stop - *cursor;
		*cursor = (e != NULL) ? e->start + e->blocks : end;
		if (*gap_blocks > 0u) {
			return true;
		}
	}
	return false;
}

void st_lib_space(const st_lib_t *lib, st_lib_space_t *out)
{
	uint32_t cursor = lib->pool_start, gs, gb, i;

	memset(out, 0, sizeof(*out));
	if (lib->mode == ST_LIB_MODE_UNAVAILABLE) {
		return;
	}
	out->total_blocks = lib->pool_blocks;
	for (i = 0; i < lib->song_count; i++) {
		out->used_blocks += lib->ext[lib->playlist[i]].blocks;
	}
	out->free_blocks = out->total_blocks - out->used_blocks;
	while (next_gap(lib, &cursor, &gs, &gb)) {
		if (gb > out->largest_free_blocks) {
			out->largest_free_blocks = gb;
		}
	}
}

bool st_lib_alloc(const st_lib_t *lib, uint32_t blocks, uint32_t *start)
{
	uint32_t cursor = lib->pool_start, gs, gb;
	uint32_t best_blocks = 0u;
	bool found = false;

	if (blocks == 0u || blocks % ST11_BLOCKS_PER_SECTOR != 0u) {
		return false;
	}
	while (next_gap(lib, &cursor, &gs, &gb)) {
		if (gb >= blocks && (!found || gb < best_blocks)) {
			found = true;
			best_blocks = gb;
			*start = gs;
		}
	}
	return found;
}

st_lib_status_t st_lib_get_song(const st_lib_t *lib, const st_lib_io_t *io, uint8_t *work,
				uint32_t pos, st_lib_song_t *out)
{
	uint32_t slot;

	if (lib->mode == ST_LIB_MODE_UNAVAILABLE) {
		return ST_LIB_ERR_UNAVAILABLE;
	}
	if (lib->mode == ST_LIB_MODE_CORRUPT) {
		return ST_LIB_ERR_CORRUPT;
	}
	if (pos >= lib->song_count) {
		return ST_LIB_ERR_NOT_FOUND;
	}
	if (lib->mode == ST_LIB_MODE_LEGACY) {
		st_stix_library_state_t st;

		if (!legacy_read(lib, io, work, &st)) {
			return ST_LIB_ERR_IO;
		}
		if (st.status != ST_STIX_LIB_OK ||
		    (st.active.flags & ST11_IX_FLAG_SONG_PRESENT) == 0u ||
		    st.active.song_start_block != lib->ext[0].start ||
		    st.active.song_block_count != lib->ext[0].blocks) {
			return ST_LIB_ERR_CORRUPT;
		}
		st_lib_song_from_stix(&st.active, out);
		return ST_LIB_OK;
	}
	slot = lib->playlist[pos];
	if (!io->read(io->ctx, copy_base(lib->active_copy) + 1u + slot, work, 1u)) {
		return ST_LIB_ERR_IO;
	}
	/* The record must still be the one that was mounted: same song, same
	 * place. A block that has rotted since fails its CRC in rec_parse(). */
	if (!rec_parse(work, slot, lib->pool_start, lib->pool_blocks, out) ||
	    out->song_id != lib->ext[slot].id || out->start_block != lib->ext[slot].start ||
	    out->block_count != lib->ext[slot].blocks) {
		return ST_LIB_ERR_CORRUPT;
	}
	return ST_LIB_OK;
}

/* ---- the commit ------------------------------------------------------- */

/* Writes one block and proves it landed. `scratch` is clobbered. */
static bool write_verified(const st_lib_io_t *io, uint32_t block, const uint8_t *data,
			   uint8_t *scratch)
{
	if (!io->write(io->ctx, block, data, 1u)) {
		return false;
	}
	if (!io->read(io->ctx, block, scratch, 1u)) {
		return false;
	}
	return memcmp(scratch, data, ST_LIB_BLOCK_BYTES) == 0;
}

/*
 * Writes one whole catalog copy: every record the playlist names, each
 * verified, then -- after a flush -- the header that vouches for them.
 *
 * Each record is taken from copy `src` (and must be the song RAM holds for
 * that slot), except slot `put_slot`, which is built from *put. With
 * src == ST_LIB_NO_COPY there is nothing to take records from.
 *
 * Until the header write returns, copy `dst` is not a catalog a mount would
 * choose. work[0] = header being built, work[1] = record, work[2] = compare.
 */
#define ST_LIB_NO_COPY 2u

static st_lib_status_t write_copy(const st_lib_t *lib, const st_lib_io_t *io, uint8_t *work,
				  uint32_t dst_copy, uint32_t src_copy, const uint8_t *playlist,
				  uint32_t count, uint32_t put_slot, const st_lib_song_t *put,
				  uint32_t next_song_id, uint32_t generation)
{
	uint8_t *const h = work;
	uint8_t *const r = work + ST_LIB_BLOCK_BYTES;
	uint8_t *const x = work + 2u * ST_LIB_BLOCK_BYTES;
	const uint32_t dst = copy_base(dst_copy);
	uint32_t i;

	if (count > ST_LIB_MAX_SONGS || generation == 0u || dst_copy == src_copy) {
		return ST_LIB_ERR_BAD_ARG;
	}
	memset(h, 0, ST_LIB_BLOCK_BYTES);
	p32(h, ST_LIB_HDR_OFF_MAGIC, ST_LIB_HDR_MAGIC);
	p16(h, ST_LIB_HDR_OFF_VERSION, (uint16_t)ST_LIB_VERSION);
	p16(h, ST_LIB_HDR_OFF_MAX_SONGS, (uint16_t)ST_LIB_MAX_SONGS);
	p32(h, ST_LIB_HDR_OFF_GENERATION, generation);
	p32(h, ST_LIB_HDR_OFF_NEXT_ID, next_song_id);
	p16(h, ST_LIB_HDR_OFF_COUNT, (uint16_t)count);
	p32(h, ST_LIB_HDR_OFF_POOL_START, lib->pool_start);
	p32(h, ST_LIB_HDR_OFF_POOL_BLOCKS, lib->pool_blocks);
	memset(h + ST_LIB_HDR_OFF_PLAYLIST, ST_LIB_NO_SLOT, ST_LIB_MAX_SONGS);

	for (i = 0; i < count; i++) {
		const uint32_t slot = playlist[i];

		kick(io);
		if (slot >= ST_LIB_MAX_SONGS) {
			return ST_LIB_ERR_BAD_ARG;
		}
		if (slot == put_slot && put != NULL) {
			rec_build(r, slot, put);
		} else {
			st_lib_ext_t e;

			if (src_copy == ST_LIB_NO_COPY ||
			    !io->read(io->ctx, copy_base(src_copy) + 1u + slot, r, 1u)) {
				return ST_LIB_ERR_IO;
			}
			/* Never carry a record forward that is not the song RAM
			 * believes is in that slot. */
			if (!rec_ident(r, slot, &e) || e.id != lib->ext[slot].id ||
			    e.start != lib->ext[slot].start || e.blocks != lib->ext[slot].blocks) {
				return ST_LIB_ERR_CORRUPT;
			}
		}
		/* Already there, byte for byte? Then it need not be written:
		 * a reorder rewrites two headers, not a hundred and thirty
		 * blocks. */
		if (!io->read(io->ctx, dst + 1u + slot, x, 1u) ||
		    memcmp(x, r, ST_LIB_BLOCK_BYTES) != 0) {
			if (!write_verified(io, dst + 1u + slot, r, x)) {
				return ST_LIB_ERR_IO;
			}
		}
		h[ST_LIB_HDR_OFF_PLAYLIST + i] = (uint8_t)slot;
		/* WHAT THE HEADER VOUCHES FOR IS THE DESCRIPTOR'S OWN CRC -- the
		 * four bytes the descriptor ends with, which rec_parse() has
		 * (or, for a carried record, rec_ident() has) just verified
		 * against the descriptor's content.
		 *
		 * Not a CRC over the record block. A CRC that runs across data
		 * followed by that data's own CRC no longer depends on the
		 * data: it comes out the same for every intact record in a
		 * slot, and a header holding it would accept any older record
		 * of that slot as its own. tests/test_song_library.c found
		 * exactly that (test_a_stale_record_is_not_the_library). */
		p32(h, ST_LIB_HDR_OFF_REC_CRC + 4u * slot,
		    g32(r, ST_LIB_REC_OFF_SONG + ST_LIB_SONG_OFF_CRC));
	}
	p32(h, ST_LIB_HDR_OFF_CRC, st_crc32_compute(h, ST_LIB_HDR_OFF_CRC));

	/* Everything the header is about to vouch for must be on the medium
	 * before the header is. */
	if (!io->flush(io->ctx)) {
		return ST_LIB_ERR_IO;
	}
	if (!write_verified(io, dst, h, x)) {
		return ST_LIB_ERR_IO;
	}
	return io->flush(io->ctx) ? ST_LIB_OK : ST_LIB_ERR_IO;
}

/*
 * Brings the copy that is not current up to date with the one that is, one
 * generation on. After it both copies describe the same library, which is
 * what makes it safe to hand out the space a delete or a replacement freed:
 * no generation a mount could ever fall back to still claims it.
 */
st_lib_status_t st_lib_mirror(st_lib_t *lib, const st_lib_io_t *io, uint8_t *work)
{
	const uint32_t dst = (uint32_t)lib->active_copy ^ 1u;
	st_lib_status_t st;

	if (lib->mode != ST_LIB_MODE_LIBRARY) {
		return ST_LIB_ERR_NOT_LIBRARY;
	}
	if (lib->mirror_ok != 0u) {
		return ST_LIB_OK;
	}
	if (lib->generation == 0xFFFFFFFFu) {
		return ST_LIB_ERR_FULL;
	}
	st = write_copy(lib, io, work, dst, lib->active_copy, lib->playlist, lib->song_count,
			ST_LIB_NO_SLOT, NULL, lib->next_song_id, lib->generation + 1u);
	if (st != ST_LIB_OK) {
		return st;
	}
	lib->generation += 1u;
	lib->active_copy = (uint8_t)dst;
	lib->mirror_ok = 1u;
	return ST_LIB_OK;
}

/*
 * THE ONE PLACE THE LIBRARY CHANGES.
 *
 * The new catalog goes into the copy that is not current; the header write
 * inside write_copy() is the commit. RAM changes only after it has landed.
 * Then the other copy is mirrored. A failure in the mirror is not a failed
 * transaction -- the change is durable -- but it leaves mirror_ok clear,
 * and no upload will be given space until a mirror succeeds.
 */
static st_lib_status_t commit(st_lib_t *lib, const st_lib_io_t *io, uint8_t *work,
			      const uint8_t *playlist, uint32_t count, uint32_t put_slot,
			      const st_lib_song_t *put, uint32_t next_song_id, bool fresh)
{
	const uint32_t dst_copy = fresh ? 0u : ((uint32_t)lib->active_copy ^ 1u);
	const uint32_t generation = fresh ? 1u : lib->generation + 1u;
	uint8_t used[ST_LIB_MAX_SONGS];
	st_lib_status_t st;
	uint32_t i;

	if (count > ST_LIB_MAX_SONGS || generation >= 0xFFFFFFFEu) {
		return ST_LIB_ERR_BAD_ARG;
	}
	st = write_copy(lib, io, work, dst_copy, fresh ? ST_LIB_NO_COPY : lib->active_copy,
			playlist, count, put_slot, put, next_song_id, generation);
	if (st != ST_LIB_OK) {
		return st;
	}

	/* It is the library now. Only here does RAM change. */
	memset(used, 0, sizeof(used));
	for (i = 0; i < count; i++) {
		used[playlist[i]] = 1u;
	}
	if (put != NULL && put_slot < ST_LIB_MAX_SONGS) {
		lib->ext[put_slot].id = put->song_id;
		lib->ext[put_slot].start = put->start_block;
		lib->ext[put_slot].blocks = put->block_count;
	}
	for (i = 0; i < ST_LIB_MAX_SONGS; i++) {
		if (used[i] == 0u) {
			memset(&lib->ext[i], 0, sizeof(lib->ext[i]));
		}
	}
	memmove(lib->playlist, playlist, count);
	memset(lib->playlist + count, ST_LIB_NO_SLOT, ST_LIB_MAX_SONGS - count);
	lib->song_count = (uint8_t)count;
	lib->generation = generation;
	lib->next_song_id = next_song_id;
	lib->active_copy = (uint8_t)dst_copy;
	lib->mode = ST_LIB_MODE_LIBRARY;
	lib->mirror_ok = 0u;
	(void)st_lib_mirror(lib, io, work);
	return ST_LIB_OK;
}

/* Writes the selection to the state block that is not the newest. */
static st_lib_status_t state_write(st_lib_t *lib, const st_lib_io_t *io, uint8_t *work)
{
	uint8_t *const b = work;
	const uint32_t dst_copy = (uint32_t)lib->state_copy ^ 1u;
	const uint32_t seq = lib->state_seq + 1u;

	memset(b, 0, ST_LIB_BLOCK_BYTES);
	p32(b, ST_LIB_STATE_OFF_MAGIC, ST_LIB_STATE_MAGIC);
	p32(b, ST_LIB_STATE_OFF_SEQ, seq);
	p32(b, ST_LIB_STATE_OFF_SONG_ID, st_lib_selected_id(lib));
	p32(b, ST_LIB_STATE_OFF_CRC, st_crc32_compute(b, ST_LIB_STATE_OFF_CRC));
	if (!io->write(io->ctx, dst_copy == 0u ? ST_LIB_STATE_A_BLOCK : ST_LIB_STATE_B_BLOCK, b,
		       1u)) {
		return ST_LIB_ERR_IO;
	}
	lib->state_copy = (uint8_t)dst_copy;
	lib->state_seq = seq;
	return ST_LIB_OK;
}

st_lib_status_t st_lib_select(st_lib_t *lib, const st_lib_io_t *io, uint8_t *work, uint32_t pos,
			      bool persist)
{
	if (lib->mode != ST_LIB_MODE_LIBRARY && lib->mode != ST_LIB_MODE_LEGACY) {
		return ST_LIB_ERR_UNAVAILABLE;
	}
	if (pos >= lib->song_count) {
		return ST_LIB_ERR_NOT_FOUND;
	}
	lib->sel_pos = (uint8_t)pos;
	if (!persist || lib->mode != ST_LIB_MODE_LIBRARY) {
		return ST_LIB_OK;
	}
	return state_write(lib, io, work);
}

/* ---- init / migration ------------------------------------------------- */

st_lib_status_t st_lib_init(st_lib_t *lib, const st_lib_io_t *io, uint8_t *work, uint32_t flags)
{
	uint8_t playlist[1] = { 0u };
	st_lib_song_t song;
	bool adopt = false;
	st_lib_status_t st;

	if (lib->mode == ST_LIB_MODE_UNAVAILABLE) {
		return ST_LIB_ERR_UNAVAILABLE;
	}
	if (lib->mode == ST_LIB_MODE_LIBRARY && (flags & ST_LIB_INIT_FORCE) == 0u) {
		return ST_LIB_ERR_ALREADY_INIT;
	}
	if (lib->mode == ST_LIB_MODE_CORRUPT && (flags & ST_LIB_INIT_FORCE) == 0u) {
		return ST_LIB_ERR_CORRUPT;
	}
	if (lib->mode == ST_LIB_MODE_LEGACY && lib->song_count == 1u &&
	    (flags & ST_LIB_INIT_ADOPT_LEGACY) != 0u) {
		st = st_lib_get_song(lib, io, work, 0u, &song);
		if (st != ST_LIB_OK) {
			return st;
		}
		/* The v1.3 song stays exactly where it is; the catalog points
		 * at it. If it is not something the library could hold, say
		 * so rather than adopt a record that will not mount. */
		if (!st_lib_song_check(&song, lib->pool_start, lib->pool_blocks)) {
			return ST_LIB_ERR_LEGACY_UNSAFE;
		}
		song.song_id = 1u;
		song.added_generation = 1u;
		adopt = true;
	}

	/* NO OLD HEADER MAY SURVIVE INTO THE NEW CATALOG'S LIFETIME. Both are
	 * blanked first -- B, then A -- so that while copy A's records are
	 * being written there is no header, current or stale, that could
	 * come to vouch for them, and no older generation in B to fall back
	 * to and mistake for the library. A power cut after this and before
	 * the commit leaves no catalog at all, which mounts as the v1.3
	 * storage it still is: the index pair has not been touched yet. */
	memset(work, 0, ST_LIB_BLOCK_BYTES);
	if (!io->write(io->ctx, ST_LIB_CAT_B_BLOCK, work, 1u) ||
	    !io->write(io->ctx, ST_LIB_CAT_A_BLOCK, work, 1u) || !io->flush(io->ctx)) {
		return ST_LIB_ERR_IO;
	}
	if (lib->mode != ST_LIB_MODE_LEGACY) {
		lib_clear_catalog(lib);
		lib->mode = ST_LIB_MODE_LEGACY;
		lib->legacy_blank = 1u;
	}

	lib->active_copy = 1u;      /* unused by a fresh commit; keeps dst = A */
	st = commit(lib, io, work, playlist, adopt ? 1u : 0u, adopt ? 0u : ST_LIB_NO_SLOT,
		    adopt ? &song : NULL, adopt ? 2u : 1u, true);
	if (st != ST_LIB_OK) {
		return st;
	}
	lib->sel_pos = 0u;
	lib->state_seq = 0u;
	lib->state_copy = 1u;

	/* The catalog is durable. Only now retire the v1.3 index, so that an
	 * older firmware sees blank storage rather than a song whose extent
	 * the library is now free to reuse. A failure here is not a failed
	 * init: the catalog wins at mount whatever these two blocks hold. */
	memset(work, 0, ST_LIB_BLOCK_BYTES);
	(void)io->write(io->ctx, lib->legacy_index_a, work, 1u);
	(void)io->write(io->ctx, lib->legacy_index_b, work, 1u);
	(void)io->flush(io->ctx);
	lib->legacy_blank = 1u;
	return ST_LIB_OK;
}

/* ---- delete / reorder ------------------------------------------------- */

st_lib_status_t st_lib_delete(st_lib_t *lib, const st_lib_io_t *io, uint8_t *work,
			      uint32_t song_id)
{
	uint8_t playlist[ST_LIB_MAX_SONGS];
	const uint32_t selected = st_lib_selected_id(lib);
	uint32_t old_sel = lib->sel_pos;
	uint32_t n = 0u, i;
	st_lib_status_t st;
	int pos;

	if (lib->mode != ST_LIB_MODE_LIBRARY) {
		return ST_LIB_ERR_NOT_LIBRARY;
	}
	pos = st_lib_pos_of_id(lib, song_id);
	if (pos < 0) {
		return ST_LIB_ERR_NOT_FOUND;
	}
	for (i = 0; i < lib->song_count; i++) {
		if (i != (uint32_t)pos) {
			playlist[n++] = lib->playlist[i];
		}
	}
	st = commit(lib, io, work, playlist, n, ST_LIB_NO_SLOT, NULL, lib->next_song_id, false);
	if (st != ST_LIB_OK) {
		return st;
	}
	/* The selection follows the song, not the position -- unless the
	 * song is the one that went, and then it is whatever took its place. */
	if (selected != song_id) {
		const int p = st_lib_pos_of_id(lib, selected);

		lib->sel_pos = (uint8_t)(p >= 0 ? p : 0);
	} else {
		if (old_sel >= n) {
			old_sel = (n > 0u) ? n - 1u : 0u;
		}
		lib->sel_pos = (uint8_t)old_sel;
		if (n > 0u) {
			(void)state_write(lib, io, work);
		}
	}
	return ST_LIB_OK;
}

st_lib_status_t st_lib_reorder(st_lib_t *lib, const st_lib_io_t *io, uint8_t *work,
			       const uint8_t *ids_le, uint32_t n)
{
	uint8_t playlist[ST_LIB_MAX_SONGS];
	const uint32_t selected = st_lib_selected_id(lib);
	st_lib_status_t st;
	uint32_t i, j;
	int p;

	if (lib->mode != ST_LIB_MODE_LIBRARY) {
		return ST_LIB_ERR_NOT_LIBRARY;
	}
	if (n != lib->song_count) {
		return ST_LIB_ERR_BAD_ORDER;
	}
	for (i = 0; i < n; i++) {
		const uint32_t id = g32(ids_le, 4u * i);
		const int pos = st_lib_pos_of_id(lib, id);

		if (pos < 0) {
			return ST_LIB_ERR_BAD_ORDER;
		}
		for (j = 0; j < i; j++) {
			if (g32(ids_le, 4u * j) == id) {
				return ST_LIB_ERR_BAD_ORDER;
			}
		}
		playlist[i] = lib->playlist[pos];
	}
	st = commit(lib, io, work, playlist, n, ST_LIB_NO_SLOT, NULL, lib->next_song_id, false);
	if (st != ST_LIB_OK) {
		return st;
	}
	p = st_lib_pos_of_id(lib, selected);
	lib->sel_pos = (uint8_t)(p >= 0 ? p : 0);
	return ST_LIB_OK;
}

/* ---- upload ----------------------------------------------------------- */

void st_lib_upload_abort(st_lib_upload_t *up)
{
	memset(up, 0, sizeof(*up));
}

st_lib_status_t st_lib_upload_begin(st_lib_t *lib, st_lib_upload_t *up, const st_lib_io_t *io,
				    uint8_t *work, uint32_t block_count, uint32_t replace_id)
{
	uint32_t start;

	st_lib_upload_abort(up);
	if (lib->mode != ST_LIB_MODE_LIBRARY) {
		return (lib->mode == ST_LIB_MODE_LEGACY) ? ST_LIB_ERR_NOT_LIBRARY
		       : (lib->mode == ST_LIB_MODE_CORRUPT) ? ST_LIB_ERR_CORRUPT
							     : ST_LIB_ERR_UNAVAILABLE;
	}
	if (block_count == 0u || block_count % ST11_BLOCKS_PER_SECTOR != 0u) {
		return ST_LIB_ERR_BAD_ARG;
	}
	if (replace_id != 0u) {
		if (st_lib_pos_of_id(lib, replace_id) < 0) {
			return ST_LIB_ERR_NOT_FOUND;
		}
	} else if (lib->song_count >= ST_LIB_MAX_SONGS) {
		return ST_LIB_ERR_FULL;
	}
	/* NO SPACE IS HANDED OUT WHILE AN OLDER CATALOG STILL CLAIMS IT. If
	 * the last transaction's mirror did not complete, the other copy may
	 * list a song whose extent is free in this one -- and that copy is
	 * what a mount falls back to if this one is ever unreadable. Bring it
	 * up to date first, or do not start. */
	if (st_lib_mirror(lib, io, work) != ST_LIB_OK) {
		return ST_LIB_ERR_IO;
	}
	/* The song being replaced stays where it is, and stays playable,
	 * until the new one has committed: the new audio needs its own room. */
	if (!st_lib_alloc(lib, block_count, &start)) {
		return ST_LIB_ERR_NO_SPACE;
	}
	up->open = true;
	up->replace_id = replace_id;
	up->start = start;
	up->blocks = block_count;
	st_song_acc_reset(&up->acc);
	return ST_LIB_OK;
}

bool st_lib_upload_allows(const st_lib_upload_t *up, uint32_t block, uint32_t n)
{
	return up->open && n > 0u && n <= up->blocks && block >= up->start &&
	       block - up->start <= up->blocks - n;
}

void st_lib_upload_sector(st_lib_upload_t *up, uint32_t seq,
			  const uint8_t sector[ST11_SECTOR_BYTES])
{
	if (up->open) {
		st_song_acc_sector(&up->acc, seq, sector);
	}
}

st_lib_status_t st_lib_upload_commit(st_lib_t *lib, st_lib_upload_t *up, const st_lib_io_t *io,
				     uint8_t *work, st_lib_song_t *song, uint32_t position)
{
	uint8_t playlist[ST_LIB_MAX_SONGS];
	uint32_t count = lib->song_count;
	uint32_t next_id = lib->next_song_id;
	const uint32_t selected = st_lib_selected_id(lib);
	uint32_t slot, i;
	st_lib_status_t st;
	int p;

	if (lib->mode != ST_LIB_MODE_LIBRARY) {
		return ST_LIB_ERR_NOT_LIBRARY;
	}
	if (!up->open) {
		return ST_LIB_ERR_NO_UPLOAD;
	}
	/* The device decides where a song is. The descriptor says what it is. */
	song->start_block = up->start;
	if (song->block_count != up->blocks ||
	    !st_lib_song_check(song, lib->pool_start, lib->pool_blocks)) {
		return ST_LIB_ERR_BAD_SONG;
	}
	if (up->acc.sectors != song->sector_count) {
		return ST_LIB_ERR_INCOMPLETE;
	}
	/* NOTHING BECOMES PLAYABLE UNVERIFIED. What was hashed is what was
	 * read back from the flash, sector by sector, in order. */
	if (!st_song_acc_matches(&up->acc, song->sector_count, song->frames,
				 song->stem_checksums)) {
		return ST_LIB_ERR_VERIFY_FAILED;
	}

	memcpy(playlist, lib->playlist, sizeof(playlist));
	if (up->replace_id != 0u) {
		const int pos = st_lib_pos_of_id(lib, up->replace_id);

		if (pos < 0) {
			return ST_LIB_ERR_NOT_FOUND;   /* deleted since BEGIN */
		}
		slot = lib->playlist[pos];
		song->song_id = up->replace_id;
	} else {
		if (count >= ST_LIB_MAX_SONGS) {
			return ST_LIB_ERR_FULL;
		}
		for (slot = 0; slot < ST_LIB_MAX_SONGS; slot++) {
			if (lib->ext[slot].blocks == 0u) {
				break;
			}
		}
		if (slot >= ST_LIB_MAX_SONGS || next_id == 0xFFFFFFFFu) {
			return ST_LIB_ERR_FULL;
		}
		if (position > count) {
			position = count;
		}
		for (i = count; i > position; i--) {
			playlist[i] = playlist[i - 1u];
		}
		playlist[position] = (uint8_t)slot;
		count++;
		song->song_id = next_id++;
	}
	song->added_generation = lib->generation + 1u;

	st = commit(lib, io, work, playlist, count, slot, song, next_id, false);
	if (st != ST_LIB_OK) {
		return st;
	}
	p = st_lib_pos_of_id(lib, selected);
	lib->sel_pos = (uint8_t)(p >= 0 ? p : 0);
	st_lib_upload_abort(up);
	return ST_LIB_OK;
}
