/*
 * st_fastup.c -- see st_fastup.h. PURE.
 */
#include "st_fastup.h"

#include <string.h>

#include "st_crc32.h"
#include "st_transfer_protocol.h"

static void p32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static uint32_t g32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
	       ((uint32_t)p[3] << 24);
}

/* ---- framing ---------------------------------------------------------- */

void st_fu_build_header(uint8_t out[ST_FU_HDR_BYTES], uint8_t type, uint32_t seq,
			uint32_t payload_crc)
{
	out[ST_FU_OFF_MAGIC0] = ST_FU_MAGIC0;
	out[ST_FU_OFF_MAGIC1] = ST_FU_MAGIC1;
	out[ST_FU_OFF_TYPE]   = type;
	out[ST_FU_OFF_FLAGS]  = 0u;
	p32(out + ST_FU_OFF_SEQ, seq);
	p32(out + ST_FU_OFF_CRC, payload_crc);
	p32(out + ST_FU_OFF_HCRC, st_crc32_compute(out, ST_FU_OFF_HCRC));
}

void st_fu_build_ack(uint8_t out[ST_FU_ACK_BYTES], uint8_t status, uint8_t reason,
		     uint8_t free_slots, uint32_t next_seq)
{
	out[ST_FU_ACK_OFF_TAG]    = ST_FU_ACK_TAG;
	out[ST_FU_ACK_OFF_STATUS] = status;
	out[ST_FU_ACK_OFF_REASON] = reason;
	out[ST_FU_ACK_OFF_FREE]   = free_slots;
	p32(out + ST_FU_ACK_OFF_NEXT, next_seq);
	p32(out + ST_FU_ACK_OFF_CRC, st_crc32_compute(out, ST_FU_ACK_OFF_CRC));
}

bool st_fu_parse_ack(const uint8_t in[ST_FU_ACK_BYTES], uint8_t *status, uint8_t *reason,
		     uint8_t *free_slots, uint32_t *next_seq)
{
	if (in[ST_FU_ACK_OFF_TAG] != ST_FU_ACK_TAG ||
	    g32(in + ST_FU_ACK_OFF_CRC) != st_crc32_compute(in, ST_FU_ACK_OFF_CRC)) {
		return false;
	}
	*status     = in[ST_FU_ACK_OFF_STATUS];
	*reason     = in[ST_FU_ACK_OFF_REASON];
	*free_slots = in[ST_FU_ACK_OFF_FREE];
	*next_seq   = g32(in + ST_FU_ACK_OFF_NEXT);
	return true;
}

/* ---- helpers ---------------------------------------------------------- */

static uint8_t *slot_of(const st_fu_t *f, uint32_t seq)
{
	return f->buf + (size_t)(seq % ST_FU_SLOTS) * ST11_SECTOR_BYTES;
}

/* The stream is over for the host; whatever is still arriving is dropped
 * until it stops (st_fu_poll()). */
static void close_with(st_fu_t *f, uint8_t why)
{
	if (f->ev_close_why == ST_FU_WHY_NONE) {
		f->ev_close_why = why;
	}
	f->rx_state = ST_FU_RX_DRAIN;
}

/* ---- SERVICE ---------------------------------------------------------- */

void st_fu_reset(st_fu_t *f)
{
	memset(f, 0, sizeof(*f));
	f->rx_state = ST_FU_RX_OFF;
}

bool st_fu_open(st_fu_t *f, uint8_t *buf, uint32_t first_seq, uint32_t total, uint32_t now_ms)
{
	st_fu_reset(f);
	if (buf == NULL || total == 0u || first_seq > total) {
		return false;
	}
	f->buf         = buf;
	f->total       = total;
	f->done        = first_seq;
	f->rx_next     = first_seq;
	f->last_rx_ms  = now_ms;
	f->last_ack_ms = now_ms;
	f->rx_state    = ST_FU_RX_HDR;
	return true;
}

bool st_fu_active(const st_fu_t *f)
{
	return f->rx_state != ST_FU_RX_OFF;
}

void st_fu_close(st_fu_t *f)
{
	st_fu_reset(f);
}

uint8_t st_fu_free_slots(const st_fu_t *f)
{
	const uint32_t held = f->rx_next - f->done;

	return (uint8_t)((held >= ST_FU_SLOTS) ? 0u : (ST_FU_SLOTS - held));
}

uint32_t st_fu_take(st_fu_t *f, uint32_t *seq, uint8_t **data)
{
	uint32_t n, room;

	if (f->rx_state == ST_FU_RX_OFF || f->taken != 0u) {
		return 0u;
	}
	n = f->rx_next - f->done;
	if (n == 0u) {
		return 0u;
	}
	if (n > ST_FU_BURST_MAX) {
		n = ST_FU_BURST_MAX;
	}
	/* One burst is one contiguous run of the buffer. */
	room = ST_FU_SLOTS - (f->done % ST_FU_SLOTS);
	if (n > room) {
		n = room;
	}
	*seq  = f->done;
	*data = slot_of(f, f->done);
	f->taken = n;
	return n;
}

uint32_t st_fu_expect_crc(const st_fu_t *f, uint32_t i)
{
	return f->slot_crc[(f->done + i) % ST_FU_SLOTS];
}

void st_fu_release(st_fu_t *f, uint32_t ok, uint8_t why, uint32_t now_ms)
{
	const uint32_t n = f->taken;

	(void)now_ms;
	f->taken = 0u;
	if (ok > n) {
		ok = n;
	}
	if (ok != 0u) {
		f->done += ok;
		f->ack_owed = true;
		f->fail_count = 0u;
	}
	if (ok == n) {
		return;
	}

	/* A SECTOR DID NOT MAKE IT TO FLASH INTACT. Its slot has been
	 * overwritten by the read-back, so the bytes are gone from here: the
	 * host has them and is asked again. Everything received after it is
	 * discarded with it -- go-back-N -- because those slots are about to
	 * be refilled from `done` upward, and one rule is simpler to be sure
	 * of than two. */
	if (f->fail_count == 0u || f->fail_seq != f->done) {
		f->fail_seq   = f->done;
		f->fail_count = 0u;
	}
	f->fail_count++;

	f->rx_next = f->done;
	if (f->rx_state == ST_FU_RX_PAYLOAD || f->rx_state == ST_FU_RX_WAIT_SLOT) {
		/* A frame is part-way in (or parked at its header). It is one
		 * of the discarded ones: the rest of it is read and dropped. */
		f->rx_state = ST_FU_RX_SKIP;
	}

	if (f->rx_state == ST_FU_RX_ENDED) {
		/* The host has finished and gone quiet; there is nobody to ask
		 * again. The stream closes with what failed, and the host opens
		 * another at next_seq. */
		close_with(f, why);
		return;
	}
	if (f->fail_count >= ST_FU_STORAGE_TRIES) {
		close_with(f, ST_FU_WHY_STORAGE_GAVE_UP);
		return;
	}
	f->gap = true;
	f->ev_resend_why = why;
}

void st_fu_poll(st_fu_t *f, uint32_t now_ms, st_fu_say_t *say)
{
	say->send = false;
	say->status = ST_FU_ACK_PROGRESS;
	say->reason = ST_FU_WHY_NONE;

	if (f->rx_state == ST_FU_RX_OFF) {
		return;
	}

	/* ---- timeouts: the host stopped ---------------------------------- */
	if (f->rx_state == ST_FU_RX_PAYLOAD || f->rx_state == ST_FU_RX_SKIP ||
	    (f->rx_state == ST_FU_RX_HDR && f->hdr_have != 0u)) {
		if ((uint32_t)(now_ms - f->last_rx_ms) >= ST_FU_FRAME_STALL_MS) {
			close_with(f, ST_FU_WHY_STALL);
		}
	} else if (f->rx_state == ST_FU_RX_HDR && f->taken == 0u && f->rx_next == f->done) {
		/* Between frames with nothing of ours outstanding: every sector
		 * received is verified and acknowledged, so the silence is the
		 * host's. (With sectors still on their way to the card the
		 * silence is OURS -- the host's window is shut -- and no clock
		 * runs against it.) */
		if ((uint32_t)(now_ms - f->last_rx_ms) >= ST_FU_IDLE_MS &&
		    (uint32_t)(now_ms - f->last_ack_ms) >= ST_FU_IDLE_MS) {
			close_with(f, ST_FU_WHY_STALL);
		}
	}

	/* ---- CLOSED --------------------------------------------------------- */
	if (f->rx_state == ST_FU_RX_DRAIN) {
		if (!f->closed_said) {
			f->closed_said = true;
			f->last_ack_ms = now_ms;
			say->send = true;
			say->status = ST_FU_ACK_CLOSED;
			say->reason = f->ev_close_why;
			return;
		}
		if ((uint32_t)(now_ms - f->last_rx_ms) >= ST_FU_DRAIN_QUIET_MS &&
		    (uint32_t)(now_ms - f->last_ack_ms) >= ST_FU_DRAIN_QUIET_MS) {
			/* Quiet. The next byte is a command. */
			f->rx_state = ST_FU_RX_OFF;
		}
		return;
	}

	/* ---- RESEND --------------------------------------------------------- */
	if (f->ev_resend_why != ST_FU_WHY_NONE) {
		f->resend_why = f->ev_resend_why;
		f->ev_resend_why = ST_FU_WHY_NONE;
		f->resend_ms = now_ms;
		f->last_ack_ms = now_ms;
		f->ack_owed = false;
		f->n_resends++;
		say->send = true;
		say->status = ST_FU_ACK_RESEND;
		say->reason = f->resend_why;
		return;
	}
	if (f->resend_why != ST_FU_WHY_NONE) {
		if (!f->gap) {
			f->resend_why = ST_FU_WHY_NONE;      /* it came */
		} else if ((uint32_t)(now_ms - f->resend_ms) >= ST_FU_RESEND_REPEAT_MS) {
			f->resend_ms = now_ms;
			f->last_ack_ms = now_ms;
			say->send = true;
			say->status = ST_FU_ACK_RESEND;
			say->reason = f->resend_why;
			return;
		}
	}

	/* ---- DONE ----------------------------------------------------------- */
	if (f->rx_state == ST_FU_RX_ENDED && f->taken == 0u && f->done == f->end_seq) {
		f->done_said = true;
		f->last_ack_ms = now_ms;
		f->rx_state = ST_FU_RX_OFF;
		say->send = true;
		say->status = ST_FU_ACK_DONE;
		return;
	}

	/* ---- PROGRESS ------------------------------------------------------- */
	if (f->ack_owed) {
		f->ack_owed = false;
		f->ev_reack = false;
		f->last_ack_ms = now_ms;
		say->send = true;
		return;
	}
	if (f->ev_reack && (uint32_t)(now_ms - f->last_ack_ms) >= ST_FU_REACK_MS) {
		f->ev_reack = false;
		f->last_ack_ms = now_ms;
		say->send = true;
	}
}

/* ---- RECEIVER --------------------------------------------------------- */

bool st_fu_rx_wants_bytes(const st_fu_t *f)
{
	return f->rx_state != ST_FU_RX_OFF && f->rx_state != ST_FU_RX_ENDED;
}

bool st_fu_rx_blocked(const st_fu_t *f)
{
	return f->rx_state == ST_FU_RX_WAIT_SLOT;
}

bool st_fu_rx_resume(st_fu_t *f)
{
	if (f->rx_state == ST_FU_RX_WAIT_SLOT) {
		if (f->cur_seq - f->done >= ST_FU_SLOTS) {
			return false;                        /* still no room */
		}
		f->rx_state = ST_FU_RX_PAYLOAD;
		f->rx_parked = false;
		return true;
	}
	if (f->rx_parked) {
		/* It was parked and a release has since moved it on (to SKIP,
		 * or closed it): it still has to be told to start reading. */
		f->rx_parked = false;
		return true;
	}
	return false;
}

uint32_t st_fu_rx_expect(const st_fu_t *f)
{
	switch (f->rx_state) {
	case ST_FU_RX_PAYLOAD:
	case ST_FU_RX_SKIP:
		return ST11_SECTOR_BYTES - f->pay_have;
	case ST_FU_RX_HDR:
		return (f->hdr_have != 0u) ? (uint32_t)(ST_FU_HDR_BYTES - f->hdr_have) : 0u;
	default:
		return 0u;
	}
}

size_t st_fu_rx_want(const st_fu_t *f, uint8_t **dst)
{
	switch (f->rx_state) {
	case ST_FU_RX_HDR:
		*dst = (uint8_t *)&f->hdr[f->hdr_have];
		return (size_t)(ST_FU_HDR_BYTES - f->hdr_have);
	case ST_FU_RX_PAYLOAD:
		*dst = slot_of(f, f->cur_seq) + f->pay_have;
		return (size_t)(ST11_SECTOR_BYTES - f->pay_have);
	case ST_FU_RX_SKIP:
		*dst = NULL;
		return (size_t)(ST11_SECTOR_BYTES - f->pay_have);
	case ST_FU_RX_DRAIN:
		*dst = NULL;
		return (size_t)ST11_SECTOR_BYTES;
	default:
		*dst = NULL;
		return 0u;
	}
}

/* A whole header is in f->hdr. */
static void header_complete(st_fu_t *f)
{
	const uint8_t type = f->hdr[ST_FU_OFF_TYPE];
	const uint32_t seq = g32(f->hdr + ST_FU_OFF_SEQ);

	f->hdr_have = 0u;
	if (f->hdr[ST_FU_OFF_MAGIC0] != ST_FU_MAGIC0 || f->hdr[ST_FU_OFF_MAGIC1] != ST_FU_MAGIC1 ||
	    g32(f->hdr + ST_FU_OFF_HCRC) != st_crc32_compute(f->hdr, ST_FU_OFF_HCRC) ||
	    (type != ST_FU_TYPE_DATA && type != ST_FU_TYPE_END && type != ST_FU_TYPE_QUERY &&
	     type != ST_FU_TYPE_CLOSE)) {
		/* NOT A HEADER. Where the next one starts is no longer known,
		 * and nothing after this can be trusted to be what it says. */
		close_with(f, ST_FU_WHY_FRAMING);
		return;
	}

	if (type == ST_FU_TYPE_QUERY) {
		f->ev_reack = true;
		return;
	}
	if (type == ST_FU_TYPE_CLOSE) {
		/* The host wants out, whatever state this is in. */
		close_with(f, ST_FU_WHY_HOST);
		return;
	}

	if (type == ST_FU_TYPE_END) {
		if (f->gap) {
			/* The host ended before it heard the RESEND. It will
			 * send the missing sectors and END again. */
			return;
		}
		if (seq != f->rx_next) {
			close_with(f, ST_FU_WHY_END_SHORT);
			return;
		}
		f->end_seq = seq;
		f->rx_state = ST_FU_RX_ENDED;
		return;
	}

	/* DATA */
	f->cur_seq  = seq;
	f->cur_crc  = g32(f->hdr + ST_FU_OFF_CRC);
	f->run_crc  = ST_CRC32_INIT;
	f->pay_have = 0u;
	if (seq >= f->total) {
		close_with(f, ST_FU_WHY_BOUNDS);
		return;
	}
	if (seq == f->rx_next) {
		f->gap = false;                              /* the one that was wanted */
		if (seq - f->done < ST_FU_SLOTS) {
			f->rx_state = ST_FU_RX_PAYLOAD;
		} else {
			f->rx_state = ST_FU_RX_WAIT_SLOT;
			f->rx_parked = true;
			f->n_waits++;
		}
		return;
	}
	/* Not the one wanted. Its payload is read and dropped. */
	f->rx_state = ST_FU_RX_SKIP;
	if (seq < f->rx_next) {
		f->ev_reack = true;                          /* a duplicate: say where we are */
	} else if (!f->gap) {
		f->gap = true;                               /* a sector went missing */
		f->ev_resend_why = ST_FU_WHY_SEQUENCE;
	}
}

void st_fu_rx_got(st_fu_t *f, const uint8_t *p, size_t n, uint32_t now_ms)
{
	if (n == 0u) {
		return;
	}
	f->last_rx_ms = now_ms;

	switch (f->rx_state) {
	case ST_FU_RX_HDR:
		f->hdr_have = (uint8_t)(f->hdr_have + n);
		if (f->hdr_have >= ST_FU_HDR_BYTES) {
			header_complete(f);
		}
		break;
	case ST_FU_RX_PAYLOAD:
		f->run_crc = st_crc32_update(f->run_crc, p, n);
		f->pay_have += (uint32_t)n;
		if (f->pay_have >= ST11_SECTOR_BYTES) {
			if ((f->run_crc ^ 0xFFFFFFFFu) == f->cur_crc) {
				f->slot_crc[f->cur_seq % ST_FU_SLOTS] = f->cur_crc;
				f->rx_next = f->cur_seq + 1u;
				f->n_frames++;
			} else {
				/* DAMAGED ON THE WAY. It never reaches the card. */
				f->gap = true;
				f->ev_resend_why = ST_FU_WHY_PAYLOAD_CRC;
			}
			f->rx_state = ST_FU_RX_HDR;
		}
		break;
	case ST_FU_RX_SKIP:
		f->pay_have += (uint32_t)n;
		if (f->pay_have >= ST11_SECTOR_BYTES) {
			f->n_dropped++;
			f->rx_state = ST_FU_RX_HDR;
		}
		break;
	default:
		break;                                       /* DRAIN: dropped */
	}
}
