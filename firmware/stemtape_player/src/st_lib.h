/*
 * st_lib.h -- the multi-song library: catalog, playlist, allocation and
 * the transactions that change them (st78).
 *
 * WHAT THIS IS
 *
 * A song on the eMMC is one contiguous extent of planar v1.3 audio, exactly
 * as it has been since v1.2: nothing in this file changes a byte of the PCM
 * format or how the streamer reads it. What is new is that there can be
 * more than one, and something has to say which extents are songs, in what
 * order, and which one is selected. That is the CATALOG.
 *
 *   - Up to ST_LIB_MAX_SONGS songs. Each has a 512-byte RECORD in a numbered
 *     SLOT, and a stable SONG ID the device assigns once and never reuses.
 *   - The PLAYLIST is an array of slot numbers in the catalog header. Its
 *     order is the order the songs play in. It says nothing about where the
 *     audio is, so rearranging it moves no audio.
 *   - FREE SPACE is whatever no committed record claims. It is computed, not
 *     stored, so there is no free list to corrupt and an upload that never
 *     committed leaves nothing behind to sweep up.
 *
 * WHY IT CANNOT BE TORN
 *
 * The catalog exists twice (copy A and copy B). A change is written into
 * the copy that is NOT current: every record first, each read back, then
 * the header -- one block, carrying a higher generation and the CRC-32 of
 * every record it lists. That single header write is the commit. Before it
 * lands the other copy is still the library, untouched; after it lands the
 * new one is. A header that is torn fails its own CRC; a record that is
 * torn fails the CRC the header holds for it; either way that copy is not a
 * candidate and the other one is read instead.
 *
 * The change is then MIRRORED into the other copy, one generation on, so
 * that at rest both describe the same library. That is what makes falling
 * back safe: space a delete or a replacement freed is only handed to an
 * upload once no copy a mount could choose still claims it.
 *
 * So: an interrupted upload, delete, replace or reorder leaves the library
 * exactly as it was, and an unverified song is never reachable because the
 * only thing that makes a song reachable is a header written after its
 * audio was hashed from read-back.
 *
 * WHERE IT LIVES
 *
 * Blocks 1..4095 of the eMMC are spare in every layout this device has had
 * (block 0..4 are the inherited Looper's metadata, 4096 upward is audio).
 * The catalog sits at 1 MiB, inside that range, so it cannot overlap a song
 * a v1.3 companion already uploaded -- which is what makes migration a
 * matter of writing a catalog that POINTS AT the existing extent.
 *
 * LEGACY MODE
 *
 * Until a companion asks for a library (st_lib_init()), nothing here writes.
 * The device mounts whatever the v1.3 A/B index describes as a library of
 * zero or one song, the old upload workflow keeps working byte for byte,
 * and an older firmware flashed back finds its storage as it left it.
 *
 * Pure C, no Zephyr: every byte of I/O goes through st_lib_io_t.
 */
#ifndef STEMTAPE_PLAYER_ST_LIB_H_
#define STEMTAPE_PLAYER_ST_LIB_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "st_ab_session.h"
#include "st_stcp.h"
#include "st_stix.h"
#include "st_v11_format.h"

/* ---- geometry --------------------------------------------------------- */

/* The practical ceiling on songs is whichever binds first: this, or the
 * eMMC. Each slot costs 12 bytes of RAM (st_lib_ext_t) plus one playlist
 * byte, and one block in each catalog copy. */
#define ST_LIB_MAX_SONGS    64u
#define ST_LIB_NO_SLOT      0xFFu

#define ST_LIB_BLOCK_BYTES  ST11_PHYSICAL_BLOCK_BYTES          /* 512 */
#define ST_LIB_AREA_BLOCK   2048u                              /* 1 MiB in */
#define ST_LIB_COPY_BLOCKS  (1u + ST_LIB_MAX_SONGS)            /* header + records */
#define ST_LIB_CAT_A_BLOCK  ST_LIB_AREA_BLOCK
#define ST_LIB_CAT_B_BLOCK  (ST_LIB_AREA_BLOCK + ST_LIB_COPY_BLOCKS)
#define ST_LIB_STATE_A_BLOCK (ST_LIB_AREA_BLOCK + 2u * ST_LIB_COPY_BLOCKS)
#define ST_LIB_STATE_B_BLOCK (ST_LIB_STATE_A_BLOCK + 1u)
#define ST_LIB_AREA_BLOCKS  (2u * ST_LIB_COPY_BLOCKS + 2u)
#define ST_LIB_AREA_END     (ST_LIB_AREA_BLOCK + ST_LIB_AREA_BLOCKS)

/* The catalog must stay inside the spare range: above the inherited
 * metadata, below the first block any song has ever been written to. */
_Static_assert(ST_LIB_AREA_BLOCK >= 16u, "catalog must clear the inherited metadata blocks");
_Static_assert(ST_LIB_AREA_END <= 4096u, "catalog must end below the song pool");

#define ST_LIB_HDR_MAGIC    0x434C5453u  /* 'S','T','L','C' little-endian */
#define ST_LIB_REC_MAGIC    0x47535453u  /* 'S','T','S','G' */
#define ST_LIB_STATE_MAGIC  0x4C535453u  /* 'S','T','S','L' */
#define ST_LIB_VERSION      1u

/* ---- catalog header block (512 bytes, little-endian) ------------------ */
#define ST_LIB_HDR_OFF_MAGIC       0u    /* u32 */
#define ST_LIB_HDR_OFF_VERSION     4u    /* u16 */
#define ST_LIB_HDR_OFF_MAX_SONGS   6u    /* u16 */
#define ST_LIB_HDR_OFF_GENERATION  8u    /* u32, >= 1 */
#define ST_LIB_HDR_OFF_NEXT_ID     12u   /* u32, >= 1; ids are never reused */
#define ST_LIB_HDR_OFF_COUNT       16u   /* u16 */
#define ST_LIB_HDR_OFF_RESERVED0   18u   /* u16, zero */
#define ST_LIB_HDR_OFF_POOL_START  20u   /* u32 */
#define ST_LIB_HDR_OFF_POOL_BLOCKS 24u   /* u32 */
#define ST_LIB_HDR_OFF_PLAYLIST    28u   /* u8 * 64: slot per position */
#define ST_LIB_HDR_OFF_REC_CRC     92u   /* u32 * 64: each used slot's DESCRIPTOR CRC (see write_copy()) */
#define ST_LIB_HDR_OFF_RESERVED1   348u  /* zero to 508 */
#define ST_LIB_HDR_OFF_CRC         508u  /* u32 over [0,508) */

/* ---- song descriptor: the 320 bytes that cross the wire -------------- */
#define ST_LIB_SONG_BYTES          320u
#define ST_LIB_TEXT_BYTES          96u
#define ST_LIB_CONTENT_ID_BYTES    16u
#define ST_LIB_SONG_OFF_ID         0u    /* u32 */
#define ST_LIB_SONG_OFF_START      4u    /* u32 */
#define ST_LIB_SONG_OFF_BLOCKS     8u    /* u32 */
#define ST_LIB_SONG_OFF_FRAMES     12u   /* u32 */
#define ST_LIB_SONG_OFF_SECTORS    16u   /* u32: groups per stem */
#define ST_LIB_SONG_OFF_RATE       20u   /* u32 */
#define ST_LIB_SONG_OFF_CHANNELS   24u   /* u16 */
#define ST_LIB_SONG_OFF_DEPTH      26u   /* u16 */
#define ST_LIB_SONG_OFF_BPM_Q8     28u   /* u32 */
#define ST_LIB_SONG_OFF_DOWNBEAT   32u   /* u32 */
#define ST_LIB_SONG_OFF_ORIG       36u   /* u32 * 4 */
#define ST_LIB_SONG_OFF_STEM_SUM   52u   /* u32 * 4, FNV-1a */
#define ST_LIB_SONG_OFF_SONG_SUM   68u   /* u32, FNV-1a over the 16-byte digest */
#define ST_LIB_SONG_OFF_FMT_MAJOR  72u   /* u16 */
#define ST_LIB_SONG_OFF_FMT_MINOR  74u   /* u16 */
#define ST_LIB_SONG_OFF_ADDED_GEN  76u   /* u32 */
#define ST_LIB_SONG_OFF_CONTENT_ID 80u   /* 16 bytes, opaque to the device */
#define ST_LIB_SONG_OFF_TITLE      96u   /* 96 bytes UTF-8, NUL padded */
#define ST_LIB_SONG_OFF_ARTIST     192u  /* 96 bytes UTF-8, NUL padded */
#define ST_LIB_SONG_OFF_RESERVED   288u  /* 28 bytes, zero */
#define ST_LIB_SONG_OFF_CRC        316u  /* u32 over [0,316) */

/* ---- song record block: 8-byte prefix + descriptor + block CRC ---------
 * The block CRC protects the prefix and the padding. It says nothing about
 * WHICH song this is -- a CRC across a descriptor and that descriptor's own
 * CRC is the same for every one -- so identity is the descriptor's CRC, and
 * that is what the catalog header records per slot. */
#define ST_LIB_REC_OFF_MAGIC       0u    /* u32 */
#define ST_LIB_REC_OFF_VERSION     4u    /* u16 */
#define ST_LIB_REC_OFF_SLOT        6u    /* u8 */
#define ST_LIB_REC_OFF_FLAGS       7u    /* u8, zero */
#define ST_LIB_REC_OFF_SONG        8u    /* 320 bytes */
#define ST_LIB_REC_OFF_CRC         508u  /* u32 over [0,508) */

/* ---- selection state block ------------------------------------------- */
#define ST_LIB_STATE_OFF_MAGIC     0u    /* u32 */
#define ST_LIB_STATE_OFF_SEQ       4u    /* u32 */
#define ST_LIB_STATE_OFF_SONG_ID   8u    /* u32 */
#define ST_LIB_STATE_OFF_CRC       12u   /* u32 over [0,12) */

/* ---- types ------------------------------------------------------------ */

typedef enum {
	ST_LIB_MODE_UNAVAILABLE = 0, /* no usable storage layout */
	ST_LIB_MODE_LEGACY      = 1, /* v1.3 A/B index: zero or one song, nothing migrated */
	ST_LIB_MODE_LIBRARY     = 2, /* a committed catalog */
	ST_LIB_MODE_CORRUPT     = 3, /* a catalog was here and no copy validates */
} st_lib_mode_t;

/* Also the wire status byte of every 'L' reply. Never renumber. */
typedef enum {
	ST_LIB_OK                = 0,
	ST_LIB_ERR_BAD_CRC       = 1,
	ST_LIB_ERR_BAD_LENGTH    = 2,
	ST_LIB_ERR_UNKNOWN_OP    = 3,
	ST_LIB_ERR_NOT_LIBRARY   = 4,  /* legacy storage: INIT first */
	ST_LIB_ERR_ALREADY_INIT  = 5,
	ST_LIB_ERR_CORRUPT       = 6,
	ST_LIB_ERR_NOT_FOUND     = 7,
	ST_LIB_ERR_FULL          = 8,  /* ST_LIB_MAX_SONGS reached */
	ST_LIB_ERR_NO_SPACE      = 9,  /* no free extent that large */
	ST_LIB_ERR_BUSY          = 10,
	ST_LIB_ERR_NO_UPLOAD     = 11,
	ST_LIB_ERR_INCOMPLETE    = 12, /* not every sector arrived */
	ST_LIB_ERR_VERIFY_FAILED = 13, /* audio on flash does not hash to the descriptor */
	ST_LIB_ERR_BAD_SONG      = 14, /* descriptor fails validation */
	ST_LIB_ERR_STALE         = 15, /* expect_generation did not match */
	ST_LIB_ERR_IO            = 16,
	ST_LIB_ERR_BAD_ORDER     = 17, /* not a permutation of the playlist */
	ST_LIB_ERR_UNAVAILABLE   = 18,
	ST_LIB_ERR_LEGACY_UNSAFE = 19, /* the legacy song cannot be adopted as it is */
	ST_LIB_ERR_BAD_ARG       = 20,
	ST_LIB_ERR_BAD_SEQ       = 21, /* st79: STREAM named a sector that is not the upload's next */
} st_lib_status_t;

typedef struct {
	uint32_t song_id;
	uint32_t start_block;
	uint32_t block_count;
	uint32_t frames;
	uint32_t sector_count;
	uint32_t sample_rate;
	uint16_t channels;
	uint16_t bit_depth;
	uint32_t bpm_q8;
	uint32_t downbeat_frame;
	uint32_t original_frames[ST11_STEM_COUNT];
	uint32_t stem_checksums[ST11_STEM_COUNT];
	uint32_t song_checksum;
	uint16_t format_major;
	uint16_t format_minor;
	uint32_t added_generation;
	uint8_t  content_id[ST_LIB_CONTENT_ID_BYTES];
	uint8_t  title[ST_LIB_TEXT_BYTES];
	uint8_t  artist[ST_LIB_TEXT_BYTES];
} st_lib_song_t;

/* One per slot, in RAM. blocks == 0 means the slot is free. */
typedef struct {
	uint32_t id;
	uint32_t start;
	uint32_t blocks;
} st_lib_ext_t;

typedef struct {
	uint8_t  mode;           /* st_lib_mode_t */
	uint8_t  active_copy;    /* 0 = A, 1 = B */
	uint8_t  song_count;
	uint8_t  sel_pos;        /* playlist position of the selected song */
	uint8_t  state_copy;     /* which state block holds the newest record */
	uint8_t  legacy_blank;   /* LEGACY only: the A/B index needs initialising */
	uint8_t  mirror_ok;      /* LIBRARY only: both copies describe this library */
	uint32_t generation;
	uint32_t next_song_id;
	uint32_t state_seq;
	uint32_t pool_start;
	uint32_t pool_blocks;
	uint32_t legacy_index_a; /* block numbers of the v1.3 index pair */
	uint32_t legacy_index_b;
	uint8_t  playlist[ST_LIB_MAX_SONGS];
	st_lib_ext_t ext[ST_LIB_MAX_SONGS];
} st_lib_t;

/* All I/O. read/write move n whole 512-byte blocks and return false on any
 * failure; kick is called between blocks of a long operation (the watchdog)
 * and may be NULL. */
typedef struct {
	bool (*read)(void *ctx, uint32_t block, uint8_t *buf, uint32_t n);
	bool (*write)(void *ctx, uint32_t block, const uint8_t *buf, uint32_t n);
	bool (*flush)(void *ctx);
	void (*kick)(void *ctx);
	void *ctx;
} st_lib_io_t;

/* Every function that takes `work` needs this much scratch. It holds no
 * state between calls. */
#define ST_LIB_WORK_BYTES (3u * ST_LIB_BLOCK_BYTES)

typedef struct {
	bool     open;
	uint32_t replace_id; /* 0 = a new song */
	uint32_t start;
	uint32_t blocks;
	st_song_acc_t acc;
} st_lib_upload_t;

typedef struct {
	uint32_t total_blocks;
	uint32_t used_blocks;
	uint32_t free_blocks;
	uint32_t largest_free_blocks;
} st_lib_space_t;

/* ---- descriptor ------------------------------------------------------- */

void st_lib_song_serialize(const st_lib_song_t *s, uint8_t out[ST_LIB_SONG_BYTES]);
/* false if the descriptor's own CRC does not match. */
bool st_lib_song_deserialize(const uint8_t in[ST_LIB_SONG_BYTES], st_lib_song_t *out);
/* Is this a song this firmware can play from this pool? Geometry, format,
 * alignment, bounds and the checksum-of-checksums. */
bool st_lib_song_check(const st_lib_song_t *s, uint32_t pool_start, uint32_t pool_blocks);
void st_lib_song_from_stix(const st_stix_record_t *r, st_lib_song_t *out);

/* ---- mount ------------------------------------------------------------ */

/* Reads whatever is on the device and decides the mode. Never writes.
 * `layout` is the boot-computed v1.3 layout; the pool is its two song
 * regions taken as one. */
void st_lib_mount(st_lib_t *lib, const st_lib_io_t *io, uint8_t *work,
		  const st11_region_layout_t *layout);

/* ---- queries ---------------------------------------------------------- */

void st_lib_space(const st_lib_t *lib, st_lib_space_t *out);
/* Playlist position of a song id, or -1. */
int st_lib_pos_of_id(const st_lib_t *lib, uint32_t song_id);
/* Song id at a playlist position, or 0. */
uint32_t st_lib_id_at(const st_lib_t *lib, uint32_t pos);
uint32_t st_lib_selected_id(const st_lib_t *lib);
/* Reads and re-validates the record at a playlist position. LEGACY mode
 * reads the A/B index instead. */
st_lib_status_t st_lib_get_song(const st_lib_t *lib, const st_lib_io_t *io, uint8_t *work,
				uint32_t pos, st_lib_song_t *out);
/* Best fit: the smallest free extent that holds `blocks`, lowest address
 * on a tie. */
bool st_lib_alloc(const st_lib_t *lib, uint32_t blocks, uint32_t *start);

/* ---- transactions ----------------------------------------------------- */

#define ST_LIB_INIT_ADOPT_LEGACY 0x01u /* keep the v1.3 song, as song id 1 */
#define ST_LIB_INIT_FORCE        0x02u /* allow re-initialising a CORRUPT or existing library */

st_lib_status_t st_lib_init(st_lib_t *lib, const st_lib_io_t *io, uint8_t *work, uint32_t flags);
/* Brings the other catalog copy up to date. A no-op when it already is. */
st_lib_status_t st_lib_mirror(st_lib_t *lib, const st_lib_io_t *io, uint8_t *work);
st_lib_status_t st_lib_delete(st_lib_t *lib, const st_lib_io_t *io, uint8_t *work,
			      uint32_t song_id);
/* `ids_le`: n song ids, 4 bytes each, little-endian -- as they arrive on
 * the wire. Must be a permutation of the playlist. */
st_lib_status_t st_lib_reorder(st_lib_t *lib, const st_lib_io_t *io, uint8_t *work,
			       const uint8_t *ids_le, uint32_t n);
/* Records the selection. With `persist` it is written to the state block
 * (LIBRARY mode only; LEGACY never writes). */
st_lib_status_t st_lib_select(st_lib_t *lib, const st_lib_io_t *io, uint8_t *work,
			      uint32_t pos, bool persist);

/* ---- upload ----------------------------------------------------------- */

/* Opens an upload and allocates its extent. Completes the catalog mirror
 * first if the last transaction left it undone (the only write it makes). */
st_lib_status_t st_lib_upload_begin(st_lib_t *lib, st_lib_upload_t *up, const st_lib_io_t *io,
				    uint8_t *work, uint32_t block_count, uint32_t replace_id);
/* May these n blocks be written by the open upload? */
bool st_lib_upload_allows(const st_lib_upload_t *up, uint32_t block, uint32_t n);
/* Feed one read-back sector, in order. */
void st_lib_upload_sector(st_lib_upload_t *up, uint32_t seq,
			  const uint8_t sector[ST11_SECTOR_BYTES]);
void st_lib_upload_abort(st_lib_upload_t *up);
/* Verifies what was accumulated against `song`, then commits it. `position`
 * is where a NEW song goes (>= song_count appends); a replacement keeps its
 * place and its id. On success *song is the record as stored. */
st_lib_status_t st_lib_upload_commit(st_lib_t *lib, st_lib_upload_t *up, const st_lib_io_t *io,
				     uint8_t *work, st_lib_song_t *song, uint32_t position);

/* Is this block inside the catalog area? (The write adapter's bound.) */
static inline bool st_lib_is_catalog_block(uint32_t block, uint32_t n)
{
	return n > 0u && block >= ST_LIB_AREA_BLOCK && n <= ST_LIB_AREA_BLOCKS &&
	       block - ST_LIB_AREA_BLOCK <= ST_LIB_AREA_BLOCKS - n;
}

#endif /* STEMTAPE_PLAYER_ST_LIB_H_ */
