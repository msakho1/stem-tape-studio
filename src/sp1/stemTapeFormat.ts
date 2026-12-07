/**
 * Stem Tape storage format v1.1 — THE single source of numeric offsets.
 *
 * Layered on top of the unchanged Tape Looper transport (512-byte physical
 * blocks, SP1XFER! + P/R/W/F/X). Nothing in this file changes the inherited
 * command encoding, response parsing or framing; it only defines what the
 * companion places INSIDE those 512-byte blocks.
 *
 * v1.1 replaces the unsafe single-index layout of v1.0 with true A/B storage:
 *
 *   song slot A   |  song slot B      two independent song-data regions
 *   index slot A  |  index slot B     two independent STIX v2 index regions
 *
 * A replacement upload always writes the INACTIVE song slot and the INACTIVE
 * index slot; the active pair is never touched. At every interruption point
 * either the previous generation or the new generation is a complete, valid,
 * CRC-checked record, so the library can never require reinitialization
 * because of an interrupted upload.
 *
 * All multi-byte fields in this file are LITTLE-ENDIAN.
 *
 * Provenance note (honest): the repository documents the 8 KB page grouping and
 * the Tape Looper index (firmware/src/main.c `struct meta_blk`, mirrored in
 * firmware/web/index.html). The STCP capability structure, the STIX v2 index
 * and the A/B layout below are the companion's own contract and are NOT
 * implemented by any firmware in this repository.
 */

/* ---------- transport / sector geometry (unchanged from v1.0) ---------- */

export const PHYSICAL_BLOCK_BYTES = 512;
export const BLOCKS_PER_SECTOR = 16;
export const SECTOR_BYTES = PHYSICAL_BLOCK_BYTES * BLOCKS_PER_SECTOR; // 8192
/** Every A/B region start and length is expressed in whole 512-byte blocks. */
export const REQUIRED_ALIGNMENT = PHYSICAL_BLOCK_BYTES;

/** Audio format — fixed by the Stem Tape v1.3 contract. */
export const STEM_COUNT = 4;
export const CHANNELS = 2;
/** v1.3 stores signed 16-bit LE samples. */
export const PCM_BIT_DEPTH = 16;
export const BYTES_PER_SAMPLE = PCM_BIT_DEPTH / 8; // 2
export const SAMPLE_RATE = 48000;

/* ---------- frozen v1.1 mixed-frame geometry (audit only) ---------- */

export const PCM_BIT_DEPTH_V11 = 24;
export const BYTES_PER_SAMPLE_V11 = 3;
/** One v1.1 frame carried all four stems, both channels: 4*2*3 = 24 bytes. */
export const BYTES_PER_FRAME_V11 = STEM_COUNT * CHANNELS * BYTES_PER_SAMPLE_V11;
/** Sector header: reserved timing / tempo / LED bytes, then the frame payload. */
export const SECTOR_HEADER_BYTES = 32;
export const SECTOR_PAYLOAD_BYTES = SECTOR_BYTES - SECTOR_HEADER_BYTES; // 8160
export const FRAMES_PER_SECTOR_V11 = SECTOR_PAYLOAD_BYTES / BYTES_PER_FRAME_V11; // 340
/** v1.2 planar groups held 340 frames of 24-bit stereo. */
export const FRAMES_PER_GROUP_V12 = 340;


/**
 * v1.1 mixed-sector magic. Retained ONLY so the frozen v1.1 handoff bundle can
 * still be decoded and audited; v1.2 song data never carries it.
 */
export const SECTOR_MAGIC = 0x53545343; // 'STSC'
export const SECTOR_OFF = {
  magic: 0,
  sectorIndex: 4,
  firstFrame: 8,
  frameCount: 12,
  bpmQ8: 16,
  downbeatFrame: 20,
  ledReserved: 24, // 4 reserved LED bytes owned by the firmware
  reserved: 28,
} as const;

/** Frozen v1.1 sector count (340 mixed frames per sector). Audit only. */
export function sectorsForFramesV11(frames: number): number {
  return Math.ceil(frames / FRAMES_PER_SECTOR_V11);
}

/* ---------- v1.3 planar stem groups ---------- */

/**
 * v1.3 stores each stem's whole timeline contiguously in its own quarter of
 * the song region. The addressable unit is a 2,048-byte GROUP = exactly four
 * 512-byte blocks = 510 frames of ONE stem:
 *
 *   0   u8    'P'
 *   1   u8    'L'
 *   2   u8    stem index 0..3
 *   3   u8    flags, must be 3 (the format version; 0 is reserved forever
 *             as "not this format")
 *   4   u32   groupIndex, little-endian
 *   8   2040  510 frames x 4 bytes (L,R signed 16-bit LE)
 *
 * 8 + 510*4 = 2048. Every v1.3 read is a group read, so the header makes a
 * group-only read self-validating.
 */
export const GROUP_BYTES = 2048;
export const GROUP_HEADER_BYTES = 8;
export const GROUP_PAYLOAD_BYTES = GROUP_BYTES - GROUP_HEADER_BYTES; // 2040
/** One stem, one frame: L,R signed 16-bit LE. */
export const BYTES_PER_STEM_FRAME = CHANNELS * BYTES_PER_SAMPLE; // 4
export const FRAMES_PER_GROUP = GROUP_PAYLOAD_BYTES / BYTES_PER_STEM_FRAME; // 510
export const BLOCKS_PER_GROUP = GROUP_BYTES / PHYSICAL_BLOCK_BYTES; // 4
export const GROUPS_PER_SECTOR = SECTOR_BYTES / GROUP_BYTES; // 4
/** v1.2 groups carried 6 bytes per frame. Audit only. */
export const BYTES_PER_STEM_FRAME_V12 = CHANNELS * BYTES_PER_SAMPLE_V11; // 6

export const GROUP_MAGIC_0 = 0x50; // 'P'
export const GROUP_MAGIC_1 = 0x4c; // 'L'
/** The group flags byte IS the format version and must be exactly 3. */
export const GROUP_FLAGS_V13 = 3;
export const GROUP_OFF = {
  magic0: 0,
  magic1: 1,
  stemIndex: 2,
  flags: 3,
  groupIndex: 4,
  payload: 8,
} as const;

/** Groups per stem: ceil(frames / 510). */
export function groupsForFrames(frames: number): number {
  return Math.ceil(frames / FRAMES_PER_GROUP);
}

/**
 * Logical 8 KiB sectors a song occupies. Four stems x groupsPerStem groups,
 * four groups per sector, so this equals groupsForFrames() exactly.
 */
export function sectorsForFrames(frames: number): number {
  return groupsForFrames(frames);
}


/** Absolute block address of one stem's group inside a song region. */
export function planarBlockOf(
  songStartBlock: number,
  stem: number,
  groupIndex: number,
  groupsPerStem: number,
): number {
  return songStartBlock + (stem * groupsPerStem + groupIndex) * BLOCKS_PER_GROUP;
}

/* ---------- versions ---------- */

export const PROTOCOL_MAJOR = 1;
/** v1.3 firmware speaks exactly protocol minor 3; older minors are refused. */
export const PROTOCOL_MINOR = 3;
export const FORMAT_MAJOR = 1;
/** 1.3 = A/B storage, PLANAR per-stem groups of 510 signed-16-bit frames.
 *  1.2 (planar 24-bit) and 1.1 (mixed 24-bit frames) are both refused, in
 *  both directions — neither fails safe by accident. */
export const FORMAT_MINOR = 3;
/** The v1.2 planar 24-bit layout. Refused; named only for diagnosis. */
export const FORMAT_MINOR_V12 = 2;
/** The v1.1 mixed-frame layout, kept only to audit the frozen v1.1 bundle. */
export const FORMAT_MINOR_V11 = 1;

/** STIX index record version. v1 (the unsafe array index) is refused. */
export const STIX_VERSION = 2;

/* ---------- capability reply ('Q' extension, tag "STCP") ---------- */

export const CMD_CAPS = 0x51; // 'Q'
export const CAPS_TAG = "STCP";
export const CAPS_BYTES = 96;
export const STEM_TAPE_FIRMWARE_ID = 0x53544657; // 'STFW'

export const CAPS_OFF = {
  firmwareId: 0, // u32
  protoMajor: 4, // u16
  protoMinor: 6, // u16
  formatMajor: 8, // u16
  formatMinor: 10, // u16
  flags: 12, // u32
  sampleRate: 16, // u32
  blockSize: 20, // u32
  sectorBytes: 24, // u32
  alignment: 28, // u32
  deviceBlocks: 32, // u32 — total addressable device capacity in blocks
  songAStart: 36, // u32
  songABlocks: 40, // u32
  songBStart: 44, // u32
  songBBlocks: 48, // u32
  indexAStart: 52, // u32
  indexABlocks: 56, // u32
  indexBStart: 60, // u32
  indexBBlocks: 64, // u32
  activeIndexSlot: 68, // u32 — 0=A, 1=B, 0xffffffff = none
  activeSongSlot: 72, // u32 — 0=A, 1=B, 0xffffffff = none
  activeGenerationLo: 76, // u32
  activeGenerationHi: 80, // u32
  stixVersion: 84, // u16
  reserved: 86, // 10 bytes, must be zero
} as const;

export const CAP_FLAG = {
  FOUR_STEMS: 1 << 0,
  STEREO: 1 << 1,
  RATE_48K: 1 << 2,
  /** Sample width the storage format carries — 16-bit in v1.3. */
  DEPTH_16: 1 << 3,
  INDEX_EXTENSION: 1 << 4,
  BPM_DOWNBEAT: 1 << 5,
  STAGING_COW: 1 << 6,
  EXPLICIT_INIT: 1 << 7,
  /** Two independently addressed song-data regions. */
  DUAL_SONG_SLOTS: 1 << 8,
  /** Two independently addressed STIX index regions. */
  DUAL_INDEX_SLOTS: 1 << 9,
  /** Active record chosen by generation number, not by a mutable pointer. */
  GENERATION_COMMIT: 1 << 10,
  /** Firmware guarantees an interrupted replacement leaves the old song valid. */
  CRASH_SAFE_REPLACE: 1 << 11,
  /** st78+: this firmware answers the song-library `L` verb. Never send `L` without it. */
  MULTI_SONG: 1 << 12,
  /** Informational; streaming also requires L INFO version 1. */
  FAST_UPLOAD: 1 << 13,
} as const;

export const REQUIRED_CAP_FLAGS =
  CAP_FLAG.FOUR_STEMS |
  CAP_FLAG.STEREO |
  CAP_FLAG.RATE_48K |
  CAP_FLAG.DEPTH_16 |
  CAP_FLAG.INDEX_EXTENSION |
  CAP_FLAG.BPM_DOWNBEAT |
  CAP_FLAG.EXPLICIT_INIT |
  CAP_FLAG.DUAL_SONG_SLOTS |
  CAP_FLAG.DUAL_INDEX_SLOTS |
  CAP_FLAG.GENERATION_COMMIT |
  CAP_FLAG.CRASH_SAFE_REPLACE;

/* ---------- STIX v2 index record ---------- */

export const INDEX_MAGIC = 0x53544958; // 'STIX' — validity magic, written LAST
/** One index record. Fits inside a single 512-byte block so the magic-last
 *  write is one atomic block write. */
export const INDEX_RECORD_BYTES = 256;
export const TEXT_BYTES = 60;

export const IX_OFF = {
  magic: 0, // u32 — 0 while uncommitted, 'STIX' once committed
  indexVersion: 4, // u16
  formatMajor: 6, // u16
  formatMinor: 8, // u16
  slotIdentity: 10, // u8 — 0=A, 1=B; must equal the region it was read from
  songSlot: 11, // u8 — 0=A, 1=B; the song-data region this index describes
  flags: 12, // u16 — bit0 SONG_PRESENT
  reserved0: 14, // u16
  generationLo: 16, // u32
  generationHi: 20, // u32
  songStartBlock: 24, // u32
  songBlockCount: 28, // u32
  frames: 32, // u32
  sectorCount: 36, // u32
  sampleRate: 40, // u32
  channels: 44, // u16
  bitDepth: 46, // u16
  bpmQ8: 48, // u32
  downbeatFrame: 52, // u32
  originalFrames: 56, // u32 * 4
  stemChecksums: 72, // u32 * 4
  songChecksum: 88, // u32
  title: 92, // 60 bytes, UTF-8, NUL-padded
  artist: 152, // 60 bytes, UTF-8, NUL-padded
  reserved1: 212, // 40 bytes, must be zero
  crc32: 252, // u32 — last field
} as const;

export const IX_FLAG = { SONG_PRESENT: 1 << 0 } as const;

/**
 * CRC coverage, stated explicitly so no implementation has to guess:
 *   crc32 = CRC-32(record[0 .. 252)) with record[0 .. 4) — the validity magic —
 *   NORMALIZED TO 0x00000000 during the calculation.
 * The CRC field itself (252..256) is excluded. Bytes beyond the 256-byte record
 * inside the index block are not covered and must be zero.
 */
export const CRC_RANGE = { from: 0, to: IX_OFF.crc32 } as const;
export const CRC_ZEROED = { from: IX_OFF.magic, to: IX_OFF.magic + 4 } as const;

/** Generation is an unsigned 64-bit counter (lo/hi u32 pair), compared purely
 *  numerically: strictly greater wins. It starts at 1 and increments by exactly
 *  one per commit, so at one commit per second it cannot wrap for >5e11 years.
 *  There is no modular/wrapping comparison. */
export const GENERATION_MAX = Number.MAX_SAFE_INTEGER;

/* ---------- A/B regions ---------- */

export type AbSlot = 0 | 1;
export const SLOT_A: AbSlot = 0;
export const SLOT_B: AbSlot = 1;
export const NO_SLOT = 0xffffffff;
export function otherSlot(s: AbSlot): AbSlot {
  return s === SLOT_A ? SLOT_B : SLOT_A;
}
export function slotName(s: AbSlot): "A" | "B" {
  return s === SLOT_A ? "A" : "B";
}

export interface BlockRegion {
  /** First physical 512-byte block, device-reported. */
  start: number;
  /** Length in whole 512-byte blocks, device-reported. */
  blocks: number;
}

export function regionEnd(r: BlockRegion): number {
  return r.start + r.blocks;
}

export function regionsOverlap(a: BlockRegion, b: BlockRegion): boolean {
  return a.start < regionEnd(b) && b.start < regionEnd(a);
}

/** Sectors a song region can hold (whole 8 KiB logical sectors only). */
export function sectorsInRegion(r: BlockRegion): number {
  return Math.floor(r.blocks / BLOCKS_PER_SECTOR);
}
