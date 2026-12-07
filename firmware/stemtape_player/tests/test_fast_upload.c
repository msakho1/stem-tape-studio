/*
 * test_fast_upload.c -- THE FAST UPLOAD STREAM (st79), on the production code.
 *
 *   REAL PRODUCTION CODE
 *     st_fastup.c      the stream: framing, the receiver, the window, the
 *                      resend and close rules
 *     st_lib_proto.c   L STREAM and L XSTATS, and BEGIN / COMMIT around them
 *     st_lib.c, st_ab_session.c
 *                      the upload, its four stem hashes, the catalog commit
 *     st_crc32.c
 *
 *   TRANSCRIBED from main.c (pinned by the wiring check)
 *     dev_rx()         cdc_rx_isr()'s stream branch: ask where, read, tell
 *     dev_service()    xfer_fast_service(): take, bound, program, read back,
 *                      check, hash, release, wake, poll, acknowledge
 *
 *   MODELLED
 *     the companion    host_*(): the sender the Lovable prompt specifies --
 *                      window, resend, query, end, reopen
 *     the card         test_song_library.c's RAM disk, with faults added
 *     the wire         two byte queues; delivery in pieces of any size
 *     time             a millisecond counter
 *
 * A green run says: whatever the host sends and however the card fails, a
 * sector is counted only once it is on the disk intact and in order; the
 * song that COMMIT lists is the song that was sent; an interrupted stream
 * loses nothing that was counted; and a cut of power at any write leaves
 * the library as it was or as it would be.
 *
 * It says nothing about how fast any of this is. No number here is a
 * throughput: USB, the eMMC and the browser are not in this file.
 */
#define TSL_NO_MAIN
#include "test_song_library.c"

#include "st_fastup.h"

/* ---- the wire --------------------------------------------------------- */

#define H2D_MAX (3u << 20)
static uint8_t h2d[H2D_MAX];
static size_t  h2d_r, h2d_w;
static uint8_t d2h[1u << 16];
static size_t  d2h_r, d2h_w;

static void wire_reset(void)
{
	h2d_r = h2d_w = 0u;
	d2h_r = d2h_w = 0u;
}

static void h2d_put(const uint8_t *p, size_t n)
{
	if (h2d_w + n > H2D_MAX) {
		/* compact */
		memmove(h2d, h2d + h2d_r, h2d_w - h2d_r);
		h2d_w -= h2d_r;
		h2d_r = 0u;
	}
	if (h2d_w + n > H2D_MAX) {
		printf("  FATAL: the test's wire is full\n");
		exit(2);
	}
	memcpy(h2d + h2d_w, p, n);
	h2d_w += n;
}

/* THE DOCUMENT'S EXAMPLES COME FROM HERE. With g_trace set, every frame the
 * model companion puts on the wire and every ack the device answers is
 * printed; fx() prints named bytes. docs/stem-tape-library-protocol.md
 * section 14 and the Lovable prompt quote this output, so what a companion
 * is built against is what this firmware code produced. */
static bool g_trace;

static void fx(const char *name, const uint8_t *p, size_t n)
{
	size_t i;

	printf("  FIXTURE %-34s", name);
	for (i = 0; i < n; i++) {
		printf(" %02X", p[i]);
	}
	printf("\n");
}

/* ---- the device ------------------------------------------------------- */

#define GUARD 64u
static st_fu_t FU;
static uint8_t fu_mem[GUARD + ST_FU_BUF_BYTES + GUARD];
#define FU_BUF (fu_mem + GUARD)
static st_lib_fast_stats_t XS;
static uint32_t T;                 /* ms */
static bool     rx_awake = true;   /* the receive interrupt is enabled */
static uint32_t rx_parks;          /* times it was put to sleep for want of a slot */

/* the largest USB receive transfer main.c will arm (ST_CDC_RX_XFER_MAX) */
#define RX_CHUNK_MAX 1024u
/* programs repeated on the device before the host is asked (main.c) */
#define WRITE_TRIES 3u

/* ---- the card's faults ------------------------------------------------ */

static struct {
	int32_t  wfail_seq;   uint32_t wfail_n;    /* a program that fails           */
	int32_t  rfail_seq;   uint32_t rfail_n;    /* a read-back that fails         */
	int32_t  rot_seq;     uint32_t rot_n;      /* a program that lands wrong and
						    * reports success                 */
	uint32_t busy;                             /* service passes the card is busy */
} F;

static struct {
	uint32_t programs;        /* multi-block programs issued          */
	uint32_t burst_max;       /* most sectors in one                  */
	uint32_t bad_dest;        /* a program not at start + 16 * seq    */
	uint32_t bad_bounds;      /* a program outside the upload's extent */
	uint32_t bad_cross;       /* a burst that left the lent buffer    */
	uint32_t bad_order;       /* a program that skipped a sector      */
	uint32_t retries;         /* programs repeated on the device      */
	uint32_t acks, acks_progress, acks_done, acks_resend, acks_closed;
	uint32_t ack_back;        /* an ack whose next_seq went backwards
				   * without being a RESEND or CLOSED     */
	uint32_t last_ack_next;
	uint32_t ack_flood;       /* acks the test's wire had no room left for */
	uint8_t  last_status, last_reason;
} LG;

static void faults_clear(void)
{
	memset(&F, 0, sizeof(F));
	F.wfail_seq = F.rfail_seq = F.rot_seq = -1;
}

static bool in_run(int32_t s, uint32_t seq, uint32_t n)
{
	return s >= 0 && (uint32_t)s >= seq && (uint32_t)s < seq + n;
}

static bool x_write(uint32_t seq, uint32_t n, const uint8_t *data)
{
	const uint32_t dest = up.start + 16u * seq;

	LG.programs++;
	if (n > LG.burst_max) {
		LG.burst_max = n;
	}
	if (data < FU_BUF || data + (size_t)n * ST11_SECTOR_BYTES > FU_BUF + ST_FU_BUF_BYTES) {
		LG.bad_cross++;
	}
	if (dest < up.start || dest + 16u * n > up.start + up.blocks) {
		LG.bad_bounds++;
		return false;
	}
	if (in_run(F.wfail_seq, seq, n) && F.wfail_n != 0u) {
		const uint32_t before = (uint32_t)F.wfail_seq - seq;

		F.wfail_n--;
		/* the sectors before the failing one did land */
		(void)IO.write(NULL, dest, data, 16u * before);
		return false;
	}
	if (!IO.write(NULL, dest, data, 16u * n)) {
		return false;
	}
	if (in_run(F.rot_seq, seq, n) && F.rot_n != 0u) {
		F.rot_n--;
		disk[up.start + 16u * (uint32_t)F.rot_seq + 3u][101] ^= 0x04u;
	}
	return true;
}

static bool x_read(uint32_t seq, uint32_t n, uint8_t *data)
{
	if (in_run(F.rfail_seq, seq, n) && F.rfail_n != 0u) {
		F.rfail_n--;
		return false;
	}
	return IO.read(NULL, up.start + 16u * seq, data, 16u * n);
}

/* cdc_rx_isr()'s stream branch. `budget`: bytes the link delivers this
 * call; `piece`: the most it delivers at once. */
static void dev_rx(size_t budget, size_t piece)
{
	uint8_t junk[64];

	while (rx_awake && budget != 0u && st_fu_rx_wants_bytes(&FU)) {
		uint8_t *dst = NULL;
		size_t want = st_fu_rx_want(&FU, &dst);
		size_t n = h2d_w - h2d_r;

		if (want == 0u) {
			/* no slot: stop taking bytes; the service wakes us */
			rx_awake = false;
			rx_parks++;
			break;
		}
		if (n > want) {
			n = want;
		}
		if (n > piece) {
			n = piece;
		}
		if (n > budget) {
			n = budget;
		}
		if (dst == NULL && n > sizeof(junk)) {
			n = sizeof(junk);
		}
		if (n == 0u) {
			break;
		}
		memcpy(dst != NULL ? dst : junk, h2d + h2d_r, n);
		h2d_r += n;
		budget -= n;
		XS.rx_calls++;
		XS.rx_bytes += (uint32_t)n;
		st_fu_rx_got(&FU, dst != NULL ? dst : junk, n, T);
	}
}

static void dev_say(const st_fu_say_t *say)
{
	uint8_t a[ST_FU_ACK_BYTES];

	st_fu_build_ack(a, say->status, say->reason, st_fu_free_slots(&FU), FU.done);
	if (g_trace) {
		static const char *const nm[] = { "PROGRESS", "DONE", "RESEND", "CLOSED" };

		printf("  TRACE %5u ms  device  %-8s reason=%u free=%u next_seq=%u\n", (unsigned)T,
		       nm[say->status & 3u], (unsigned)say->reason, (unsigned)st_fu_free_slots(&FU),
		       (unsigned)FU.done);
	}
	LG.acks++;
	if (d2h_w + sizeof(a) > sizeof(d2h)) {
		if (d2h_r == d2h_w) {
			d2h_r = d2h_w = 0u;              /* everything was read: start again */
		} else {
			LG.ack_flood++;                  /* nobody is reading, and it keeps talking */
			return;
		}
	}
	memcpy(d2h + d2h_w, a, sizeof(a));
	d2h_w += sizeof(a);
	if (say->status == ST_FU_ACK_PROGRESS) {
		LG.acks_progress++;
	} else if (say->status == ST_FU_ACK_DONE) {
		LG.acks_done++;
	} else if (say->status == ST_FU_ACK_RESEND) {
		LG.acks_resend++;
	} else {
		LG.acks_closed++;
	}
	if (FU.done < LG.last_ack_next) {
		LG.ack_back++;
	}
	LG.last_ack_next = FU.done;
	LG.last_status = say->status;
	LG.last_reason = say->reason;
}

/* xfer_fast_service(), in its order. */
static void dev_service(void)
{
	st_fu_say_t say;
	uint32_t seq = 0u, n, ok = 0u, i, tries;
	uint8_t *data = NULL;
	uint8_t why = ST_FU_WHY_NONE;

	if (!st_fu_active(&FU)) {
		return;
	}
	if (F.busy != 0u) {
		F.busy--;
	} else {
		n = st_fu_take(&FU, &seq, &data);
		if (n != 0u) {
			if (seq != up.acc.sectors) {
				LG.bad_order++;
			}
			if (!up.open || seq != up.acc.sectors ||
			    !st_lib_upload_allows(&up, up.start + 16u * seq, 16u * n)) {
				LG.bad_bounds++;
				why = ST_FU_WHY_WRITE;
			} else {
				bool wrote = false;

				for (tries = 0; tries < WRITE_TRIES && !wrote; tries++) {
					wrote = x_write(seq, n, data);
					if (!wrote) {
						LG.retries++;
					}
				}
				if (!wrote) {
					why = ST_FU_WHY_WRITE;
				} else if (!x_read(seq, n, data)) {
					why = ST_FU_WHY_READBACK;
				} else {
					for (i = 0; i < n; i++) {
						const uint8_t *sec = data + (size_t)i * ST11_SECTOR_BYTES;

						if (st_crc32_compute(sec, ST11_SECTOR_BYTES) !=
						    st_fu_expect_crc(&FU, i)) {
							why = ST_FU_WHY_VERIFY;
							break;
						}
						st_lib_upload_sector(&up, seq + i, sec);
						ok++;
					}
				}
			}
			st_fu_release(&FU, ok, why, T);
			XS.sectors += ok;
			XS.bursts++;
			if (st_fu_rx_resume(&FU)) {
				rx_awake = true;
			}
		}
	}
	st_fu_poll(&FU, T, &say);
	if (say.send) {
		dev_say(&say);
	}
}

static void fast_rig(void)
{
	P.fu = &FU;
	P.fu_buf = FU_BUF;
	P.fstats = &XS;
	P.rx_chunk_max = RX_CHUNK_MAX;
	P.now_ms = T;
	P.stream_opened = false;
}

static void device_reset(void)
{
	memset(fu_mem, 0xEE, sizeof(fu_mem));
	st_fu_reset(&FU);
	memset(&XS, 0, sizeof(XS));
	memset(&LG, 0, sizeof(LG));
	faults_clear();
	wire_reset();
	rx_awake = true;
	rx_parks = 0u;
	fast_rig();
}

static bool guards_ok(void)
{
	uint32_t i;

	for (i = 0; i < GUARD; i++) {
		if (fu_mem[i] != 0xEEu || fu_mem[GUARD + ST_FU_BUF_BYTES + i] != 0xEEu) {
			return false;
		}
	}
	return true;
}

/* ---- the companion ---------------------------------------------------- */

typedef struct {
	const songdef_t *d;
	uint32_t total;
	uint32_t next;            /* the next sector to send                */
	uint32_t acked;           /* the device's next_seq, last heard      */
	uint32_t stop_at;         /* send no sector at or past this (a host that
				   * dies part-way)                          */
	bool     end_sent, done, closed;
	uint8_t  why;
	uint32_t heard_T;         /* when an ack last arrived               */
	uint32_t query_T;
	uint32_t close_T;         /* when it gave up and sent CLOSE (0: has not) */
	/* misbehaviour and bad luck */
	bool     flood;           /* ignores the window                     */
	bool     no_end;          /* never sends END                        */
	uint32_t lose_acks;       /* the next N acks never arrive           */
	int32_t  hurt_seq;        uint32_t hurt_n;   /* damaged in transit   */
	int32_t  lost_seq;        uint32_t lost_n;   /* a frame never sent   */
	int32_t  twice_seq;       uint32_t twice_n;  /* a frame sent twice   */
	uint32_t per_step;        /* frames it may send per millisecond     */
	/* what happened */
	uint32_t sent, resends, queries, in_flight_max, gave_up;
} host_t;

static void host_init(host_t *h, const songdef_t *d, uint32_t first)
{
	memset(h, 0, sizeof(*h));
	h->d = d;
	h->total = st_pl_groups_for_frames(d->frames);
	h->next = h->acked = first;
	h->stop_at = 0xFFFFFFFFu;
	h->hurt_seq = h->lost_seq = h->twice_seq = -1;
	h->per_step = 2u;
	h->heard_T = h->query_T = T;
}

static void host_frame(host_t *h, uint32_t seq)
{
	static uint8_t fr[ST_FU_FRAME_BYTES];

	build_sector(h->d, seq, fr + ST_FU_HDR_BYTES);
	st_fu_build_header(fr, ST_FU_TYPE_DATA, seq,
			   st_crc32_compute(fr + ST_FU_HDR_BYTES, ST11_SECTOR_BYTES));
	if (g_trace) {
		printf("  TRACE %5u ms  host    DATA     seq=%u crc=%08X%s\n", (unsigned)T, (unsigned)seq,
		       (unsigned)rd32(fr + ST_FU_OFF_CRC),
		       (h->hurt_seq == (int32_t)seq && h->hurt_n != 0u) ? "   (one payload bit flips on the way)"
								       : "");
	}
	if (h->hurt_seq == (int32_t)seq && h->hurt_n != 0u) {
		h->hurt_n--;
		fr[ST_FU_HDR_BYTES + 4000u] ^= 0x10u;        /* one bit, after the CRC */
	}
	h2d_put(fr, sizeof(fr));
	h->sent++;
}

static void host_step(host_t *h)
{
	uint32_t k;

	/* what the device said */
	while (d2h_w - d2h_r >= ST_FU_ACK_BYTES) {
		uint8_t st, why, fr;
		uint32_t nx;
		const bool good = st_fu_parse_ack(d2h + d2h_r, &st, &why, &fr, &nx);

		d2h_r += ST_FU_ACK_BYTES;
		if (h->lose_acks != 0u) {
			h->lose_acks--;
			continue;
		}
		CHECK(good, "the host received an ack that does not parse");
		h->heard_T = T;
		if (st == ST_FU_ACK_RESEND) {
			h->acked = nx;
			h->next = nx;
			h->end_sent = false;
			h->resends++;
		} else if (st == ST_FU_ACK_CLOSED) {
			h->acked = nx;
			h->closed = true;
			h->why = why;
		} else {
			if (nx > h->acked) {
				h->acked = nx;
			}
			if (st == ST_FU_ACK_DONE) {
				h->done = true;
			}
		}
	}
	if (h->done || h->closed) {
		return;
	}
	/* send, inside the window */
	for (k = 0; h->close_T == 0u && k < h->per_step && h->next < h->total && h->next < h->stop_at; k++) {
		if (!h->flood && h->next >= h->acked + ST_FU_SLOTS) {
			break;
		}
		if (h->lost_seq == (int32_t)h->next && h->lost_n != 0u) {
			h->lost_n--;
		} else {
			host_frame(h, h->next);
			if (h->twice_seq == (int32_t)h->next && h->twice_n != 0u) {
				h->twice_n--;
				host_frame(h, h->next);
			}
		}
		h->next++;
		if (h->next - h->acked > h->in_flight_max) {
			h->in_flight_max = h->next - h->acked;
		}
	}
	if (h->next >= h->total && !h->end_sent && !h->no_end && h->close_T == 0u &&
	    h->stop_at == 0xFFFFFFFFu) {
		uint8_t e[ST_FU_HDR_BYTES];

		st_fu_build_header(e, ST_FU_TYPE_END, h->total, 0u);
		h2d_put(e, sizeof(e));
		h->end_sent = true;
		if (g_trace) {
			printf("  TRACE %5u ms  host    END      seq=%u\n", (unsigned)T, (unsigned)h->total);
		}
	}
	if (h->stop_at != 0xFFFFFFFFu) {
		return;                                  /* a host that died says nothing more */
	}
	if (h->end_sent) {
		/* AFTER END THE HOST SENDS NO FRAME -- the device may already be
		 * reading commands. It waits; and if nothing comes, it asks the
		 * way it would ask about any upload: UPLOAD_STATUS. */
		if ((uint32_t)(T - h->heard_T) >= 3000u && !st_fu_active(&FU)) {
			if (up.open && up.acc.sectors == h->total) {
				h->done = true;
			} else {
				h->closed = true;
				h->why = 0xFEu;          /* learned from UPLOAD_STATUS */
			}
			h->acked = up.acc.sectors;
		}
		return;
	}
	if (h->close_T != 0u) {
		/* it gave up: after a second without CLOSED it stops waiting */
		if ((uint32_t)(T - h->close_T) >= 1000u) {
			h->closed = true;
			h->why = 0xFFu;
		}
		return;
	}
	/* nothing heard for a second: ask. For four: give up, and say so. */
	if ((uint32_t)(T - h->heard_T) >= 4000u) {
		uint8_t c[ST_FU_HDR_BYTES];

		st_fu_build_header(c, ST_FU_TYPE_CLOSE, 1u, 0u);
		h2d_put(c, sizeof(c));
		h->close_T = T;
		h->gave_up++;
	} else if ((uint32_t)(T - h->heard_T) >= 1000u && (uint32_t)(T - h->query_T) >= 1000u) {
		uint8_t q[ST_FU_HDR_BYTES];

		st_fu_build_header(q, ST_FU_TYPE_QUERY, 0u, 0u);
		h2d_put(q, sizeof(q));
		h->query_T = T;
		h->queries++;
	}
}

/* ---- the world -------------------------------------------------------- */

static uint32_t g_inv_bad;
static uint32_t g_rs = 0xC0FFEE01u;
static uint32_t rnd32(void)
{
	g_rs = g_rs * 1664525u + 1013904223u;
	return g_rs >> 8;
}

static void invariants(void)
{
	if (!st_fu_active(&FU)) {
		return;
	}
	if (!(FU.done <= FU.rx_next && FU.rx_next - FU.done <= ST_FU_SLOTS)) {
		g_inv_bad++;
	}
	if (up.open && up.acc.sectors != FU.done) {
		g_inv_bad++;      /* counted and hashed are one number */
	}
	if (FU.taken != 0u || !guards_ok()) {
		g_inv_bad++;
	}
}

/* pieces: 0 = any size up to RX_CHUNK_MAX, else exactly that many bytes */
static void run(host_t *h, uint32_t max_ms, size_t pieces)
{
	uint32_t t0 = T;

	while (!h->done && !h->closed && (uint32_t)(T - t0) < max_ms) {
		T++;
		host_step(h);
		dev_rx(1216u, pieces != 0u ? pieces : (size_t)(1u + rnd32() % RX_CHUNK_MAX));
		dev_service();
		invariants();
	}
	/* let the last acks arrive */
	host_step(h);
}

/* The upload's sectors [0, n) on the disk are the song's. */
static uint32_t disk_matches(const songdef_t *d, uint32_t n)
{
	static uint8_t want[ST11_SECTOR_BYTES];
	uint32_t s, bad = 0u;

	for (s = 0; s < n; s++) {
		build_sector(d, s, want);
		if (memcmp(disk[up.start + 16u * s], want, ST11_SECTOR_BYTES) != 0) {
			bad++;
		}
	}
	return bad;
}

static st_lib_status_t l_begin(const songdef_t *d, uint32_t replace_id)
{
	uint8_t req[12], resp[ST_LIBP_MAX_PAYLOAD];
	uint32_t rlen;
	st_lib_song_t s;

	describe(d, &s, "x");
	fast_rig();
	wr32(req, 0u);
	wr32(req + 4u, s.block_count);
	wr32(req + 8u, replace_id);
	return call(ST_LIBP_OP_BEGIN, req, 12u, resp, &rlen);
}

/* L STREAM. Returns the status; *next is the device's next_seq either way. */
static st_lib_status_t l_stream(uint32_t first, uint32_t chunk, uint32_t *next)
{
	uint8_t req[8], resp[ST_LIBP_MAX_PAYLOAD];
	uint32_t rlen = 0u;
	st_lib_status_t st;

	fast_rig();
	wr32(req, first);
	req[4] = (uint8_t)chunk;
	req[5] = (uint8_t)(chunk >> 8);
	req[6] = req[7] = 0u;
	st = call(ST_LIBP_OP_STREAM, req, 8u, resp, &rlen);
	if (next != NULL && (st == ST_LIB_OK || st == ST_LIB_ERR_BAD_SEQ)) {
		*next = rd32(resp);
	}
	if (st == ST_LIB_OK) {
		rx_awake = true;
	}
	return st;
}

static st_lib_status_t l_commit(const songdef_t *d, const char *title, uint32_t position,
				uint32_t *id)
{
	uint8_t req[4u + ST_LIB_SONG_BYTES], resp[ST_LIBP_MAX_PAYLOAD];
	uint32_t rlen;
	st_lib_song_t s;
	st_lib_status_t st;

	describe(d, &s, title);
	memset(req, 0, 4u);
	req[0] = (uint8_t)position;
	req[1] = (uint8_t)(position >> 8);
	st_lib_song_serialize(&s, req + 4u);
	st = call(ST_LIBP_OP_COMMIT, req, sizeof(req), resp, &rlen);
	if (st == ST_LIB_OK && id != NULL) {
		*id = rd32(resp);
	}
	return st;
}

/* BEGIN, STREAM, the whole song, COMMIT -- the companion's happy path. */
static st_lib_status_t stream_upload(const songdef_t *d, const char *title, uint32_t *id)
{
	host_t h;
	st_lib_status_t st;
	uint32_t next = 0u;

	device_reset();
	st = l_begin(d, 0u);
	if (st != ST_LIB_OK) {
		return st;
	}
	st = l_stream(0u, 0u, &next);
	if (st != ST_LIB_OK) {
		return st;
	}
	host_init(&h, d, next);
	run(&h, 60000u, 0u);
	if (!h.done) {
		return ST_LIB_ERR_IO;
	}
	return l_commit(d, title, 0xFFFFu, id);
}

static void fresh_library(void)
{
	blank_device();
	CHECK(st_lib_init(&lib, &IO, work, 0u) == ST_LIB_OK, "init");
	T = 1000u;
	device_reset();
}

/* ---- cases ------------------------------------------------------------ */

static void test_frames_and_acks_are_what_the_document_says(void)
{
	uint8_t h[ST_FU_HDR_BYTES], a[ST_FU_ACK_BYTES];
	uint8_t st, why, fr;
	uint32_t nx;
	/* THE WIRE, PINNED. These bytes are in docs/stem-tape-fast-upload-st79.md
	 * and in the Lovable prompt; if they change here, the companion that
	 * was built from the document stops working. */
	static const uint8_t data7[ST_FU_HDR_BYTES] = {
		0xA6, 0x59, 0x01, 0x00, 0x07, 0x00, 0x00, 0x00,
		0x78, 0x56, 0x34, 0x12, 0xDF, 0x0E, 0xC3, 0x84 };
	static const uint8_t ack42[8] = { 0xA7, 0x00, 0x00, 0x05, 0x2A, 0x00, 0x00, 0x00 };

	st_fu_build_header(h, ST_FU_TYPE_DATA, 7u, 0x12345678u);
	CHECK(memcmp(h, data7, 12u) == 0, "a DATA header's first twelve bytes are the layout");
	CHECK(rd32(h + ST_FU_OFF_HCRC) == st_crc32_compute(h, 12u),
	      "its last four are the CRC-32 of the first twelve");
	CHECK(memcmp(h, data7, sizeof(data7)) == 0, "all sixteen bytes are the document's");
	CHECK(ST_FU_FRAME_BYTES == 8208u && ST_FU_HDR_BYTES == 16u && ST_FU_ACK_BYTES == 12u,
	      "a frame is 16 + 8192 bytes and an ack is 12");
	CHECK(ST_FU_SLOTS == 6u && ST_FU_BURST_MAX == 3u && ST_FU_SLOTS % ST_FU_BURST_MAX == 0u,
	      "the window is six sectors, two bursts of three");

	st_fu_build_ack(a, ST_FU_ACK_PROGRESS, ST_FU_WHY_NONE, 5u, 42u);
	CHECK(memcmp(a, ack42, 8u) == 0, "an ack's first eight bytes are the layout");
	CHECK(st_fu_parse_ack(a, &st, &why, &fr, &nx) && st == ST_FU_ACK_PROGRESS && why == 0u &&
	      fr == 5u && nx == 42u, "and it parses back");
	a[5] ^= 1u;
	CHECK(!st_fu_parse_ack(a, &st, &why, &fr, &nx), "a damaged ack does not parse");
	a[5] ^= 1u;
	a[0] = 0x6Cu;
	CHECK(!st_fu_parse_ack(a, &st, &why, &fr, &nx), "an 'l' reply is not an ack");

	/* neither tag is a byte the command layer acts on, or printable */
	CHECK(ST_FU_MAGIC0 >= 0x80u && ST_FU_ACK_TAG >= 0x80u, "the tags are not ASCII");
	printf("  DATA seq 7 crc 12345678: ");
	for (nx = 0; nx < ST_FU_HDR_BYTES; nx++) {
		printf("%02X ", h[nx]);
	}
	printf("\n");
}

static void test_a_song_goes_through_and_is_the_song(void)
{
	static const size_t pieces[] = { 0u, 1u, 64u, 1024u, 7u };
	unsigned k;

	for (k = 0; k < sizeof pieces / sizeof pieces[0]; k++) {
		host_t h;
		uint32_t id = 0u, next = 99u;
		const uint32_t total = st_pl_groups_for_frames(SBIG.frames);

		fresh_library();
		CHECK(l_begin(&SBIG, 0u) == ST_LIB_OK, "BEGIN");
		CHECK(l_stream(0u, 0u, &next) == ST_LIB_OK && next == 0u && P.stream_opened &&
		      P.rx_chunk == RX_CHUNK_MAX, "STREAM opens at sector 0 with the largest chunk");
		host_init(&h, &SBIG, 0u);
		run(&h, 60000u, pieces[k]);
		CHECK(h.done && !h.closed, "pieces of %u: the host heard DONE", (unsigned)pieces[k]);
		CHECK(!st_fu_active(&FU), "the stream is over");
		CHECK(up.open && up.acc.valid && up.acc.sectors == total,
		      "every sector is counted: %u of %u", (unsigned)up.acc.sectors, (unsigned)total);
		CHECK(disk_matches(&SBIG, total) == 0u, "and the disk holds the song");
		CHECK(h.sent == total && h.resends == 0u && LG.acks_resend == 0u && XS.dropped == 0u,
		      "nothing was sent twice (%u frames)", (unsigned)h.sent);
		CHECK(h.in_flight_max <= ST_FU_SLOTS && rx_parks == 0u,
		      "the window was kept (%u outstanding at most) and the receiver never parked",
		      (unsigned)h.in_flight_max);
		CHECK(LG.bad_dest == 0u && LG.bad_bounds == 0u && LG.bad_cross == 0u && LG.bad_order == 0u,
		      "every program was in order, in the extent, inside the buffer");
		CHECK(LG.burst_max <= ST_FU_BURST_MAX && LG.programs <= total,
		      "bursts of at most %u (%u programs for %u sectors)", ST_FU_BURST_MAX,
		      (unsigned)LG.programs, (unsigned)total);
		CHECK(LG.ack_back == 0u && LG.acks_done == 1u, "acks only ever moved forward; one DONE");
		CHECK(g_inv_bad == 0u && guards_ok(), "the invariants held on every millisecond");
		CHECK(h2d_r == h2d_w, "every byte the host sent was consumed");
		CHECK(l_commit(&SBIG, "Stream", 0xFFFFu, &id) == ST_LIB_OK && id != 0u, "COMMIT");
		CHECK(song_audio_ok(id), "the committed song verifies from the disk");
		mount();
		CHECK(lib.song_count == 1u && song_audio_ok(id), "and after a power cycle");
	}
	printf("  60 sectors: %u programs, largest burst %u, %u acks\n", (unsigned)LG.programs,
	       (unsigned)LG.burst_max, (unsigned)LG.acks);
}

static void test_stream_needs_an_upload_and_the_right_sector(void)
{
	uint32_t next = 77u;
	uint8_t req[8], resp[ST_LIBP_MAX_PAYLOAD];
	uint32_t rlen;

	fresh_library();
	CHECK(l_stream(0u, 0u, &next) == ST_LIB_ERR_NO_UPLOAD, "STREAM with no BEGIN: NO_UPLOAD");
	CHECK(!st_fu_active(&FU), "and no stream");
	CHECK(l_begin(&SA, 0u) == ST_LIB_OK, "BEGIN");
	CHECK(l_stream(3u, 0u, &next) == ST_LIB_ERR_BAD_SEQ && next == 0u,
	      "STREAM at sector 3 of a fresh upload: BAD_SEQ, and the device says 0");
	CHECK(!st_fu_active(&FU) && !P.stream_opened, "and no stream");
	{
		st_fu_t f;

		st_fu_reset(&f);
		CHECK(!st_fu_open(&f, FU_BUF, 7u, 6u, 0u) && !st_fu_active(&f),
		      "the stream itself will not open at sector 7 of 6, whoever asks");
		CHECK(st_fu_open(&f, FU_BUF, 6u, 6u, 0u) && st_fu_active(&f),
		      "at 6 of 6 it opens: there is only END left to say");
		CHECK(!st_fu_open(&f, NULL, 0u, 6u, 0u) && !st_fu_open(&f, FU_BUF, 0u, 0u, 0u),
		      "nor without a buffer, nor on an extent of nothing");
	}
	wr32(req, 0u);
	req[4] = req[5] = 0u;
	req[6] = 1u;
	req[7] = 0u;
	CHECK(call(ST_LIBP_OP_STREAM, req, 8u, resp, &rlen) == ST_LIB_ERR_BAD_ARG, "unknown flags: BAD_ARG");
	CHECK(call(ST_LIBP_OP_STREAM, req, 7u, resp, &rlen) == ST_LIB_ERR_BAD_LENGTH, "a short request: BAD_LENGTH");

	/* the chunk the link will use */
	CHECK(l_stream(0u, 64u, &next) == ST_LIB_OK && P.rx_chunk == 64u, "chunk 64 is honoured");
	st_fu_close(&FU);
	CHECK(l_stream(0u, 500u, &next) == ST_LIB_OK && P.rx_chunk == 448u, "500 becomes 448: whole packets");
	st_fu_close(&FU);
	CHECK(l_stream(0u, 9999u, &next) == ST_LIB_OK && P.rx_chunk == RX_CHUNK_MAX, "more than the link can do becomes what it can");
	st_fu_close(&FU);
	CHECK(l_stream(0u, 10u, &next) == ST_LIB_OK && P.rx_chunk == 64u, "less than a packet becomes one packet");
	st_fu_close(&FU);

	/* after some 'U' sectors, the stream starts where they stopped */
	CHECK(put_sector(&SA, 0u, up.start, false) && put_sector(&SA, 1u, up.start + 16u, false),
	      "two sectors by 'U'");
	CHECK(l_stream(0u, 0u, &next) == ST_LIB_ERR_BAD_SEQ && next == 2u, "STREAM at 0: BAD_SEQ, next is 2");
	CHECK(l_stream(2u, 0u, &next) == ST_LIB_OK && next == 2u, "STREAM at 2 opens");
	{
		host_t h;

		host_init(&h, &SA, 2u);
		run(&h, 20000u, 0u);
		CHECK(h.done && up.acc.sectors == 6u && disk_matches(&SA, 6u) == 0u,
		      "and finishes the song 'U' began");
		CHECK(l_commit(&SA, "Mixed", 0xFFFFu, NULL) == ST_LIB_OK, "COMMIT");
	}

	/* an upload that can no longer finish says so instead of streaming */
	CHECK(l_begin(&SC, 0u) == ST_LIB_OK, "BEGIN");
	CHECK(put_sector(&SC, 3u, up.start + 48u, false) && !up.acc.valid, "a sector out of order by 'U'");
	{
		uint8_t rq[8], rs[ST_LIBP_MAX_PAYLOAD];
		uint32_t rl = 0u;

		fast_rig();
		memset(rq, 0, sizeof(rq));
		CHECK(call(ST_LIBP_OP_STREAM, rq, 8u, rs, &rl) == ST_LIB_ERR_BAD_SEQ && rl == 8u && rs[4] == 0u,
		      "STREAM on it: BAD_SEQ, and byte 4 says the upload's hash is no longer valid");
		CHECK(!st_fu_active(&FU), "and no stream");
	}

	/* a build without the stream says so */
	P.fu = NULL;
	CHECK(call(ST_LIBP_OP_STREAM, req, 8u, resp, &rlen) == ST_LIB_ERR_UNKNOWN_OP, "no stream in this build: UNKNOWN_OP");
	P.fstats = NULL;
	CHECK(call(ST_LIBP_OP_XSTATS, req, 0u, resp, &rlen) == ST_LIB_ERR_UNKNOWN_OP, "and no XSTATS");
	CHECK(call(ST_LIBP_OP_INFO, req, 0u, resp, &rlen) == ST_LIB_OK && resp[60] == 0u && resp[61] == 0u &&
	      resp[62] == 0u && resp[63] == 0u, "INFO's last four bytes are zero, as st78 sent them");
	fast_rig();
	CHECK(call(ST_LIBP_OP_INFO, req, 0u, resp, &rlen) == ST_LIB_OK && resp[60] == ST_FU_PROTO_VERSION &&
	      resp[61] == ST_FU_SLOTS && (uint32_t)(resp[62] | (resp[63] << 8)) == RX_CHUNK_MAX,
	      "with it: version 1, window 6, chunk %u", RX_CHUNK_MAX);
}

static void test_a_host_that_ignores_the_window_loses_nothing(void)
{
	host_t h;
	const uint32_t total = st_pl_groups_for_frames(SBIG.frames);

	fresh_library();
	CHECK(l_begin(&SBIG, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM");
	host_init(&h, &SBIG, 0u);
	h.flood = true;
	h.per_step = 60u;                 /* the whole song at once */
	F.busy = 40u;                     /* and a card that is busy */
	run(&h, 60000u, 0u);
	CHECK(h.done, "the host heard DONE");
	CHECK(rx_parks > 0u && FU.n_waits > 0u,
	      "the receiver parked for want of a slot (%u times)", (unsigned)rx_parks);
	CHECK(up.acc.sectors == total && disk_matches(&SBIG, total) == 0u,
	      "and every sector arrived, once, in order");
	CHECK(h.sent == total && XS.dropped == 0u && FU.n_dropped == 0u && LG.acks_resend == 0u,
	      "nothing was dropped or asked for again");
	CHECK(g_inv_bad == 0u && LG.bad_cross == 0u, "no slot was ever written while the card had it");
	CHECK(LG.burst_max == ST_FU_BURST_MAX && LG.programs < total,
	      "and a card that is behind is caught up in bursts of %u (%u programs for %u sectors)",
	      ST_FU_BURST_MAX, (unsigned)LG.programs, (unsigned)total);
}

static void test_damage_in_transit_never_reaches_the_card(void)
{
	host_t h;
	const uint32_t total = st_pl_groups_for_frames(SC.frames);
	uint32_t before;

	fresh_library();
	CHECK(l_begin(&SC, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM");
	host_init(&h, &SC, 0u);
	h.hurt_seq = 4;
	h.hurt_n = 2u;                    /* damaged twice running */
	before = d_song_block_writes;
	run(&h, 20000u, 0u);
	CHECK(h.done && h.resends >= 2u, "the host was asked again (%u times) and finished",
	      (unsigned)h.resends);
	CHECK(LG.acks_resend >= 2u, "RESEND was said");
	CHECK(up.acc.sectors == total && disk_matches(&SC, total) == 0u, "the song on the disk is the song");
	CHECK(FU.n_dropped > 0u, "the sectors sent behind the damaged one were dropped (%u)",
	      (unsigned)FU.n_dropped);
	/* each sector was programmed exactly once: the damaged copies never were */
	CHECK(d_song_block_writes - before == total * 16u,
	      "%u blocks programmed for %u sectors: no damaged copy reached the card",
	      (unsigned)(d_song_block_writes - before), (unsigned)total);
	CHECK(l_commit(&SC, "Hurt", 0xFFFFu, NULL) == ST_LIB_OK, "COMMIT");

	/* THE LAST SECTOR, with END right behind it: the host said END before
	 * it could have heard RESEND. That END is not the end and not an
	 * error -- the sector is owed, and the host is allowed to send it. */
	fresh_library();
	CHECK(l_begin(&SC, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM");
	host_init(&h, &SC, 0u);
	h.hurt_seq = (int32_t)(total - 1u);
	h.hurt_n = 1u;
	run(&h, 20000u, 0u);
	CHECK(h.done && !h.closed && h.resends >= 1u,
	      "the last sector damaged, END already sent: asked again (%u), then DONE -- not closed (%u)",
	      (unsigned)h.resends, (unsigned)h.why);
	CHECK(up.acc.sectors == total && disk_matches(&SC, total) == 0u, "and the song on the disk is the song");
}

static void test_the_card_failing_is_asked_again_then_given_up_on(void)
{
	static const struct { const char *what; int kind; uint8_t why; } k[] = {
		{ "a program that fails", 0, ST_FU_WHY_WRITE },
		{ "a read-back that fails", 1, ST_FU_WHY_READBACK },
		{ "a program that lands wrong", 2, ST_FU_WHY_VERIFY },
	};
	unsigned i;

	for (i = 0; i < 3u; i++) {
		host_t h;
		const uint32_t total = st_pl_groups_for_frames(SC.frames);

		/* once: recovered */
		fresh_library();
		CHECK(l_begin(&SC, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM");
		host_init(&h, &SC, 0u);
		if (k[i].kind == 0) {
			F.wfail_seq = 5; F.wfail_n = WRITE_TRIES;   /* past the device's own retries */
		} else if (k[i].kind == 1) {
			F.rfail_seq = 5; F.rfail_n = 1u;
		} else {
			F.rot_seq = 5; F.rot_n = 1u;
		}
		run(&h, 30000u, 0u);
		CHECK(h.done && h.resends == 1u && LG.last_status == ST_FU_ACK_DONE,
		      "%s: asked again once, then DONE", k[i].what);
		CHECK(up.acc.sectors == total && disk_matches(&SC, total) == 0u,
		      "%s: the disk holds the song", k[i].what);
		CHECK(LG.bad_order == 0u && g_inv_bad == 0u, "%s: still in order", k[i].what);

		/* every time: the stream closes, and what was counted stands */
		fresh_library();
		CHECK(l_begin(&SC, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM");
		host_init(&h, &SC, 0u);
		if (k[i].kind == 0) {
			F.wfail_seq = 5; F.wfail_n = 1000u;
		} else if (k[i].kind == 1) {
			F.rfail_seq = 5; F.rfail_n = 1000u;
		} else {
			F.rot_seq = 5; F.rot_n = 1000u;
		}
		run(&h, 60000u, 0u);
		CHECK(h.closed && h.why == ST_FU_WHY_STORAGE_GAVE_UP,
		      "%s every time: CLOSED, STORAGE_GAVE_UP (%u)", k[i].what, (unsigned)h.why);
		CHECK(h.resends == ST_FU_STORAGE_TRIES - 1u, "%s: after %u requests to send again",
		      k[i].what, (unsigned)h.resends);
		CHECK(h.acked == 5u && up.open && up.acc.valid && up.acc.sectors == 5u,
		      "%s: sectors 0..4 stand and nothing past them is counted", k[i].what);
		CHECK(disk_matches(&SC, 5u) == 0u, "%s: and they are intact", k[i].what);
		CHECK(l_commit(&SC, "No", 0xFFFFu, NULL) == ST_LIB_ERR_INCOMPLETE,
		      "%s: COMMIT refuses the unfinished song", k[i].what);
	}

	/* a failure the device's own retry absorbs is not the host's business */
	{
		host_t h;

		fresh_library();
		CHECK(l_begin(&SC, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM");
		host_init(&h, &SC, 0u);
		F.wfail_seq = 3; F.wfail_n = WRITE_TRIES - 1u;
		run(&h, 30000u, 0u);
		CHECK(h.done && h.resends == 0u && LG.retries == WRITE_TRIES - 1u,
		      "two failed programs then a good one: no RESEND, %u retries", (unsigned)LG.retries);
		CHECK(disk_matches(&SC, 9u) == 0u, "the song is on the disk");
	}
}

static void test_lost_acks_duplicates_and_lost_frames(void)
{
	host_t h;
	const uint32_t total = st_pl_groups_for_frames(SBIG.frames);
	uint32_t before;

	/* acks lost: the host asks, the device answers, nothing is resent */
	fresh_library();
	CHECK(l_begin(&SBIG, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM");
	host_init(&h, &SBIG, 0u);
	h.lose_acks = 6u;
	run(&h, 60000u, 0u);
	CHECK(h.done && h.queries > 0u, "six acks lost: the host asked (%u QUERY) and finished",
	      (unsigned)h.queries);
	CHECK(up.acc.sectors == total && disk_matches(&SBIG, total) == 0u && h.sent == total,
	      "no sector was sent twice for it");

	/* THE RESEND ITSELF IS LOST: it is said again, and the host never has
	 * to give up */
	fresh_library();
	CHECK(l_begin(&SBIG, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM");
	host_init(&h, &SBIG, 0u);
	h.stop_at = 10u;
	run(&h, 300u, 0u);
	CHECK(up.acc.sectors == 10u && LG.acks_resend == 0u, "ten sectors in, nothing asked again");
	h.stop_at = 0xFFFFFFFFu;
	h.hurt_seq = 10;
	h.hurt_n = 1u;
	{
		uint32_t i;

		/* let the damaged sector arrive and the device say RESEND -- and lose it */
		for (i = 0; i < 400u && LG.acks_resend == 0u; i++) {
			T++;
			host_step(&h);
			dev_rx(1216u, 512u);
			dev_service();
		}
		CHECK(LG.acks_resend == 1u, "RESEND was said");
		d2h_r = d2h_w;                /* ...and never arrived */
	}
	h.heard_T = T;
	run(&h, 60000u, 0u);
	CHECK(h.done && h.gave_up == 0u && LG.acks_resend >= 2u,
	      "a lost RESEND: said again (%u times in all), and the host finished without giving up",
	      (unsigned)LG.acks_resend);
	CHECK(up.acc.sectors == total && disk_matches(&SBIG, total) == 0u, "the song is whole");

	/* a sector sent twice: dropped by its number, hashed once */
	fresh_library();
	CHECK(l_begin(&SBIG, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM");
	host_init(&h, &SBIG, 0u);
	h.twice_seq = 9;
	h.twice_n = 1u;
	before = d_song_block_writes;
	run(&h, 60000u, 0u);
	CHECK(h.done && FU.n_dropped == 1u, "a duplicate sector: dropped (%u)", (unsigned)FU.n_dropped);
	CHECK(d_song_block_writes - before == total * 16u && up.acc.valid && up.acc.sectors == total,
	      "programmed once, hashed once");
	CHECK(l_commit(&SBIG, "Dup", 0xFFFFu, NULL) == ST_LIB_OK, "and the song commits");

	/* a sector that never arrived: the device notices the jump */
	fresh_library();
	CHECK(l_begin(&SBIG, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM");
	host_init(&h, &SBIG, 0u);
	h.lost_seq = 20;
	h.lost_n = 1u;
	run(&h, 60000u, 0u);
	CHECK(h.done && h.resends >= 1u && LG.acks_resend >= 1u,
	      "a missing sector: RESEND, reason %u", (unsigned)ST_FU_WHY_SEQUENCE);
	CHECK(up.acc.sectors == total && disk_matches(&SBIG, total) == 0u, "the song is whole");
}

static void test_a_bad_header_closes_the_stream_and_keeps_the_upload(void)
{
	host_t h;
	uint8_t junk[40];
	uint32_t next = 0u, i;
	const uint32_t total = st_pl_groups_for_frames(SBIG.frames);

	fresh_library();
	CHECK(l_begin(&SBIG, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM");
	host_init(&h, &SBIG, 0u);
	h.stop_at = 12u;
	run(&h, 400u, 0u);
	CHECK(up.acc.sectors == 12u, "twelve sectors in");
	/* something that is not a header, and then more of the song behind it */
	for (i = 0; i < sizeof(junk); i++) {
		junk[i] = (uint8_t)('L' + i);
	}
	h2d_put(junk, sizeof(junk));
	h.stop_at = 0xFFFFFFFFu;
	h.heard_T = T;
	run(&h, 5000u, 0u);
	CHECK(h.closed && h.why == ST_FU_WHY_FRAMING, "CLOSED, FRAMING (%u)", (unsigned)h.why);
	CHECK(h.acked == 12u && up.open && up.acc.valid && up.acc.sectors == 12u,
	      "the twelve stand; the upload is still open");
	/* the host stops and waits; whatever it had already sent is swallowed */
	CHECK(st_fu_active(&FU) && st_fu_rx_wants_bytes(&FU), "the stream still owns the bytes");
	for (i = 0; i < 400u; i++) {
		T++;
		dev_rx(1216u, 300u);
		dev_service();
	}
	CHECK(!st_fu_active(&FU), "after a quiet %u ms the link is commands again", ST_FU_DRAIN_QUIET_MS);
	CHECK(h2d_r == h2d_w, "and none of the stream's bytes were left to be read as commands");
	CHECK(LG.acks_closed == 1u, "CLOSED was said once");
	CHECK(disk_matches(&SBIG, 12u) == 0u, "the twelve are intact");

	/* UPLOAD_STATUS says where; a new stream goes on from there */
	{
		uint8_t req[4], resp[ST_LIBP_MAX_PAYLOAD];
		uint32_t rlen;

		CHECK(call(ST_LIBP_OP_UPLOAD_STATUS, req, 0u, resp, &rlen) == ST_LIB_OK && resp[0] == 1u &&
		      resp[1] == 1u && rd32(resp + 12u) == 12u, "UPLOAD_STATUS: open, valid, next 12");
	}
	wire_reset();
	CHECK(l_stream(12u, 0u, &next) == ST_LIB_OK && next == 12u, "STREAM at 12");
	host_init(&h, &SBIG, 12u);
	run(&h, 60000u, 0u);
	CHECK(h.done && up.acc.sectors == total && disk_matches(&SBIG, total) == 0u,
	      "the rest goes through");
	CHECK(l_commit(&SBIG, "Resumed", 0xFFFFu, NULL) == ST_LIB_OK, "COMMIT");
}

static void test_a_header_is_trusted_only_whole(void)
{
	static const char *const what[] = { "a wrong first byte", "a wrong second byte",
					    "an unknown type", "a sequence number with one bit changed",
					    "a payload CRC with one bit changed",
					    "a wrong first byte under a header CRC that matches",
					    "a wrong second byte under a header CRC that matches" };
	unsigned k;

	for (k = 0; k < 7u; k++) {
		static uint8_t fr[ST_FU_FRAME_BYTES];
		host_t h;
		uint32_t before, i;

		fresh_library();
		CHECK(l_begin(&SC, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM");
		host_init(&h, &SC, 0u);
		h.stop_at = 2u;
		run(&h, 200u, 0u);
		CHECK(up.acc.sectors == 2u, "two sectors in");
		/* sector 2, perfectly good -- under a header that is not */
		build_sector(&SC, 2u, fr + ST_FU_HDR_BYTES);
		st_fu_build_header(fr, ST_FU_TYPE_DATA, 2u,
				   st_crc32_compute(fr + ST_FU_HDR_BYTES, ST11_SECTOR_BYTES));
		if (k == 0u) {
			fr[0] ^= 0x01u;
		} else if (k == 1u) {
			fr[1] ^= 0x80u;
		} else if (k == 2u) {
			fr[2] = 9u;
			wr32(fr + ST_FU_OFF_HCRC, st_crc32_compute(fr, ST_FU_OFF_HCRC));   /* CRC right, type wrong */
		} else if (k == 3u) {
			fr[ST_FU_OFF_SEQ] ^= 0x01u;         /* now says sector 3 */
		} else if (k == 4u) {
			fr[ST_FU_OFF_CRC + 2u] ^= 0x40u;
		} else {
			/* the CRC is not the magic's job, nor the magic the CRC's */
			fr[k - 5u] ^= 0x04u;
			wr32(fr + ST_FU_OFF_HCRC, st_crc32_compute(fr, ST_FU_OFF_HCRC));
		}
		before = d_song_block_writes;
		h2d_put(fr, sizeof(fr));
		h.heard_T = T;
		for (i = 0; i < 60u; i++) {
			T++;
			host_step(&h);
			dev_rx(1216u, 64u);
			dev_service();
		}
		CHECK(h.closed && h.why == ST_FU_WHY_FRAMING, "%s: CLOSED, FRAMING (%u)", what[k],
		      (unsigned)h.why);
		CHECK(d_song_block_writes == before && up.acc.sectors == 2u,
		      "%s: nothing was written and nothing more is counted", what[k]);
	}
}

static void test_a_sector_past_the_extent_is_refused(void)
{
	static uint8_t fr[ST_FU_FRAME_BYTES];
	host_t h;
	uint32_t before, i;

	fresh_library();
	CHECK(l_begin(&SA, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM (6 sectors)");
	host_init(&h, &SA, 0u);
	h.no_end = true;
	run(&h, 500u, 0u);
	CHECK(up.acc.sectors == 6u, "the whole song is in");
	before = d_song_block_writes;
	memset(fr, 0x5A, sizeof(fr));
	st_fu_build_header(fr, ST_FU_TYPE_DATA, 6u, st_crc32_compute(fr + ST_FU_HDR_BYTES, ST11_SECTOR_BYTES));
	h2d_put(fr, sizeof(fr));
	for (i = 0; i < 50u; i++) {
		T++;
		host_step(&h);
		dev_rx(1216u, 0u + 512u);
		dev_service();
	}
	CHECK(h.closed && h.why == ST_FU_WHY_BOUNDS, "a seventh sector: CLOSED, BOUNDS (%u)", (unsigned)h.why);
	CHECK(d_song_block_writes == before && LG.bad_bounds == 0u, "and nothing was written for it");
	CHECK(up.acc.sectors == 6u && disk_matches(&SA, 6u) == 0u, "the six are untouched");
}

static void test_a_host_that_stops(void)
{
	static uint8_t fr[ST_FU_FRAME_BYTES];
	host_t h;
	uint32_t i;

	/* part-way through a frame */
	fresh_library();
	CHECK(l_begin(&SC, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM");
	host_init(&h, &SC, 0u);
	h.stop_at = 3u;
	run(&h, 300u, 0u);
	CHECK(up.acc.sectors == 3u, "three sectors in");
	build_sector(&SC, 3u, fr + ST_FU_HDR_BYTES);
	st_fu_build_header(fr, ST_FU_TYPE_DATA, 3u, st_crc32_compute(fr + ST_FU_HDR_BYTES, ST11_SECTOR_BYTES));
	h2d_put(fr, 5000u);               /* and then nothing */
	for (i = 0; i < ST_FU_FRAME_STALL_MS - 100u; i++) {
		T++;
		host_step(&h);
		dev_rx(1216u, 64u);
		dev_service();
	}
	CHECK(st_fu_active(&FU) && !h.closed, "not before %u ms", ST_FU_FRAME_STALL_MS);
	for (i = 0; i < 400u; i++) {
		T++;
		host_step(&h);
		dev_rx(1216u, 64u);
		dev_service();
	}
	CHECK(h.closed && h.why == ST_FU_WHY_STALL, "a frame that stops arriving: CLOSED, STALL");
	CHECK(up.open && up.acc.sectors == 3u && disk_matches(&SC, 3u) == 0u,
	      "the three stand, and the half sector was never written");
	CHECK(!st_fu_active(&FU), "and the link is commands again");

	/* between frames */
	fresh_library();
	CHECK(l_begin(&SC, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM");
	host_init(&h, &SC, 0u);
	h.stop_at = 4u;
	run(&h, ST_FU_IDLE_MS - 500u, 0u);
	CHECK(st_fu_active(&FU) && !h.closed && up.acc.sectors == 4u, "quiet for less than %u ms: still open", ST_FU_IDLE_MS);
	run(&h, 1500u, 0u);
	CHECK(h.closed && h.why == ST_FU_WHY_STALL, "quiet for longer: CLOSED, STALL");

	/* BUT NOT WHILE THE SILENCE IS OURS: the card is busy, the host's
	 * window is shut, and it is waiting for us */
	fresh_library();
	CHECK(l_begin(&SBIG, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM");
	host_init(&h, &SBIG, 0u);
	F.busy = ST_FU_IDLE_MS + 5000u;
	run(&h, ST_FU_IDLE_MS + 4000u, 0u);
	CHECK(!h.closed && st_fu_active(&FU),
	      "a card busy for %u ms with the window full is not the host stalling",
	      ST_FU_IDLE_MS + 4000u);
	run(&h, 60000u, 0u);
	CHECK(h.done && disk_matches(&SBIG, 60u) == 0u, "and when it comes back the song finishes");

	/* NOR WITH THE WINDOW HALF FULL. Two sectors are in and waiting for
	 * the card; the host has nothing it must say until it hears about
	 * them. The idle clock is for a host that owes US something. */
	fresh_library();
	CHECK(l_begin(&SC, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM");
	for (i = 0; i < 2u; i++) {
		build_sector(&SC, i, fr + ST_FU_HDR_BYTES);
		st_fu_build_header(fr, ST_FU_TYPE_DATA, i,
				   st_crc32_compute(fr + ST_FU_HDR_BYTES, ST11_SECTOR_BYTES));
		h2d_put(fr, sizeof(fr));
	}
	F.busy = ST_FU_IDLE_MS + 3000u;
	for (i = 0; i < ST_FU_IDLE_MS + 2000u; i++) {
		T++;
		dev_rx(1216u, 64u);
		dev_service();
	}
	CHECK(st_fu_active(&FU) && LG.acks_closed == 0u && up.acc.sectors == 0u,
	      "two sectors waiting on a busy card for %u ms, the host silent: not closed",
	      ST_FU_IDLE_MS + 2000u);
	for (i = 0; i < 1200u; i++) {
		T++;
		dev_rx(1216u, 64u);
		dev_service();
	}
	CHECK(up.acc.sectors == 2u && disk_matches(&SC, 2u) == 0u && st_fu_active(&FU),
	      "the card comes back and both are written");
	for (i = 0; i < ST_FU_IDLE_MS + 500u; i++) {
		T++;
		dev_rx(1216u, 64u);
		dev_service();
	}
	CHECK(!st_fu_active(&FU) && LG.acks_closed == 1u && LG.last_reason == ST_FU_WHY_STALL,
	      "and THEN the host's silence is the host's: CLOSED, STALL");
}

static void test_end_is_only_the_end_when_it_is(void)
{
	host_t h;
	uint8_t e[ST_FU_HDR_BYTES];
	uint32_t i, next = 0u;

	/* END naming a count that is not what arrived */
	fresh_library();
	CHECK(l_begin(&SC, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM");
	host_init(&h, &SC, 0u);
	h.stop_at = 4u;
	run(&h, 300u, 0u);
	st_fu_build_header(e, ST_FU_TYPE_END, 9u, 0u);
	h2d_put(e, sizeof(e));
	h.heard_T = T;
	for (i = 0; i < 50u; i++) {
		T++;
		host_step(&h);
		dev_rx(1216u, 64u);
		dev_service();
	}
	CHECK(h.closed && h.why == ST_FU_WHY_END_SHORT, "END 9 after 4 sectors: CLOSED, END_SHORT (%u)", (unsigned)h.why);
	CHECK(up.acc.sectors == 4u, "four stand");

	/* an early END is allowed: the stream ends, the upload does not */
	fresh_library();
	CHECK(l_begin(&SC, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM");
	host_init(&h, &SC, 0u);
	h.total = 4u;                     /* the host means to pause after four */
	run(&h, 5000u, 0u);
	CHECK(h.done && !st_fu_active(&FU) && up.open && up.acc.sectors == 4u,
	      "END 4 after 4 sectors: DONE at 4, the upload still open");
	CHECK(l_commit(&SC, "Half", 0xFFFFu, NULL) == ST_LIB_ERR_INCOMPLETE, "COMMIT: INCOMPLETE");
	CHECK(l_stream(4u, 0u, &next) == ST_LIB_OK, "a second stream at 4");
	host_init(&h, &SC, 4u);
	run(&h, 5000u, 0u);
	CHECK(h.done && up.acc.sectors == 9u && l_commit(&SC, "Whole", 0xFFFFu, NULL) == ST_LIB_OK,
	      "finishes and commits");

	/* the card fails AFTER the host has said END and gone quiet (a song
	 * that fits the window, so END can be on the wire before the card
	 * has done anything) */
	fresh_library();
	CHECK(l_begin(&SA, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM");
	host_init(&h, &SA, 0u);
	h.per_step = 6u;
	F.busy = 60u;                     /* everything arrives, END included, before the card moves */
	F.rfail_seq = 4; F.rfail_n = 1u;
	run(&h, 5000u, 0u);
	CHECK(h.closed && h.why == ST_FU_WHY_READBACK && h.acked < 6u,
	      "a read-back failing after END: CLOSED with the reason (%u), next_seq %u",
	      (unsigned)h.why, (unsigned)h.acked);
	for (i = 0; i < 400u; i++) {
		T++;
		dev_rx(1216u, 64u);
		dev_service();
	}
	CHECK(!st_fu_active(&FU) && up.acc.sectors == h.acked, "commands again; the count is what was said");
	wire_reset();
	CHECK(l_stream(h.acked, 0u, &next) == ST_LIB_OK, "a new stream there");
	host_init(&h, &SA, next);
	run(&h, 5000u, 0u);
	CHECK(h.done && disk_matches(&SA, 6u) == 0u && l_commit(&SA, "After", 0xFFFFu, NULL) == ST_LIB_OK,
	      "and the song commits");

	/* BETWEEN END AND DONE THE NEXT BYTES ARE COMMANDS, and are left alone */
	fresh_library();
	CHECK(l_begin(&SA, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM");
	host_init(&h, &SA, 0u);
	h.per_step = 6u;
	F.busy = 80u;
	for (i = 0; i < 40u; i++) {
		T++;
		host_step(&h);
		dev_rx(100000u, 1024u);
		dev_service();
	}
	CHECK(h.end_sent && st_fu_active(&FU) && !st_fu_rx_wants_bytes(&FU) && up.acc.sectors == 0u,
	      "END is in, the card has written nothing yet, and the stream wants no more bytes");
	h2d_put((const uint8_t *)"PLXQ", 4u);
	for (i = 0; i < 300u && !h.done; i++) {
		T++;
		host_step(&h);
		dev_rx(100000u, 1024u);
		dev_service();
	}
	CHECK(h.done && h2d_w - h2d_r == 4u && memcmp(h2d + h2d_r, "PLXQ", 4u) == 0,
	      "the four bytes sent after END were not taken by the stream: they are commands");

	/* CLOSE: the host wants out, from anywhere */
	fresh_library();
	CHECK(l_begin(&SC, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM");
	host_init(&h, &SC, 0u);
	h.stop_at = 5u;
	run(&h, 300u, 0u);
	st_fu_build_header(e, ST_FU_TYPE_CLOSE, 0u, 0u);
	h2d_put(e, sizeof(e));
	h.stop_at = 0xFFFFFFFFu;
	h.no_end = true;
	h.next = h.total;                 /* and sends nothing more */
	h.heard_T = T;
	for (i = 0; i < 50u; i++) {
		T++;
		host_step(&h);
		dev_rx(1216u, 64u);
		dev_service();
	}
	CHECK(h.closed && h.why == ST_FU_WHY_HOST && h.acked == 5u && up.open && up.acc.sectors == 5u,
	      "CLOSE: CLOSED, HOST (%u), with the five that are in", (unsigned)h.why);
}

static void test_abort_and_begin_end_a_stream(void)
{
	uint8_t req[4], resp[ST_LIBP_MAX_PAYLOAD];
	uint32_t rlen;

	fresh_library();
	CHECK(l_begin(&SC, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK && st_fu_active(&FU), "a stream");
	CHECK(call(ST_LIBP_OP_ABORT, req, 0u, resp, &rlen) == ST_LIB_OK && !st_fu_active(&FU) && !up.open,
	      "ABORT ends the stream with the upload");
	CHECK(l_begin(&SC, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK && st_fu_active(&FU), "another");
	CHECK(l_begin(&SA, 0u) == ST_LIB_OK && !st_fu_active(&FU), "a new BEGIN has no stream yet");
	CHECK(st_fu_take(&FU, &rlen, (uint8_t **)&resp) == 0u, "a closed stream gives the card nothing");
}

static void test_the_usb_hint_never_promises_bytes_that_are_not_coming(void)
{
	static uint8_t fr[ST_FU_FRAME_BYTES];
	uint32_t i, off;

	fresh_library();
	CHECK(l_begin(&SC, 0u) == ST_LIB_OK && l_stream(0u, 0u, NULL) == ST_LIB_OK, "BEGIN, STREAM");
	CHECK(st_fu_rx_expect(&FU) == 0u, "before any byte: nothing is promised");
	build_sector(&SC, 0u, fr + ST_FU_HDR_BYTES);
	st_fu_build_header(fr, ST_FU_TYPE_DATA, 0u, st_crc32_compute(fr + ST_FU_HDR_BYTES, ST11_SECTOR_BYTES));
	/* fed a few bytes at a time: after each piece, what is promised is
	 * exactly the rest of THIS frame and never a byte of the next */
	off = 0u;
	i = 0u;
	while (off < sizeof(fr)) {
		uint8_t *dst;
		size_t want = st_fu_rx_want(&FU, &dst), n = 1u + (rnd32() % 700u);
		uint8_t junk[64];

		if (n > want) {
			n = want;
		}
		if (n > sizeof(fr) - off) {
			n = sizeof(fr) - off;
		}
		if (dst == NULL && n > sizeof(junk)) {
			n = sizeof(junk);
		}
		memcpy(dst != NULL ? dst : junk, fr + off, n);
		st_fu_rx_got(&FU, dst != NULL ? dst : junk, n, T);
		off += (uint32_t)n;
		if (st_fu_rx_expect(&FU) != sizeof(fr) - off) {
			i++;
		}
	}
	CHECK(i == 0u, "the promise was wrong after %u pieces", (unsigned)i);
	CHECK(st_fu_rx_expect(&FU) == 0u && FU.rx_next == 1u, "between frames: nothing again");
	/* a parked receiver promises nothing, and wants nothing */
	FU.rx_next = FU.done + ST_FU_SLOTS;   /* as if six sectors were held */
	st_fu_build_header(fr, ST_FU_TYPE_DATA, FU.rx_next, 0u);
	{
		uint8_t *dst;
		size_t want = st_fu_rx_want(&FU, &dst);

		memcpy(dst, fr, want);
		st_fu_rx_got(&FU, dst, want, T);
		CHECK(st_fu_rx_blocked(&FU) && st_fu_rx_want(&FU, &dst) == 0u && st_fu_rx_expect(&FU) == 0u &&
		      st_fu_rx_wants_bytes(&FU), "no slot: it takes nothing, promises nothing, and the bytes are still its own");
		CHECK(!st_fu_rx_resume(&FU), "and is not woken while there is still no slot");
	}
}

/* a stream-upload of SD, as a transaction for the power-cut sweep */
static st_lib_status_t txn_stream_d(void)
{
	return stream_upload(&SD, "Delta", NULL);
}

static void test_power_cut_at_every_write_of_a_streamed_upload(void)
{
	library_of_three();
	T = 5000u;
	sweep("streamed upload", txn_stream_d);
	CHECK(lib.song_count == 4u, "four songs after it");
}

static void test_xstats_reports_what_was_counted(void)
{
	uint8_t req[4], resp[ST_LIBP_MAX_PAYLOAD];
	uint32_t rlen, id = 0u;

	fresh_library();
	CHECK(stream_upload(&SBIG, "Stats", &id) == ST_LIB_OK, "a streamed upload");
	XS.stream_ms = 600u;              /* as main.c would have measured */
	XS.total_ms = 800u;
	XS.write_us = 123456u;
	CHECK(call(ST_LIBP_OP_XSTATS, req, 0u, resp, &rlen) == ST_LIB_OK && rlen == ST_LIBP_XSTATS_BYTES,
	      "XSTATS: %u bytes", (unsigned)ST_LIBP_XSTATS_BYTES);
	CHECK(rd32(resp) == ST_LIBP_XMODE_STREAM && rd32(resp + 4u) == 60u && rd32(resp + 4u * 9u) == 123456u,
	      "mode stream, 60 sectors, the write time as given");
	CHECK(rd32(resp + 4u * 19u) == RX_CHUNK_MAX && rd32(resp + 4u * 21u) == 60u * 16u,
	      "the chunk in force and the upload's size");
	CHECK(rd32(resp + 4u * 22u) == 60u * 8192u * 1000u / 600u, "stream rate: %u B/s", (unsigned)rd32(resp + 4u * 22u));
	CHECK(rd32(resp + 4u * 23u) == 60u * 16u * 512u * 1000u / 800u, "BEGIN-to-COMMIT rate: %u B/s", (unsigned)rd32(resp + 4u * 23u));
	CHECK(call(ST_LIBP_OP_XSTATS, req, 1u, resp, &rlen) == ST_LIB_ERR_BAD_LENGTH, "with a payload: BAD_LENGTH");
	CHECK(l_begin(&SA, 0u) == ST_LIB_OK && XS.sectors == 0u && XS.mode == ST_LIBP_XMODE_NONE &&
	      XS.blocks == 6u * 16u, "BEGIN zeroes them and records the size");
}

static void test_anything_in_any_order(void)
{
	uint32_t trial, uploads = 0u, sectors = 0u, closes = 0u, resends = 0u, reopen_max = 0u;

	g_rs = 0x5EED1234u;
	for (trial = 0; trial < 400u; trial++) {
		static const songdef_t *const songs[] = { &SA, &SB, &SC, &SD, &SBIG };
		const songdef_t *d = songs[rnd32() % 5u];
		const uint32_t total = st_pl_groups_for_frames(d->frames);
		uint32_t opens = 0u, next = 0u, id = 0u;
		bool finished = false;

		fresh_library();
		T = 1000u + trial * 7u;
		if (l_begin(d, 0u) != ST_LIB_OK) {
			CHECK(false, "trial %u: BEGIN", (unsigned)trial);
			continue;
		}
		while (!finished && opens < 40u) {
			host_t h;
			uint32_t i;

			/* the host waits for the line to be quiet before it asks */
			for (i = 0; i < 600u && st_fu_active(&FU); i++) {
				T++;
				dev_rx(1216u, 1u + rnd32() % RX_CHUNK_MAX);
				dev_service();
			}
			wire_reset();
			if (l_stream(up.acc.sectors, (rnd32() % 3u) ? 0u : 64u * (1u + rnd32() % 16u), &next) != ST_LIB_OK) {
				CHECK(false, "trial %u: STREAM at %u", (unsigned)trial, (unsigned)up.acc.sectors);
				break;
			}
			opens++;
			host_init(&h, d, next);
			h.per_step = 1u + rnd32() % 8u;
			h.flood = (rnd32() % 5u) == 0u;
			if (rnd32() % 3u == 0u) { h.hurt_seq = (int32_t)(rnd32() % total); h.hurt_n = 1u + rnd32() % 2u; }
			if (rnd32() % 4u == 0u) { h.lost_seq = (int32_t)(rnd32() % total); h.lost_n = 1u; }
			if (rnd32() % 4u == 0u) { h.twice_seq = (int32_t)(rnd32() % total); h.twice_n = 1u; }
			if (rnd32() % 4u == 0u) { h.lose_acks = rnd32() % 5u; }
			faults_clear();
			if (rnd32() % 3u == 0u) { F.wfail_seq = (int32_t)(rnd32() % total); F.wfail_n = 1u + rnd32() % 14u; }
			if (rnd32() % 3u == 0u) { F.rfail_seq = (int32_t)(rnd32() % total); F.rfail_n = 1u + rnd32() % 5u; }
			if (rnd32() % 3u == 0u) { F.rot_seq = (int32_t)(rnd32() % total); F.rot_n = 1u + rnd32() % 5u; }
			if (rnd32() % 4u == 0u) { F.busy = rnd32() % 200u; }
			if (rnd32() % 6u == 0u) {
				/* garbage in the stream, somewhere */
				uint8_t g[23];

				memset(g, (int)(rnd32() & 0xFFu), sizeof(g));
				h2d_put(g, 1u + rnd32() % sizeof(g));
			}
			run(&h, 40000u, 0u);
			resends += h.resends;
			if (h.done && up.acc.sectors == total) {
				finished = true;
			} else if (h.closed) {
				closes++;
			} else if (!h.done) {
				CHECK(false, "trial %u: the stream neither finished nor closed", (unsigned)trial);
				break;
			}
			/* WHATEVER HAPPENED: what is counted is on the disk, in order */
			CHECK(up.open && up.acc.valid, "trial %u: the upload is open and its hash valid", (unsigned)trial);
			CHECK(up.acc.sectors == h.acked || h.done,
			      "trial %u: the device counts %u, the host was told %u", (unsigned)trial,
			      (unsigned)up.acc.sectors, (unsigned)h.acked);
			CHECK(disk_matches(d, up.acc.sectors) == 0u, "trial %u: a counted sector is not the song's",
			      (unsigned)trial);
			CHECK(LG.bad_bounds == 0u && LG.bad_cross == 0u && LG.bad_order == 0u && g_inv_bad == 0u,
			      "trial %u: bounds %u cross %u order %u invariants %u", (unsigned)trial,
			      (unsigned)LG.bad_bounds, (unsigned)LG.bad_cross, (unsigned)LG.bad_order,
			      (unsigned)g_inv_bad);
		}
		if (opens > reopen_max) {
			reopen_max = opens;
		}
		CHECK(finished, "trial %u: the song never finished in %u streams", (unsigned)trial, (unsigned)opens);
		if (finished) {
			CHECK(l_commit(d, "Any", 0xFFFFu, &id) == ST_LIB_OK && song_audio_ok(id),
			      "trial %u: it commits and verifies", (unsigned)trial);
			uploads++;
			sectors += total;
		}
	}
	printf("  %u uploads, %u sectors, %u RESENDs, %u streams closed and reopened (most for one song: %u)\n",
	       (unsigned)uploads, (unsigned)sectors, (unsigned)resends, (unsigned)closes, (unsigned)reopen_max);
	CHECK(closes > 20u && resends > 100u, "the faults were exercised (%u closes, %u resends)",
	      (unsigned)closes, (unsigned)resends);
}

/*
 * THE BYTES AND THE EXAMPLE THE DOCUMENTS QUOTE. Everything printed here is
 * built by production code -- st_fu_build_header(), st_fu_build_ack(),
 * st_libp_request_crc(), st_libp_build_reply(), st_lib_proto_handle() -- so
 * a companion written from the documents is written against the firmware.
 * The ones a companion cannot afford to get wrong are pinned as well.
 */
static void test_the_documents_fixtures_come_from_the_firmware(void)
{
	static uint8_t sec[ST11_SECTOR_BYTES];
	uint8_t h[ST_FU_HDR_BYTES], a[ST_FU_ACK_BYTES];
	uint8_t req[8], resp[ST_LIBP_MAX_PAYLOAD], frame[ST_LIBP_REPLY_MAX];
	uint32_t rlen = 0u, n, i, crc;
	host_t ho;
	static const uint8_t stream_reply[ST_LIBP_STREAM_REPLY_BYTES] = {
		0x00, 0x00, 0x00, 0x00,     /* next_seq 0            */
		0x06, 0x00,                 /* window 6              */
		0x03, 0x00,                 /* burst 3               */
		0x00, 0x04,                 /* rx_chunk 1024         */
		0x10, 0x20,                 /* frame_bytes 8208      */
		0x10, 0x0C, 0x01, 0x00 };   /* hdr 16, ack 12, v1, 0 */

	/* frames */
	st_fu_build_header(h, ST_FU_TYPE_DATA, 7u, 0x12345678u);
	fx("DATA seq=7 crc=12345678", h, sizeof(h));
	for (i = 0; i < ST11_SECTOR_BYTES; i++) {
		sec[i] = (uint8_t)(i * 7u + 3u);
	}
	crc = st_crc32_compute(sec, ST11_SECTOR_BYTES);
	st_fu_build_header(h, ST_FU_TYPE_DATA, 0u, crc);
	fx("DATA seq=0, payload[i]=(7i+3)&255", h, sizeof(h));
	CHECK(crc == 0xB65EF7BFu, "the pattern sector's CRC-32 is B65EF7BF (%08X)", (unsigned)crc);
	st_fu_build_header(h, ST_FU_TYPE_END, 6u, 0u);
	fx("END seq=6", h, sizeof(h));
	/* QUERY AND CLOSE ARE CONSTANTS, and the documents give them as bytes.
	 * They are the two frames a host sends when it is NOT sure the stream
	 * is still open -- so if it is not, they arrive in command mode, and
	 * none of their sixteen bytes may be a command. (CLOSE's seq is not
	 * interpreted; 1 is the smallest value whose header CRC has no command
	 * letter in it. With 0 the CRC begins with 'L'.) */
	{
		static const uint8_t query[ST_FU_HDR_BYTES] = {
			0xA6, 0x59, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00,
			0x00, 0x00, 0x00, 0x00, 0x35, 0x8F, 0xDA, 0x04 };
		static const uint8_t close_[ST_FU_HDR_BYTES] = {
			0xA6, 0x59, 0x04, 0x00, 0x01, 0x00, 0x00, 0x00,
			0x00, 0x00, 0x00, 0x00, 0xD2, 0x94, 0xAC, 0x2A };
		static const char cmds[] = "PRWMFXQUL";    /* xfer_service()'s whole alphabet */
		unsigned inert = 0u;

		st_fu_build_header(h, ST_FU_TYPE_QUERY, 0u, 0u);
		fx("QUERY", h, sizeof(h));
		CHECK(memcmp(h, query, sizeof(query)) == 0, "QUERY is the document's sixteen bytes");
		for (i = 0; i < ST_FU_HDR_BYTES; i++) {
			inert += (h[i] != 0u && strchr(cmds, (int)h[i]) != NULL) ? 1u : 0u;
		}
		st_fu_build_header(h, ST_FU_TYPE_CLOSE, 1u, 0u);
		fx("CLOSE", h, sizeof(h));
		CHECK(memcmp(h, close_, sizeof(close_)) == 0, "CLOSE is the document's sixteen bytes");
		for (i = 0; i < ST_FU_HDR_BYTES; i++) {
			inert += (h[i] != 0u && strchr(cmds, (int)h[i]) != NULL) ? 1u : 0u;
		}
		CHECK(inert == 0u, "neither contains a byte the command layer acts on (%u do)", inert);
		CHECK(ST_LIBP_CMD == 'L', "(the alphabet is the wiring check's to hold: section O)");
	}
	/* acks */
	st_fu_build_ack(a, ST_FU_ACK_PROGRESS, ST_FU_WHY_NONE, 5u, 42u);
	fx("ack PROGRESS free=5 next=42", a, sizeof(a));
	st_fu_build_ack(a, ST_FU_ACK_DONE, ST_FU_WHY_NONE, 6u, 6u);
	fx("ack DONE next=6", a, sizeof(a));
	st_fu_build_ack(a, ST_FU_ACK_RESEND, ST_FU_WHY_PAYLOAD_CRC, 4u, 2u);
	fx("ack RESEND PAYLOAD_CRC next=2", a, sizeof(a));
	st_fu_build_ack(a, ST_FU_ACK_CLOSED, ST_FU_WHY_STALL, 6u, 3u);
	fx("ack CLOSED STALL next=3", a, sizeof(a));
	st_fu_build_ack(a, ST_FU_ACK_CLOSED, ST_FU_WHY_HOST, 6u, 5u);
	fx("ack CLOSED HOST next=5", a, sizeof(a));

	/* L STREAM, as whole frames */
	fresh_library();
	CHECK(l_begin(&SA, 0u) == ST_LIB_OK, "BEGIN (6 sectors)");
	fast_rig();
	memset(req, 0, sizeof(req));
	frame[0] = (uint8_t)'L';
	frame[1] = ST_LIBP_OP_STREAM;
	frame[2] = 8u;
	frame[3] = 0u;
	memcpy(frame + 4u, req, 8u);
	wr32(frame + 12u, st_libp_request_crc(ST_LIBP_OP_STREAM, req, 8u));
	fx("L STREAM request first=0 chunk=0", frame, 16u);
	CHECK(call(ST_LIBP_OP_STREAM, req, 8u, resp, &rlen) == ST_LIB_OK &&
	      rlen == ST_LIBP_STREAM_REPLY_BYTES && memcmp(resp, stream_reply, sizeof(stream_reply)) == 0,
	      "STREAM's reply is the sixteen bytes the document gives");
	n = st_libp_build_reply(ST_LIBP_OP_STREAM, ST_LIB_OK, resp, rlen, frame);
	fx("L STREAM reply OK", frame, n);
	st_fu_close(&FU);
	/* ...and refused: the wrong sector */
	fast_rig();
	wr32(req, 3u);
	CHECK(call(ST_LIBP_OP_STREAM, req, 8u, resp, &rlen) == ST_LIB_ERR_BAD_SEQ && rlen == 8u &&
	      rd32(resp) == 0u && resp[4] == 1u, "STREAM at 3: BAD_SEQ {next_seq 0, hash_valid 1}");
	n = st_libp_build_reply(ST_LIBP_OP_STREAM, ST_LIB_ERR_BAD_SEQ, resp, rlen, frame);
	fx("L STREAM reply BAD_SEQ", frame, n);
	frame[0] = (uint8_t)'L';
	frame[1] = ST_LIBP_OP_XSTATS;
	frame[2] = frame[3] = 0u;
	wr32(frame + 4u, st_libp_request_crc(ST_LIBP_OP_XSTATS, NULL, 0u));
	fx("L XSTATS request", frame, 8u);

	/* AN UPLOAD, as it goes: six sectors, the third damaged on the way */
	wr32(req, 0u);
	fast_rig();
	CHECK(call(ST_LIBP_OP_STREAM, req, 8u, resp, &rlen) == ST_LIB_OK, "STREAM");
	rx_awake = true;
	host_init(&ho, &SA, 0u);
	ho.hurt_seq = 2;
	ho.hurt_n = 1u;
	g_trace = true;
	printf("  TRACE (ms are the model's; only the order is the protocol's)\n");
	run(&ho, 20000u, 0u);
	g_trace = false;
	CHECK(ho.done && ho.resends == 1u && LG.ack_flood == 0u, "the example ends in DONE after one RESEND");
	{
		const uint32_t bad = disk_matches(&SA, 6u);
		const st_lib_status_t cs = l_commit(&SA, "Example", 0xFFFFu, NULL);

		CHECK(cs == ST_LIB_OK && bad == 0u,
		      "and commits the song that was sent (status %d, %u sectors differ)", (int)cs,
		      (unsigned)bad);
	}
}

int main(void)
{
	RUN(test_frames_and_acks_are_what_the_document_says);
	RUN(test_the_documents_fixtures_come_from_the_firmware);
	RUN(test_a_song_goes_through_and_is_the_song);
	RUN(test_stream_needs_an_upload_and_the_right_sector);
	RUN(test_a_host_that_ignores_the_window_loses_nothing);
	RUN(test_damage_in_transit_never_reaches_the_card);
	RUN(test_the_card_failing_is_asked_again_then_given_up_on);
	RUN(test_lost_acks_duplicates_and_lost_frames);
	RUN(test_a_bad_header_closes_the_stream_and_keeps_the_upload);
	RUN(test_a_header_is_trusted_only_whole);
	RUN(test_a_sector_past_the_extent_is_refused);
	RUN(test_a_host_that_stops);
	RUN(test_end_is_only_the_end_when_it_is);
	RUN(test_abort_and_begin_end_a_stream);
	RUN(test_the_usb_hint_never_promises_bytes_that_are_not_coming);
	RUN(test_power_cut_at_every_write_of_a_streamed_upload);
	RUN(test_xstats_reports_what_was_counted);
	RUN(test_anything_in_any_order);

	printf("\n%d cases, %d checks, %d failures\n", g_cases, g_checks, g_failures);
	if (g_failures == 0) {
		printf("FAST UPLOAD: a sector is counted only when it is on the disk, intact and in order\n");
	}
	printf("NOTE: production stream, protocol and library code against a MODELLED companion, card and "
	       "wire. It proves the rules; it measures no throughput.\n");
	return g_failures ? 1 : 0;
}
