/*
 * st_lib_proto.c -- see st_lib_proto.h.
 */
#include "st_lib_proto.h"

#include <string.h>

#include "st_crc32.h"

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

uint32_t st_libp_request_crc(uint8_t op, const uint8_t *payload, uint32_t len)
{
	uint8_t head[ST_LIBP_REQ_HEAD];
	uint32_t c;

	head[0] = op;
	head[1] = (uint8_t)len;
	head[2] = (uint8_t)(len >> 8);
	c = st_crc32_update(0xFFFFFFFFu, head, sizeof(head));
	if (len > 0u) {
		c = st_crc32_update(c, payload, len);
	}
	return c ^ 0xFFFFFFFFu;
}

uint32_t st_libp_build_reply(uint8_t op, uint8_t status, const uint8_t *payload, uint32_t len,
			     uint8_t *out)
{
	out[0] = (uint8_t)ST_LIBP_REPLY;
	out[1] = op;
	out[2] = status;
	out[3] = (uint8_t)len;
	out[4] = (uint8_t)(len >> 8);
	if (len > 0u && payload != out + ST_LIBP_REPLY_HEAD) {
		memmove(out + ST_LIBP_REPLY_HEAD, payload, len);
	}
	/* op, status, len, payload -- everything after the tag byte */
	p32(out, ST_LIBP_REPLY_HEAD + len,
	    st_crc32_compute(out + 1u, ST_LIBP_REPLY_HEAD - 1u + len));
	return ST_LIBP_REPLY_HEAD + len + ST_LIBP_CRC_BYTES;
}

bool st_lib_meta_write_allowed(const st_lib_t *lib, uint32_t block, const uint8_t *data)
{
	uint32_t i;

	if (lib->mode == ST_LIB_MODE_UNAVAILABLE) {
		return false;
	}
	if (st_lib_is_catalog_block(block, 1u)) {
		return true;
	}
	if (block != lib->legacy_index_a && block != lib->legacy_index_b) {
		return false;
	}
	for (i = 0; i < ST_LIB_BLOCK_BYTES; i++) {
		if (data[i] != 0u) {
			return false;
		}
	}
	return true;
}

/* A catalog-changing request from a host whose view is out of date. */
static bool stale(const st_lib_t *lib, uint32_t expect_generation)
{
	return expect_generation != 0u && expect_generation != lib->generation;
}

static st_lib_status_t need_library(const st_lib_t *lib)
{
	switch (lib->mode) {
	case ST_LIB_MODE_LIBRARY:
		return ST_LIB_OK;
	case ST_LIB_MODE_LEGACY:
		return ST_LIB_ERR_NOT_LIBRARY;
	case ST_LIB_MODE_CORRUPT:
		return ST_LIB_ERR_CORRUPT;
	default:
		return ST_LIB_ERR_UNAVAILABLE;
	}
}

static st_lib_status_t op_info(const st_lib_proto_t *p, uint8_t *resp, uint32_t *resp_len)
{
	const st_lib_t *lib = p->lib;
	st_lib_space_t sp;
	uint32_t i;

	st_lib_space(lib, &sp);
	memset(resp, 0, ST_LIBP_INFO_BYTES);
	p16(resp, 0u, (uint16_t)ST_LIBP_VERSION);
	resp[2] = lib->mode;
	resp[3] = (uint8_t)ST_LIB_MAX_SONGS;
	p16(resp, 4u, lib->song_count);
	p16(resp, 6u, (lib->song_count > 0u) ? lib->sel_pos : (uint16_t)0xFFFFu);
	p32(resp, 8u, st_lib_selected_id(lib));
	p32(resp, 12u, lib->generation);
	p32(resp, 16u, lib->pool_start);
	p32(resp, 20u, sp.total_blocks);
	p32(resp, 24u, sp.used_blocks);
	p32(resp, 28u, sp.free_blocks);
	p32(resp, 32u, sp.largest_free_blocks);
	p32(resp, 36u, p->device_blocks);
	p16(resp, 40u, (uint16_t)ST_LIB_BLOCK_BYTES);
	p16(resp, 42u, (uint16_t)ST11_BLOCKS_PER_SECTOR);
	resp[44] = p->up->open ? 1u : 0u;
	resp[45] = lib->legacy_blank;
	p16(resp, 46u, (uint16_t)ST_LIBP_MAX_PAYLOAD);
	for (i = 0; i < 8u && p->build_tag != NULL && p->build_tag[i] != '\0'; i++) {
		resp[48u + i] = (uint8_t)p->build_tag[i];
	}
	p32(resp, 56u, lib->next_song_id);
	*resp_len = ST_LIBP_INFO_BYTES;
	return ST_LIB_OK;
}

/* The three operations that unpack a whole descriptor are kept out of line,
 * so that 300-byte structure exists only in the frame of the one that is
 * running rather than three times over in the dispatcher's. */
#define ST_LIBP_NOINLINE __attribute__((noinline))

static st_lib_status_t op_verify(st_lib_proto_t *p, const uint8_t *req, uint8_t *resp,
				 uint32_t *resp_len) ST_LIBP_NOINLINE;
static st_lib_status_t op_get(st_lib_proto_t *p, const uint8_t *req, uint8_t *resp,
			      uint32_t *resp_len) ST_LIBP_NOINLINE;
static st_lib_status_t op_commit(st_lib_proto_t *p, const uint8_t *req, uint8_t *resp,
				 uint32_t *resp_len) ST_LIBP_NOINLINE;

static st_lib_status_t op_get(st_lib_proto_t *p, const uint8_t *req, uint8_t *resp,
			      uint32_t *resp_len)
{
	st_lib_song_t s;
	st_lib_status_t st;
	const int pos = st_lib_pos_of_id(p->lib, g32(req, 0u));

	if (pos < 0) {
		return (p->lib->mode == ST_LIB_MODE_CORRUPT) ? ST_LIB_ERR_CORRUPT : ST_LIB_ERR_NOT_FOUND;
	}
	st = st_lib_get_song(p->lib, p->io, p->work, (uint32_t)pos, &s);
	if (st != ST_LIB_OK) {
		return st;
	}
	memset(resp, 0, 4u);
	p16(resp, 0u, (uint16_t)pos);
	st_lib_song_serialize(&s, resp + 4u);
	*resp_len = 4u + ST_LIB_SONG_BYTES;
	return ST_LIB_OK;
}

static st_lib_status_t op_commit(st_lib_proto_t *p, const uint8_t *req, uint8_t *resp,
				 uint32_t *resp_len)
{
	st_lib_song_t s;
	st_lib_status_t st;
	int pos;

	if (!st_lib_song_deserialize(req + 4u, &s)) {
		return ST_LIB_ERR_BAD_CRC;
	}
	st = st_lib_upload_commit(p->lib, p->up, p->io, p->work, &s, g16(req, 0u));
	if (st != ST_LIB_OK) {
		return st;
	}
	p->changed = true;
	memset(p->verify, 0, sizeof(*p->verify));
	pos = st_lib_pos_of_id(p->lib, s.song_id);
	memset(resp, 0, 12u);
	p32(resp, 0u, s.song_id);
	p32(resp, 4u, p->lib->generation);
	p16(resp, 8u, (uint16_t)(pos >= 0 ? pos : 0));
	*resp_len = 12u;
	return ST_LIB_OK;
}

static st_lib_status_t op_verify(st_lib_proto_t *p, const uint8_t *req, uint8_t *resp,
				 uint32_t *resp_len)
{
	st_lib_verify_t *v = p->verify;
	const uint32_t song_id = g32(req, 0u);
	uint32_t budget = g16(req, 4u);
	const bool restart = req[6] != 0u;

	if (budget == 0u || budget > ST_LIBP_VERIFY_MAX_SECTORS) {
		return ST_LIB_ERR_BAD_ARG;
	}
	if (restart || v->song_id != song_id || song_id == 0u) {
		st_lib_song_t s;
		const int pos = st_lib_pos_of_id(p->lib, song_id);
		st_lib_status_t st;

		memset(v, 0, sizeof(*v));
		if (pos < 0) {
			return ST_LIB_ERR_NOT_FOUND;
		}
		st = st_lib_get_song(p->lib, p->io, p->work, (uint32_t)pos, &s);
		if (st != ST_LIB_OK) {
			return st;
		}
		v->song_id = song_id;
		v->start = s.start_block;
		v->sectors = s.sector_count;
		v->frames = s.frames;
		memcpy(v->sums, s.stem_checksums, sizeof(v->sums));
		v->state = (uint8_t)ST_LIBP_VERIFY_RUNNING;
		st_song_acc_reset(&v->acc);
	}
	while (v->state == ST_LIBP_VERIFY_RUNNING && budget > 0u) {
		if (v->acc.sectors >= v->sectors) {
			v->state = st_song_acc_matches(&v->acc, v->sectors, v->frames, v->sums)
					   ? (uint8_t)ST_LIBP_VERIFY_PASSED
					   : (uint8_t)ST_LIBP_VERIFY_FAILED;
			break;
		}
		if (p->io->kick != NULL) {
			p->io->kick(p->io->ctx);
		}
		if (!p->io->read(p->io->ctx,
				 v->start + v->acc.sectors * ST11_BLOCKS_PER_SECTOR, p->work,
				 ST11_BLOCKS_PER_SECTOR)) {
			memset(v, 0, sizeof(*v));
			return ST_LIB_ERR_IO;
		}
		st_song_acc_sector(&v->acc, v->acc.sectors, p->work);
		if (!v->acc.valid) {
			v->state = (uint8_t)ST_LIBP_VERIFY_FAILED;
			break;
		}
		budget--;
	}
	if (v->state == ST_LIBP_VERIFY_RUNNING && v->acc.sectors >= v->sectors) {
		v->state = st_song_acc_matches(&v->acc, v->sectors, v->frames, v->sums)
				   ? (uint8_t)ST_LIBP_VERIFY_PASSED
				   : (uint8_t)ST_LIBP_VERIFY_FAILED;
	}
	memset(resp, 0, 12u);
	resp[0] = v->state;
	p32(resp, 4u, v->acc.sectors);
	p32(resp, 8u, v->sectors);
	*resp_len = 12u;
	return ST_LIB_OK;
}

st_lib_status_t st_lib_proto_handle(st_lib_proto_t *p, uint8_t op, const uint8_t *req,
				    uint32_t req_len, uint8_t *resp, uint32_t *resp_len)
{
	st_lib_t *lib = p->lib;
	st_lib_status_t st;

	*resp_len = 0u;
	if (lib->mode == ST_LIB_MODE_UNAVAILABLE) {
		return ST_LIB_ERR_UNAVAILABLE;
	}

	switch (op) {
	case ST_LIBP_OP_INFO:
		if (req_len != 0u) {
			return ST_LIB_ERR_BAD_LENGTH;
		}
		return op_info(p, resp, resp_len);

	case ST_LIBP_OP_LIST: {
		uint32_t i;

		if (req_len != 0u) {
			return ST_LIB_ERR_BAD_LENGTH;
		}
		if (lib->mode == ST_LIB_MODE_CORRUPT) {
			return ST_LIB_ERR_CORRUPT;
		}
		memset(resp, 0, 8u);
		p32(resp, 0u, lib->generation);
		p16(resp, 4u, lib->song_count);
		for (i = 0; i < lib->song_count; i++) {
			p32(resp, 8u + 4u * i, st_lib_id_at(lib, i));
		}
		*resp_len = 8u + 4u * lib->song_count;
		return ST_LIB_OK;
	}

	case ST_LIBP_OP_GET:
		if (req_len != 4u) {
			return ST_LIB_ERR_BAD_LENGTH;
		}
		return op_get(p, req, resp, resp_len);

	case ST_LIBP_OP_INIT:
		if (req_len != 4u) {
			return ST_LIB_ERR_BAD_LENGTH;
		}
		/* Whatever was being uploaded was being uploaded into a
		 * library that is about to stop existing. */
		st_lib_upload_abort(p->up);
		memset(p->verify, 0, sizeof(*p->verify));
		st = st_lib_init(lib, p->io, p->work, g32(req, 0u));
		if (st != ST_LIB_OK) {
			return st;
		}
		p->changed = true;
		p32(resp, 0u, lib->generation);
		p32(resp, 4u, st_lib_id_at(lib, 0u));
		*resp_len = 8u;
		return ST_LIB_OK;

	case ST_LIBP_OP_BEGIN:
		if (req_len != 12u) {
			return ST_LIB_ERR_BAD_LENGTH;
		}
		st = need_library(lib);
		if (st != ST_LIB_OK) {
			return st;
		}
		if (stale(lib, g32(req, 0u))) {
			return ST_LIB_ERR_STALE;
		}
		st = st_lib_upload_begin(lib, p->up, p->io, p->work, g32(req, 4u), g32(req, 8u));
		if (st != ST_LIB_OK) {
			if (st == ST_LIB_ERR_NO_SPACE) {
				/* Tell the host what WOULD fit. */
				st_lib_space_t sp;

				st_lib_space(lib, &sp);
				p32(resp, 0u, sp.free_blocks);
				p32(resp, 4u, sp.largest_free_blocks);
				*resp_len = 8u;
			}
			return st;
		}
		memset(p->stats, 0, sizeof(*p->stats));
		p32(resp, 0u, p->up->start);
		p32(resp, 4u, p->up->blocks);
		p32(resp, 8u, p->up->blocks / ST11_BLOCKS_PER_SECTOR);
		*resp_len = 12u;
		return ST_LIB_OK;

	case ST_LIBP_OP_COMMIT:
		if (req_len != 4u + ST_LIB_SONG_BYTES) {
			return ST_LIB_ERR_BAD_LENGTH;
		}
		st = need_library(lib);
		if (st != ST_LIB_OK) {
			return st;
		}
		return op_commit(p, req, resp, resp_len);

	case ST_LIBP_OP_ABORT:
		if (req_len != 0u) {
			return ST_LIB_ERR_BAD_LENGTH;
		}
		st_lib_upload_abort(p->up);
		return ST_LIB_OK;

	case ST_LIBP_OP_DELETE:
		if (req_len != 8u) {
			return ST_LIB_ERR_BAD_LENGTH;
		}
		st = need_library(lib);
		if (st != ST_LIB_OK) {
			return st;
		}
		if (stale(lib, g32(req, 0u))) {
			return ST_LIB_ERR_STALE;
		}
		/* A song that is being replaced cannot be deleted from under
		 * the upload that is replacing it. */
		if (p->up->open && p->up->replace_id == g32(req, 4u)) {
			return ST_LIB_ERR_BUSY;
		}
		st = st_lib_delete(lib, p->io, p->work, g32(req, 4u));
		if (st != ST_LIB_OK) {
			return st;
		}
		p->changed = true;
		memset(p->verify, 0, sizeof(*p->verify));
		p32(resp, 0u, lib->generation);
		*resp_len = 4u;
		return ST_LIB_OK;

	case ST_LIBP_OP_REORDER: {
		uint32_t n;

		if (req_len < 8u) {
			return ST_LIB_ERR_BAD_LENGTH;
		}
		n = g16(req, 4u);
		if (n > ST_LIB_MAX_SONGS || req_len != 8u + 4u * n) {
			return ST_LIB_ERR_BAD_LENGTH;
		}
		st = need_library(lib);
		if (st != ST_LIB_OK) {
			return st;
		}
		if (stale(lib, g32(req, 0u))) {
			return ST_LIB_ERR_STALE;
		}
		st = st_lib_reorder(lib, p->io, p->work, req + 8u, n);
		if (st != ST_LIB_OK) {
			return st;
		}
		p->changed = true;
		p32(resp, 0u, lib->generation);
		*resp_len = 4u;
		return ST_LIB_OK;
	}

	case ST_LIBP_OP_SELECT: {
		int pos;

		if (req_len != 4u) {
			return ST_LIB_ERR_BAD_LENGTH;
		}
		if (lib->mode == ST_LIB_MODE_CORRUPT) {
			return ST_LIB_ERR_CORRUPT;
		}
		pos = st_lib_pos_of_id(lib, g32(req, 0u));
		if (pos < 0) {
			return ST_LIB_ERR_NOT_FOUND;
		}
		st = st_lib_select(lib, p->io, p->work, (uint32_t)pos, true);
		if (st != ST_LIB_OK) {
			return st;
		}
		(void)p->io->flush(p->io->ctx);
		p->changed = true;
		memset(resp, 0, 4u);
		p16(resp, 0u, (uint16_t)pos);
		*resp_len = 4u;
		return ST_LIB_OK;
	}

	case ST_LIBP_OP_UPLOAD_STATUS:
		if (req_len != 0u) {
			return ST_LIB_ERR_BAD_LENGTH;
		}
		memset(resp, 0, 20u);
		resp[0] = p->up->open ? 1u : 0u;
		resp[1] = (p->up->open && p->up->acc.valid) ? 1u : 0u;
		p32(resp, 4u, p->up->start);
		p32(resp, 8u, p->up->blocks);
		p32(resp, 12u, p->up->open ? p->up->acc.sectors : 0u);
		p32(resp, 16u, p->up->replace_id);
		*resp_len = 20u;
		return ST_LIB_OK;

	case ST_LIBP_OP_VERIFY:
		if (req_len != 8u) {
			return ST_LIB_ERR_BAD_LENGTH;
		}
		if (lib->mode == ST_LIB_MODE_CORRUPT) {
			return ST_LIB_ERR_CORRUPT;
		}
		return op_verify(p, req, resp, resp_len);

	case ST_LIBP_OP_STATS: {
		const st_lib_xfer_stats_t *s = p->stats;
		uint64_t bps = 0u;

		if (req_len != 0u) {
			return ST_LIB_ERR_BAD_LENGTH;
		}
		if (s->elapsed_ms > 0u) {
			bps = ((uint64_t)s->sectors_ok * ST11_SECTOR_BYTES * 1000u) / s->elapsed_ms;
		}
		p32(resp, 0u, s->sectors_ok);
		p32(resp, 4u, s->retries);
		p32(resp, 8u, s->errors);
		p32(resp, 12u, s->elapsed_ms);
		p32(resp, 16u, s->rx_ms);
		p32(resp, 20u, s->write_ms);
		p32(resp, 24u, s->verify_ms);
		p32(resp, 28u, s->max_sector_ms);
		p32(resp, 32u, (uint32_t)ST11_SECTOR_BYTES);
		p32(resp, 36u, (bps > 0xFFFFFFFFu) ? 0xFFFFFFFFu : (uint32_t)bps);
		*resp_len = ST_LIBP_STATS_BYTES;
		return ST_LIB_OK;
	}

	default:
		return ST_LIB_ERR_UNKNOWN_OP;
	}
}
