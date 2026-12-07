/*
 * st_lib_proto.h -- the 'L' verb: the companion's side of the multi-song
 * library (st78).
 *
 * One request, one reply, both framed and both CRC'd:
 *
 *   request   'L'  op  len_lo len_hi  payload[len]  crc32
 *   reply     'l'  op  status  len_lo len_hi  payload[len]  crc32
 *
 * The request CRC-32 covers op, the two length bytes and the payload; the
 * reply's covers op, status, the two length bytes and the payload. Every
 * integer is little-endian. len never exceeds ST_LIBP_MAX_PAYLOAD.
 *
 * The device is the authority. Nothing here lets a host say where a song
 * is, what its id is, or what generation the catalog is at: a host asks,
 * and the reply says. Operations that change the catalog take an
 * expect_generation (0 = do not check) so a host working from a stale view
 * is told so instead of being obeyed.
 *
 * Audio does not travel in this framing. BEGIN opens an upload and names
 * the extent; the sectors then go through the existing 'U' verified-sector
 * verb, unchanged, with dest_block = start_block + 16 * seq; COMMIT closes
 * it. See docs/stem-tape-library-protocol.md.
 *
 * st79: or, between BEGIN and COMMIT, STREAM switches the link to the fast
 * upload stream (st_fastup.h) until that stream ends. Same extent, same
 * verification, same COMMIT. See docs/stem-tape-fast-upload-st79.md.
 *
 * Pure C: this file decides and formats; main.c only moves the bytes.
 */
#ifndef STEMTAPE_PLAYER_ST_LIB_PROTO_H_
#define STEMTAPE_PLAYER_ST_LIB_PROTO_H_

#include <stdbool.h>
#include <stdint.h>

#include "st_fastup.h"
#include "st_lib.h"

#define ST_LIBP_CMD           0x4Cu  /* 'L' */
#define ST_LIBP_REPLY         0x6Cu  /* 'l' */
#define ST_LIBP_VERSION       1u
#define ST_LIBP_MAX_PAYLOAD   336u
#define ST_LIBP_REQ_HEAD      3u     /* op, len_lo, len_hi (after 'L') */
#define ST_LIBP_REPLY_HEAD    5u     /* 'l', op, status, len_lo, len_hi */
#define ST_LIBP_CRC_BYTES     4u
#define ST_LIBP_REPLY_MAX     (ST_LIBP_REPLY_HEAD + ST_LIBP_MAX_PAYLOAD + ST_LIBP_CRC_BYTES)

/* The capability bit in the 'Q' reply's STCP flags word that says this
 * firmware answers 'L'. Older companions test only the bits they know. */
#define ST11_CAP_MULTI_SONG   (1u << 12)
/* What 'Q' reports as the storage format minor once a catalog exists, so a
 * companion that only knows the v1.3 A/B workflow stays read-only. */
#define ST_LIBP_FORMAT_MINOR_LIBRARY 4u
/* st79: and the bit that says it answers L STREAM (0x0E) and L XSTATS
 * (0x0F). A companion that does not see it keeps using 'U'. */
#define ST11_CAP_FAST_UPLOAD  (1u << 13)

#define ST_LIBP_OP_INFO          0x01u
#define ST_LIBP_OP_LIST          0x02u
#define ST_LIBP_OP_GET           0x03u
#define ST_LIBP_OP_INIT          0x04u
#define ST_LIBP_OP_BEGIN         0x05u
#define ST_LIBP_OP_COMMIT        0x06u
#define ST_LIBP_OP_ABORT         0x07u
#define ST_LIBP_OP_DELETE        0x08u
#define ST_LIBP_OP_REORDER       0x09u
#define ST_LIBP_OP_SELECT        0x0Au
#define ST_LIBP_OP_UPLOAD_STATUS 0x0Bu
#define ST_LIBP_OP_VERIFY        0x0Cu
#define ST_LIBP_OP_STATS         0x0Du
#define ST_LIBP_OP_STREAM        0x0Eu  /* st79 */
#define ST_LIBP_OP_XSTATS        0x0Fu  /* st79 */

#define ST_LIBP_INFO_BYTES       64u
#define ST_LIBP_STATS_BYTES      40u
#define ST_LIBP_STREAM_REQ_BYTES   8u
#define ST_LIBP_STREAM_REPLY_BYTES 16u
#define ST_LIBP_XSTATS_WORDS     24u
#define ST_LIBP_XSTATS_BYTES     (4u * ST_LIBP_XSTATS_WORDS)

/* INFO's last four bytes (reserved and zero in st78). */
#define ST_LIBP_INFO_OFF_STREAM_VERSION 60u /* u8: ST_FU_PROTO_VERSION, 0 = no stream */
#define ST_LIBP_INFO_OFF_STREAM_WINDOW  61u /* u8: ST_FU_SLOTS */
#define ST_LIBP_INFO_OFF_STREAM_CHUNK   62u /* u16: largest USB receive transfer */

/* XSTATS "mode": how the sectors of this upload travelled. */
#define ST_LIBP_XMODE_NONE   0u
#define ST_LIBP_XMODE_SECTOR 1u   /* 'U', one at a time */
#define ST_LIBP_XMODE_STREAM 2u   /* the fast upload stream */
#define ST_LIBP_VERIFY_MAX_SECTORS 64u

#define ST_LIBP_VERIFY_RUNNING   0u
#define ST_LIBP_VERIFY_PASSED    1u
#define ST_LIBP_VERIFY_FAILED    2u

/* Sustained-transfer diagnostics for the upload in progress (or the last
 * one). main.c's 'U' handler fills them; BEGIN zeroes them. */
typedef struct {
	uint32_t sectors_ok;     /* sectors accepted, not counting retries */
	uint32_t retries;        /* sectors accepted a second time */
	uint32_t errors;         /* sectors refused */
	uint32_t elapsed_ms;     /* first sector's header to the last reply */
	uint32_t rx_ms;          /* receiving payloads */
	uint32_t write_ms;       /* eMMC programming */
	uint32_t verify_ms;      /* read-back, CRC and hash */
	uint32_t max_sector_ms;  /* the slowest single sector, end to end */
} st_lib_xfer_stats_t;

/*
 * st79: WHERE AN UPLOAD'S TIME WENT, measured by the device.
 *
 * Every field is this upload's, zeroed by BEGIN, and stays readable after
 * COMMIT until the next BEGIN. The *_us fields are wall time on the thread
 * that did the work, taken from the core's cycle counter: they include
 * whatever preempted that thread, which is the point -- they add up to where
 * the upload's time went, not to what each step would cost alone.
 *
 * L XSTATS returns them in this order, then two rates it derives. main.c
 * fills them; this file only formats.
 */
typedef struct {
	uint32_t mode;           /* ST_LIBP_XMODE_*                                   */
	uint32_t sectors;        /* sectors verified through the stream               */
	uint32_t bursts;         /* multi-block programs issued                       */
	uint32_t resends;        /* times the device asked for a sector again         */
	uint32_t dropped;        /* frames received and thrown away                   */
	uint32_t rx_waits;       /* times the receiver had no free slot               */
	uint32_t rx_calls;       /* receive passes that took bytes                    */
	uint32_t rx_bytes;       /* bytes they took                                   */
	uint32_t rx_us;          /* time inside them: copying and the arrival CRC     */
	uint32_t write_us;       /* eMMC programming                                  */
	uint32_t read_us;        /* eMMC read-back                                    */
	uint32_t crc_us;         /* CRC-32 of what was read back                      */
	uint32_t hash_us;        /* the four stem checksums                           */
	uint32_t ack_us;         /* building and sending acknowledgements             */
	uint32_t idle_us;        /* stream open, nothing received to write            */
	uint32_t stream_ms;      /* STREAM answered -> its DONE or CLOSED, summed     */
	uint32_t burst_max_us;   /* the slowest program + read-back + check           */
	uint32_t commit_ms;      /* the COMMIT command, request to reply              */
	uint32_t total_ms;       /* BEGIN answered -> COMMIT answered                 */
	uint32_t rx_chunk;       /* the USB receive transfer size in force            */
	uint32_t write_retries;  /* programs repeated before asking the host          */
	uint32_t blocks;         /* the upload's size, 512-byte blocks                */
} st_lib_fast_stats_t;

typedef struct {
	uint32_t song_id;        /* 0 = no verify in progress */
	uint32_t start;
	uint32_t sectors;
	uint32_t frames;
	uint32_t sums[ST11_STEM_COUNT];
	uint8_t  state;          /* ST_LIBP_VERIFY_* */
	st_song_acc_t acc;
} st_lib_verify_t;

typedef struct {
	st_lib_t *lib;
	st_lib_upload_t *up;
	st_lib_verify_t *verify;
	st_lib_xfer_stats_t *stats;
	const st_lib_io_t *io;
	uint8_t *work;            /* >= ST11_SECTOR_BYTES */
	uint32_t device_blocks;
	const char *build_tag;
	bool changed;             /* out: reload the selected song on exit */
	/* ---- st79: the fast upload stream. All NULL/0 = this build has none,
	 * and STREAM and XSTATS answer UNKNOWN_OP. ------------------------- */
	st_fu_t *fu;
	uint8_t *fu_buf;          /* ST_FU_BUF_BYTES, free for the whole stream */
	st_lib_fast_stats_t *fstats;
	uint32_t now_ms;
	uint16_t rx_chunk_max;    /* largest USB receive transfer the link can use */
	uint16_t rx_chunk;        /* out: the one STREAM settled on */
	bool stream_opened;       /* out: a stream is open; the next bytes are frames */
} st_lib_proto_t;

/* CRC of a request as it travels (op, len, payload). */
uint32_t st_libp_request_crc(uint8_t op, const uint8_t *payload, uint32_t len);
/* Builds a whole reply frame into out[ST_LIBP_REPLY_MAX]; returns its size. */
uint32_t st_libp_build_reply(uint8_t op, uint8_t status, const uint8_t *payload, uint32_t len,
			     uint8_t *out);

/* Executes one request. `resp` must hold ST_LIBP_MAX_PAYLOAD bytes; on
 * return *resp_len is the reply payload length (0 on most errors). */
st_lib_status_t st_lib_proto_handle(st_lib_proto_t *p, uint8_t op, const uint8_t *req,
				    uint32_t req_len, uint8_t *resp, uint32_t *resp_len);

/* The two things main.c's write adapters ask. */

/* May the library's own metadata path write this block? The catalog area,
 * or the two v1.3 index blocks -- and those only with zeros, which is the
 * one thing migration ever writes there. */
bool st_lib_meta_write_allowed(const st_lib_t *lib, uint32_t block, const uint8_t *data);

#endif /* STEMTAPE_PLAYER_ST_LIB_PROTO_H_ */
