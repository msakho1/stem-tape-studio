/*
 * st_fastup.h -- THE FAST UPLOAD STREAM (st79).
 *
 * WHAT IT REPLACES, AND ONLY THAT. A library upload (st78) is
 *
 *     L BEGIN  ->  U, U, U ... one per 8,192-byte sector  ->  L COMMIT
 *
 * and each U is a full stop: the companion sends one sector, the device
 * receives it, hashes it, writes it, reads it back, hashes it again, answers,
 * and only then is the next one sent. Measured through the companion at about
 * 122 kB/s. This file replaces the middle of that -- the U, U, U -- with a
 * stream:
 *
 *     L BEGIN  ->  L STREAM  ->  frames, back to back  ->  L COMMIT
 *
 * BEGIN still allocates the extent, COMMIT still compares the four stem
 * hashes and still writes the catalog, and nothing about what makes a song
 * playable has moved. U still works, unchanged, for a companion that does
 * not know this exists.
 *
 * ---- THE STREAM ------------------------------------------------------------
 *
 * Host to device, one frame per sector:
 *
 *     [0]    0xA6        ST_FU_MAGIC0
 *     [1]    0x59        ST_FU_MAGIC1
 *     [2]    type        1 DATA, 2 END, 3 QUERY, 4 CLOSE
 *     [3]    0           flags, reserved
 *     [4..8)   seq       u32 LE. DATA: the sector's index in the song image.
 *                        END: the number of sectors sent. QUERY, CLOSE:
 *                        ignored.
 *     [8..12)  crc       u32 LE. DATA: CRC-32 of the 8,192 payload bytes.
 *                        END, QUERY, CLOSE: 0.
 *     [12..16) hcrc      u32 LE. CRC-32 of bytes [0,12).
 *     [16..)   payload   DATA only: exactly ST11_SECTOR_BYTES.
 *
 * The device decides where a sector goes -- start_block + 16 * seq, inside the
 * extent BEGIN allocated -- so the host sends no address.
 *
 * Device to host, ST_FU_ACK_BYTES, whenever there is something to say:
 *
 *     [0]    0xA7        ST_FU_ACK_TAG
 *     [1]    status      0 PROGRESS, 1 DONE, 2 RESEND, 3 CLOSED
 *     [2]    reason      why, for RESEND and CLOSED (st_fu_reason_t)
 *     [3]    free        receive slots free right now, 0..ST_FU_SLOTS
 *     [4..8)   next_seq  u32 LE. EVERY sector below this is on flash, read
 *                        back, and hashed into the upload. Nothing at or
 *                        above it is.
 *     [8..12)  crc       u32 LE. CRC-32 of bytes [0,8).
 *
 * ---- FLOW CONTROL: A WINDOW, AND USB UNDER IT --------------------------------
 *
 * The host may have ST_FU_SLOTS sectors outstanding: it may send DATA `seq`
 * only while seq < next_seq + ST_FU_SLOTS, with next_seq from the last ack.
 * Each slot is one sector of the buffer the caller lends, sector `seq` in
 * slot seq % ST_FU_SLOTS, so a host that keeps the rule can never find the
 * device without room.
 *
 * A host that breaks it loses nothing either. The receiver simply stops
 * taking bytes (ST_FU_RX_WAIT_SLOT) until a slot is free; the USB endpoint
 * then NAKs and the host's own write waits. That is the transport's flow
 * control, and it is the floor under the window, not a substitute for it.
 *
 * ---- WHAT A SECTOR GOES THROUGH, IN ORDER -----------------------------------
 *
 *   1. header CRC      a damaged header is never acted on (CLOSED, FRAMING)
 *   2. payload CRC     against the header's, as the bytes arrive (RESEND)
 *   3. program         the caller's eMMC write; the card's own CRC status
 *   4. read back       the caller's eMMC read; the card's own CRC16
 *   5. CRC-32 of what was READ BACK against the header's (RESEND)
 *   6. hashed into the upload's four stem checksums from the read-back bytes
 *   7. next_seq moves past it. Only now.
 *
 * Steps 3 to 6 are what U did, on the same bytes in the same order; 1 and 2
 * are stricter than U was. COMMIT then compares the stem checksums with the
 * descriptor exactly as before. "Verified" means the same thing it meant in
 * st78.
 *
 * ---- WHEN IT GOES WRONG ------------------------------------------------------
 *
 * RESEND (go-back-N). The device names next_seq and drops every frame until
 * that one arrives again. The host rewinds to it. Nothing was lost: sectors
 * below next_seq stand.
 *
 * CLOSED. The stream is over; the UPLOAD IS NOT. Everything below next_seq
 * stands and is still counted. The device then discards whatever is still
 * arriving until the line has been quiet for ST_FU_DRAIN_QUIET_MS, and is
 * back in command mode. The host stops sending, waits, and either opens a
 * new stream at next_seq (L UPLOAD_STATUS says where) or aborts.
 *
 * A lost ack costs nothing: acks are cumulative, and a QUERY frame asks for
 * one. A duplicate sector is recognised by its number, dropped, and answered.
 *
 * FRAMES ARE ONLY EVER SENT INTO AN OPEN STREAM. Once END has been accepted
 * the next byte the device reads is a command, so after END the host sends
 * nothing but commands -- no QUERY -- and waits for DONE or CLOSED. A host
 * that has lost track before that sends CLOSE: the device answers CLOSED
 * (reason HOST) with next_seq, and the host is back on known ground.
 *
 * ---- WHO MAY CALL WHAT -------------------------------------------------------
 *
 * Two parties, and each function says which it belongs to:
 *
 *   RECEIVER  st_fu_rx_*      the USB receive path. Fills slots.
 *   SERVICE   everything else the thread that owns the eMMC. Empties them.
 *
 * THE CALLER GUARANTEES THEY NEVER RUN AT THE SAME TIME. This file contains
 * no lock and no atomic: in the firmware the receiver is a cooperative
 * work-queue thread the service thread cannot preempt, and the service
 * thread takes the scheduler lock around each of its (short) calls so that
 * it is not preempted by the receiver in the middle of one. The slow part --
 * the eMMC -- happens BETWEEN service calls, on slots the receiver has
 * already handed over and does not touch again until they are released.
 *
 * PURE: no I/O, no clock, no globals. tests/test_fast_upload.c links it
 * against a model host and a model card.
 */
#ifndef STEMTAPE_PLAYER_ST_FASTUP_H_
#define STEMTAPE_PLAYER_ST_FASTUP_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "st_v11_format.h"

#define ST_FU_PROTO_VERSION 1u

#define ST_FU_MAGIC0  0xA6u
#define ST_FU_MAGIC1  0x59u
#define ST_FU_ACK_TAG 0xA7u

#define ST_FU_HDR_BYTES   16u
#define ST_FU_ACK_BYTES   12u
#define ST_FU_FRAME_BYTES (ST_FU_HDR_BYTES + ST11_SECTOR_BYTES)   /* 8208 */

#define ST_FU_OFF_MAGIC0 0u
#define ST_FU_OFF_MAGIC1 1u
#define ST_FU_OFF_TYPE   2u
#define ST_FU_OFF_FLAGS  3u
#define ST_FU_OFF_SEQ    4u
#define ST_FU_OFF_CRC    8u
#define ST_FU_OFF_HCRC   12u

#define ST_FU_ACK_OFF_TAG    0u
#define ST_FU_ACK_OFF_STATUS 1u
#define ST_FU_ACK_OFF_REASON 2u
#define ST_FU_ACK_OFF_FREE   3u
#define ST_FU_ACK_OFF_NEXT   4u
#define ST_FU_ACK_OFF_CRC    8u

#define ST_FU_TYPE_DATA  1u
#define ST_FU_TYPE_END   2u
#define ST_FU_TYPE_QUERY 3u
#define ST_FU_TYPE_CLOSE 4u

/*
 * THE WINDOW AND THE BURST.
 *
 * ST_FU_SLOTS is how many sectors can be in the device at once -- received,
 * or being written, or being read back. ST_FU_BURST_MAX is the most that go
 * to the card in one multi-block command. Two bursts' worth of slots, so
 * that while one burst is on the card there is room to receive the next:
 * with fewer the USB side would have to stop and wait for the card, which is
 * the stop-and-wait this file exists to remove.
 *
 * A burst is contiguous in memory as well as on the card, and slot is
 * seq % ST_FU_SLOTS, so a burst may not cross the end of the buffer. SLOTS a
 * multiple of BURST_MAX keeps every full burst whole.
 *
 * Why not more: the buffer is the loop-pin pool, which transfer mode already
 * vacates (main.c, xfer_scratch()'s own note) and is eight sectors long. Its
 * last sector stays the command scratch. Six of the other seven is the
 * largest multiple of three.
 */
#define ST_FU_SLOTS     6u
#define ST_FU_BURST_MAX 3u
#define ST_FU_BUF_BYTES (ST_FU_SLOTS * ST11_SECTOR_BYTES)

/* The line has to be this quiet before a closed stream is command mode
 * again. Whatever the host had in flight when it was told to stop has
 * arrived long before. */
#define ST_FU_DRAIN_QUIET_MS 250u
/* A frame that has started arrives whole within this, or the stream closes. */
#define ST_FU_FRAME_STALL_MS 3000u
/* Between frames, with nothing waiting on the card, the host has this long
 * to send the next one. */
#define ST_FU_IDLE_MS 10000u
/* A duplicate or QUERY is answered at most this often. */
#define ST_FU_REACK_MS 50u
/* While waiting for a resend, the request is repeated this often in case
 * the ack that carried it was the thing that was lost. */
#define ST_FU_RESEND_REPEAT_MS 500u
/* A storage failure is retried by asking the host again this many times in
 * a row for the same sector before the stream closes on it. */
#define ST_FU_STORAGE_TRIES 4u

typedef enum {
	ST_FU_ACK_PROGRESS = 0,
	ST_FU_ACK_DONE     = 1,
	ST_FU_ACK_RESEND   = 2,
	ST_FU_ACK_CLOSED   = 3,
} st_fu_ack_status_t;

typedef enum {
	ST_FU_WHY_NONE         = 0,
	ST_FU_WHY_PAYLOAD_CRC  = 1,  /* a sector arrived damaged                     */
	ST_FU_WHY_WRITE        = 2,  /* the card refused or timed out a program      */
	ST_FU_WHY_READBACK     = 3,  /* the card could not be read back              */
	ST_FU_WHY_VERIFY       = 4,  /* what was read back is not what was sent      */
	ST_FU_WHY_FRAMING      = 5,  /* a header failed its magic, type or CRC       */
	ST_FU_WHY_BOUNDS       = 6,  /* a sector past the end of the reserved extent */
	ST_FU_WHY_STALL        = 7,  /* the host stopped part-way, or went quiet     */
	ST_FU_WHY_STORAGE_GAVE_UP = 8, /* the same sector failed ST_FU_STORAGE_TRIES times */
	ST_FU_WHY_END_SHORT    = 9,  /* END named a count that is not what arrived   */
	ST_FU_WHY_SEQUENCE     = 10, /* a sector arrived that is neither the one
				      * wanted nor one already held               */
	ST_FU_WHY_HOST         = 11, /* the host sent CLOSE                          */
} st_fu_reason_t;

typedef enum {
	ST_FU_RX_OFF = 0,     /* no stream: bytes are commands, not ours        */
	ST_FU_RX_HDR,         /* collecting a 16-byte header                    */
	ST_FU_RX_PAYLOAD,     /* a sector, straight into its slot               */
	ST_FU_RX_SKIP,        /* a sector nobody wants: read and dropped        */
	ST_FU_RX_WAIT_SLOT,   /* a wanted sector and nowhere to put it: no byte
			       * is taken until the service frees a slot        */
	ST_FU_RX_ENDED,       /* END accepted: the stream's bytes are over      */
	ST_FU_RX_DRAIN,       /* closed: everything is dropped until it is quiet */
} st_fu_rx_state_t;

typedef struct {
	/* ---- set at open, read by both ---------------------------------- */
	uint8_t *buf;               /* ST_FU_BUF_BYTES, lent by the caller   */
	uint32_t total;             /* sectors in the extent                 */

	/* ---- the receiver's ------------------------------------------------ */
	uint8_t  rx_state;          /* st_fu_rx_state_t                      */
	uint8_t  hdr[ST_FU_HDR_BYTES];
	uint8_t  hdr_have;
	uint32_t rx_next;           /* the next sector the receiver will take:
				     * every seq in [done, rx_next) is in its
				     * slot with a good payload CRC            */
	uint32_t cur_seq;           /* the frame in flight                   */
	uint32_t cur_crc;           /* its declared payload CRC              */
	uint32_t run_crc;           /* ...and the CRC of what has arrived    */
	uint32_t pay_have;          /* payload bytes of it so far            */
	uint32_t slot_crc[ST_FU_SLOTS];
	uint32_t last_rx_ms;        /* when a byte last arrived              */
	uint32_t end_seq;           /* END's count, once accepted            */
	bool     gap;               /* a wanted sector was refused or damaged:
				     * later ones are dropped until it returns */
	bool     rx_parked;         /* it stopped for want of a slot and has
				     * not been told to go on                  */
	/* things the receiver saw and the service has to answer */
	uint8_t  ev_resend_why;     /* a RESEND is owed for this reason      */
	uint8_t  ev_close_why;      /* a CLOSED is owed for this reason      */
	bool     ev_reack;          /* a duplicate or QUERY: say where we are */

	/* ---- the service's -------------------------------------------------- */
	uint32_t done;              /* every sector below this is verified   */
	uint32_t taken;             /* sectors handed to the caller, not yet
				     * released (0 or a burst)                */
	uint32_t last_ack_ms;
	uint32_t resend_ms;         /* when RESEND was last said             */
	uint32_t fail_seq;          /* the sector storage last failed on     */
	uint8_t  fail_count;        /* ...and how many times in a row        */
	uint8_t  resend_why;        /* non-zero while a resend is awaited    */
	bool     ack_owed;          /* progress since the last ack           */
	bool     done_said;         /* DONE has been issued                  */
	bool     closed_said;       /* CLOSED has been issued                */

	/* ---- counters, for the diagnostics ---------------------------------- */
	uint32_t n_frames;          /* DATA frames accepted into a slot      */
	uint32_t n_dropped;         /* DATA frames read and dropped          */
	uint32_t n_resends;         /* RESENDs asked for                     */
	uint32_t n_waits;           /* times the receiver had no slot        */
} st_fu_t;

/* What the service should say to the host, if anything. */
typedef struct {
	bool    send;
	uint8_t status;             /* st_fu_ack_status_t */
	uint8_t reason;             /* st_fu_reason_t     */
} st_fu_say_t;

/* ---- framing (both ends; the tests' host uses them too) ------------------ */

void st_fu_build_header(uint8_t out[ST_FU_HDR_BYTES], uint8_t type, uint32_t seq,
			uint32_t payload_crc);
void st_fu_build_ack(uint8_t out[ST_FU_ACK_BYTES], uint8_t status, uint8_t reason,
		     uint8_t free_slots, uint32_t next_seq);
/* True iff `in` is an intact ack; fields are then filled. */
bool st_fu_parse_ack(const uint8_t in[ST_FU_ACK_BYTES], uint8_t *status, uint8_t *reason,
		     uint8_t *free_slots, uint32_t *next_seq);

/* ---- SERVICE ---------------------------------------------------------------- */

/* Closed, taking no bytes. Safe on a zeroed or a used object. */
void st_fu_reset(st_fu_t *f);

/* Opens a stream for an upload whose next sector is `first_seq`, of `total`.
 * `buf` is ST_FU_BUF_BYTES the caller owns for as long as the stream is
 * open. False (and still closed) if the arguments make no stream. */
bool st_fu_open(st_fu_t *f, uint8_t *buf, uint32_t first_seq, uint32_t total, uint32_t now_ms);

/* Is a stream in any state other than OFF? While true, the transport's
 * bytes are this file's (or, in ENDED, are commands again -- see
 * st_fu_rx_wants_bytes()). */
bool st_fu_active(const st_fu_t *f);

/* A run of received sectors ready for the card: `*seq` the first, `*data`
 * its bytes, the return value how many (0: nothing ready), at most
 * ST_FU_BURST_MAX, contiguous at `*data` and in the song. They are the
 * caller's until st_fu_release(). Not while a previous take is outstanding. */
uint32_t st_fu_take(st_fu_t *f, uint32_t *seq, uint8_t **data);

/* The CRC-32 the read-back of taken sector `i` (0-based within the take)
 * must have. */
uint32_t st_fu_expect_crc(const st_fu_t *f, uint32_t i);

/* The take is finished. `ok` of its sectors, from the first, are on flash,
 * read back, matched and hashed; they are verified and their slots free.
 * If ok is less than was taken, `why` says what failed: the rest of the
 * take AND everything received after it is thrown away and asked for again
 * -- or, the ST_FU_STORAGE_TRIES'th time for the same sector, the stream
 * closes. */
void st_fu_release(st_fu_t *f, uint32_t ok, uint8_t why, uint32_t now_ms);

/* Once per service pass. Timeouts, and what to tell the host. */
void st_fu_poll(st_fu_t *f, uint32_t now_ms, st_fu_say_t *say);

/* Slots a compliant host could still fill, for the ack. */
uint8_t st_fu_free_slots(const st_fu_t *f);

/* Closes the stream from the service's side (the upload was aborted, the
 * transfer session is ending). Nothing is said to the host. */
void st_fu_close(st_fu_t *f);

/* ---- RECEIVER --------------------------------------------------------------- */

/* Where the next bytes go. Returns how many are wanted at most (0: take
 * none -- see st_fu_rx_wants_bytes()); `*dst` is where to put them, or NULL
 * to read them into anything and throw them away. */
size_t st_fu_rx_want(const st_fu_t *f, uint8_t **dst);

/* `n` bytes arrived where st_fu_rx_want() said (`p`: where they are -- the
 * slot, or the caller's own scratch for a header or dropped bytes). */
void st_fu_rx_got(st_fu_t *f, const uint8_t *p, size_t n, uint32_t now_ms);

/* True while the stream owns the transport's bytes. False in OFF and in
 * ENDED: bytes are then commands. In WAIT_SLOT it is true and
 * st_fu_rx_want() is 0: the bytes are ours and must stay where they are. */
bool st_fu_rx_wants_bytes(const st_fu_t *f);

/* True in WAIT_SLOT: the receiver has stopped and the service must wake it
 * (st_fu_rx_resume()) once a slot is free. */
bool st_fu_rx_blocked(const st_fu_t *f);

/* SERVICE, after a release: if the receiver was waiting for a slot that is
 * now free, it may go on. True if it should be woken. */
bool st_fu_rx_resume(st_fu_t *f);

/* How many more bytes the host is CERTAIN to send without stopping: the rest
 * of the frame in flight. 0 between frames. This is what lets the USB side
 * ask for a large transfer without ever waiting on bytes that are not
 * coming. */
uint32_t st_fu_rx_expect(const st_fu_t *f);

#endif /* STEMTAPE_PLAYER_ST_FASTUP_H_ */
