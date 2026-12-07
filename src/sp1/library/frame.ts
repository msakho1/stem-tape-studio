/**
 * Song-library `L` verb (firmware st78+, library protocol v1) — pure framing,
 * payload codecs and the 320-byte song descriptor. No I/O here.
 *
 * Source of truth: "STEM TAPE — Song Library USB Protocol (the `L` verb)".
 * All integers little-endian. CRC-32 is the one in ../crc32.ts.
 */

import { crc32 } from "../crc32";

export const L_CMD = 0x4c; // 'L'
export const L_REPLY = 0x6c; // 'l'
export const L_FRAMING_LOST = 0x45; // 'E'
export const L_MAX_PAYLOAD = 336;
export const LIB_PROTO_VERSION = 1;
export const MAX_SONGS = 64;
export const DESCRIPTOR_BYTES = 320;
export const DESC_TEXT_BYTES = 96;
export const APPEND_POSITION = 0xffff;
export const NO_SELECTION = 0xffff;

export const OP = {
  INFO: 0x01,
  LIST: 0x02,
  GET: 0x03,
  INIT: 0x04,
  BEGIN: 0x05,
  COMMIT: 0x06,
  ABORT: 0x07,
  DELETE: 0x08,
  REORDER: 0x09,
  SELECT: 0x0a,
  UPLOAD_STATUS: 0x0b,
  VERIFY: 0x0c,
  STATS: 0x0d,
  STREAM: 0x0e,
  XSTATS: 0x0f,
} as const;
export type LibOp = (typeof OP)[keyof typeof OP];

/** Permanent wire numbers (§5). */
export const LSTATUS = {
  OK: 0,
  BAD_CRC: 1,
  BAD_LENGTH: 2,
  UNKNOWN_OP: 3,
  NOT_LIBRARY: 4,
  ALREADY_INIT: 5,
  CORRUPT: 6,
  NOT_FOUND: 7,
  FULL: 8,
  NO_SPACE: 9,
  BUSY: 10,
  NO_UPLOAD: 11,
  INCOMPLETE: 12,
  VERIFY_FAILED: 13,
  BAD_SONG: 14,
  STALE: 15,
  IO: 16,
  BAD_ORDER: 17,
  UNAVAILABLE: 18,
  LEGACY_UNSAFE: 19,
  BAD_ARG: 20,
  BAD_SEQ: 21,
} as const;
export const LSTATUS_NAME: Record<number, string> = Object.fromEntries(
  Object.entries(LSTATUS).map(([k, v]) => [v, k]),
);

export const LIB_MODE = { UNAVAILABLE: 0, LEGACY: 1, LIBRARY: 2, CORRUPT: 3 } as const;
export type LibMode = 0 | 1 | 2 | 3;

export const INIT_FLAG = { ADOPT_LEGACY: 0x01, FORCE: 0x02 } as const;

/** Host-side reply timeouts (§3 / §4.4). */
export function timeoutFor(op: number): number {
  switch (op) {
    case OP.BEGIN:
    case OP.COMMIT:
    case OP.DELETE:
    case OP.REORDER:
    case OP.INIT:
      return 15_000;
    case OP.VERIFY:
      return 10_000;
    default:
      return 2_000;
  }
}

export const MUTATING_OPS = new Set<number>([OP.INIT, OP.BEGIN, OP.COMMIT, OP.DELETE, OP.REORDER]);

/* ---------- byte helpers ---------- */

export function g16(a: Uint8Array, o: number): number {
  return a[o]! | (a[o + 1]! << 8);
}
export function g32(a: Uint8Array, o: number): number {
  return ((a[o]! | (a[o + 1]! << 8) | (a[o + 2]! << 16)) >>> 0) + a[o + 3]! * 0x1000000;
}
export function p16(a: Uint8Array, o: number, v: number): void {
  a[o] = v & 255;
  a[o + 1] = (v >>> 8) & 255;
}
export function p32(a: Uint8Array, o: number, v: number): void {
  a[o] = v & 255;
  a[o + 1] = (v >>> 8) & 255;
  a[o + 2] = (v >>> 16) & 255;
  a[o + 3] = (v >>> 24) & 255;
}

/** UTF-8, NUL-padded, truncated on a code-point boundary. */
export function putUtf8(a: Uint8Array, o: number, size: number, s: string): void {
  a.fill(0, o, o + size);
  const enc = new TextEncoder();
  let bytes = enc.encode(s);
  if (bytes.length > size) {
    let cut = size;
    // back off continuation bytes (10xxxxxx) so no code point is split
    while (cut > 0 && (bytes[cut]! & 0xc0) === 0x80) cut--;
    bytes = bytes.subarray(0, cut);
  }
  a.set(bytes, o);
}
export function getUtf8(a: Uint8Array, o: number, size: number): string {
  const s = a.subarray(o, o + size);
  const end = s.indexOf(0);
  return new TextDecoder().decode(end >= 0 ? s.subarray(0, end) : s);
}

export function hex(bytes: Uint8Array): string {
  return Array.from(bytes, (b) => b.toString(16).padStart(2, "0").toUpperCase()).join(" ");
}
export function fromHex(s: string): Uint8Array {
  const parts = s.trim().split(/\s+/).filter(Boolean);
  return new Uint8Array(parts.map((p) => parseInt(p, 16)));
}

/* ---------- frames ---------- */

export function buildRequest(op: number, payload: Uint8Array = new Uint8Array(0)): Uint8Array {
  if (payload.length > L_MAX_PAYLOAD) throw new Error(`L payload too long (${payload.length})`);
  const out = new Uint8Array(4 + payload.length + 4);
  out[0] = L_CMD;
  out[1] = op;
  p16(out, 2, payload.length);
  out.set(payload, 4);
  p32(out, 4 + payload.length, crc32(out, 1, 4 + payload.length));
  return out;
}

export interface ParsedRequest {
  op: number;
  payload: Uint8Array;
  crcOk: boolean;
}
export function parseRequest(frame: Uint8Array): ParsedRequest {
  const len = g16(frame, 2);
  return {
    op: frame[1]!,
    payload: frame.slice(4, 4 + len),
    crcOk: g32(frame, 4 + len) === crc32(frame, 1, 4 + len),
  };
}

export function buildReply(op: number, status: number, payload: Uint8Array = new Uint8Array(0)): Uint8Array {
  const out = new Uint8Array(5 + payload.length + 4);
  out[0] = L_REPLY;
  out[1] = op;
  out[2] = status;
  p16(out, 3, payload.length);
  out.set(payload, 5);
  p32(out, 5 + payload.length, crc32(out, 1, 5 + payload.length));
  return out;
}

export interface ParsedReply {
  op: number;
  status: number;
  payload: Uint8Array;
}
/** Parse a complete framed reply; throws on a bad tag or CRC. */
export function parseReply(frame: Uint8Array): ParsedReply {
  if (frame[0] !== L_REPLY) throw new Error(`not an L reply (0x${(frame[0] ?? 0).toString(16)})`);
  const len = g16(frame, 3);
  if (frame.length < 5 + len + 4) throw new Error("short L reply");
  if (g32(frame, 5 + len) !== crc32(frame, 1, 5 + len)) throw new Error("L reply CRC mismatch");
  return { op: frame[1]!, status: frame[2]!, payload: frame.slice(5, 5 + len) };
}

/* ---------- payloads ---------- */

export interface LibInfo {
  libProtoVersion: number;
  mode: LibMode;
  maxSongs: number;
  songCount: number;
  selectedPosition: number;
  selectedSongId: number;
  generation: number;
  poolStartBlock: number;
  totalBlocks: number;
  usedBlocks: number;
  freeBlocks: number;
  largestFreeBlocks: number;
  deviceBlocks: number;
  blockBytes: number;
  blocksPerSector: number;
  uploadOpen: boolean;
  legacyBlank: boolean;
  maxPayload: number;
  buildTag: string;
  nextSongId: number;
  streamVersion?: number;
  streamWindow?: number;
  streamRxChunkMax?: number;
}

export function parseInfo(p: Uint8Array): LibInfo {
  if (p.length < 64) throw new Error("short INFO payload");
  const tag = p.subarray(48, 56);
  const end = tag.indexOf(0);
  return {
    libProtoVersion: g16(p, 0),
    mode: (p[2]! & 3) as LibMode,
    maxSongs: p[3]!,
    songCount: g16(p, 4),
    selectedPosition: g16(p, 6),
    selectedSongId: g32(p, 8),
    generation: g32(p, 12),
    poolStartBlock: g32(p, 16),
    totalBlocks: g32(p, 20),
    usedBlocks: g32(p, 24),
    freeBlocks: g32(p, 28),
    largestFreeBlocks: g32(p, 32),
    deviceBlocks: g32(p, 36),
    blockBytes: g16(p, 40),
    blocksPerSector: g16(p, 42),
    uploadOpen: p[44] === 1,
    legacyBlank: p[45] === 1,
    maxPayload: g16(p, 46),
    buildTag: String.fromCharCode(...(end >= 0 ? tag.subarray(0, end) : tag)),
    nextSongId: g32(p, 56),
    streamVersion: p[60] ?? 0,
    streamWindow: p[61] ?? 0,
    streamRxChunkMax: g16(p, 62),
  };
}

export function encodeInfo(i: LibInfo): Uint8Array {
  const p = new Uint8Array(64);
  p16(p, 0, i.libProtoVersion);
  p[2] = i.mode;
  p[3] = i.maxSongs;
  p16(p, 4, i.songCount);
  p16(p, 6, i.selectedPosition);
  p32(p, 8, i.selectedSongId);
  p32(p, 12, i.generation);
  p32(p, 16, i.poolStartBlock);
  p32(p, 20, i.totalBlocks);
  p32(p, 24, i.usedBlocks);
  p32(p, 28, i.freeBlocks);
  p32(p, 32, i.largestFreeBlocks);
  p32(p, 36, i.deviceBlocks);
  p16(p, 40, i.blockBytes);
  p16(p, 42, i.blocksPerSector);
  p[44] = i.uploadOpen ? 1 : 0;
  p[45] = i.legacyBlank ? 1 : 0;
  p16(p, 46, i.maxPayload);
  for (let k = 0; k < Math.min(8, i.buildTag.length); k++) p[48 + k] = i.buildTag.charCodeAt(k) & 0x7f;
  p32(p, 56, i.nextSongId);
  p[60] = i.streamVersion ?? 0;
  p[61] = i.streamWindow ?? 0;
  p16(p, 62, i.streamRxChunkMax ?? 0);
  return p;
}

export function parseList(p: Uint8Array): { generation: number; ids: number[] } {
  const count = g16(p, 4);
  const ids: number[] = [];
  for (let k = 0; k < count; k++) ids.push(g32(p, 8 + 4 * k));
  return { generation: g32(p, 0), ids };
}
export function encodeList(generation: number, ids: number[]): Uint8Array {
  const p = new Uint8Array(8 + 4 * ids.length);
  p32(p, 0, generation);
  p16(p, 4, ids.length);
  ids.forEach((id, k) => p32(p, 8 + 4 * k, id));
  return p;
}

export function u32Payload(...vals: number[]): Uint8Array {
  const p = new Uint8Array(4 * vals.length);
  vals.forEach((v, k) => p32(p, 4 * k, v));
  return p;
}
export function u32s(p: Uint8Array, n: number): number[] {
  return Array.from({ length: n }, (_, k) => g32(p, 4 * k));
}

export function encodeReorder(expectGeneration: number, ids: number[]): Uint8Array {
  const p = new Uint8Array(8 + 4 * ids.length);
  p32(p, 0, expectGeneration);
  p16(p, 4, ids.length);
  ids.forEach((id, k) => p32(p, 8 + 4 * k, id));
  return p;
}
export function encodeCommit(position: number, descriptor: Uint8Array): Uint8Array {
  const p = new Uint8Array(4 + DESCRIPTOR_BYTES);
  p16(p, 0, position);
  p.set(descriptor, 4);
  return p;
}
export function encodeVerify(songId: number, maxSectors: number, restart: boolean): Uint8Array {
  const p = new Uint8Array(8);
  p32(p, 0, songId);
  p16(p, 4, maxSectors);
  p[6] = restart ? 1 : 0;
  return p;
}

export interface UploadStatus {
  open: boolean;
  hashValid: boolean;
  startBlock: number;
  blockCount: number;
  nextSeq: number;
  replaceSongId: number;
}
export function parseUploadStatus(p: Uint8Array): UploadStatus {
  return {
    open: p[0] === 1,
    hashValid: p[1] === 1,
    startBlock: g32(p, 4),
    blockCount: g32(p, 8),
    nextSeq: g32(p, 12),
    replaceSongId: g32(p, 16),
  };
}

export interface VerifyProgress {
  state: 0 | 1 | 2;
  sectorsDone: number;
  sectorsTotal: number;
}
export function parseVerify(p: Uint8Array): VerifyProgress {
  return { state: (p[0]! % 3) as 0 | 1 | 2, sectorsDone: g32(p, 4), sectorsTotal: g32(p, 8) };
}

export interface UploadStats {
  sectorsOk: number;
  retries: number;
  errors: number;
  elapsedMs: number;
  rxMs: number;
  writeMs: number;
  verifyMs: number;
  maxSectorMs: number;
  sectorBytes: number;
  bytesPerSecond: number;
}
const STATS_KEYS: (keyof UploadStats)[] = [
  "sectorsOk", "retries", "errors", "elapsedMs", "rxMs", "writeMs", "verifyMs", "maxSectorMs", "sectorBytes", "bytesPerSecond",
];
export function parseStats(p: Uint8Array): UploadStats {
  const v = u32s(p, 10);
  return Object.fromEntries(STATS_KEYS.map((k, i) => [k, v[i] ?? 0])) as unknown as UploadStats;
}
export function encodeStats(s: UploadStats): Uint8Array {
  return u32Payload(...STATS_KEYS.map((k) => s[k]));
}

/* ---------- song descriptor (320 bytes, §6) ---------- */

export const DESC_OFF = {
  songId: 0,
  startBlock: 4,
  blockCount: 8,
  frames: 12,
  sectorCount: 16,
  sampleRate: 20,
  channels: 24,
  bitDepth: 26,
  bpmQ8: 28,
  downbeatFrame: 32,
  originalFrames: 36,
  stemChecksums: 52,
  songChecksum: 68,
  formatMajor: 72,
  formatMinor: 74,
  addedGeneration: 76,
  contentId: 80,
  title: 96,
  artist: 192,
  reserved: 288,
  crc32: 316,
} as const;

export interface SongDescriptor {
  songId: number;
  startBlock: number;
  blockCount: number;
  frames: number;
  sectorCount: number;
  sampleRate: number;
  channels: number;
  bitDepth: number;
  bpmQ8: number;
  downbeatFrame: number;
  originalFrames: number[];
  stemChecksums: number[];
  songChecksum: number;
  formatMajor: number;
  formatMinor: number;
  addedGeneration: number;
  /** 16 bytes; all zero for a song adopted from v1.3 storage. */
  contentId: Uint8Array;
  title: string;
  artist: string;
}

export function buildDescriptor(d: SongDescriptor): Uint8Array {
  const b = new Uint8Array(DESCRIPTOR_BYTES);
  p32(b, DESC_OFF.songId, d.songId);
  p32(b, DESC_OFF.startBlock, d.startBlock);
  p32(b, DESC_OFF.blockCount, d.blockCount);
  p32(b, DESC_OFF.frames, d.frames);
  p32(b, DESC_OFF.sectorCount, d.sectorCount);
  p32(b, DESC_OFF.sampleRate, d.sampleRate);
  p16(b, DESC_OFF.channels, d.channels);
  p16(b, DESC_OFF.bitDepth, d.bitDepth);
  p32(b, DESC_OFF.bpmQ8, d.bpmQ8);
  p32(b, DESC_OFF.downbeatFrame, d.downbeatFrame);
  for (let t = 0; t < 4; t++) p32(b, DESC_OFF.originalFrames + 4 * t, d.originalFrames[t] ?? 0);
  for (let t = 0; t < 4; t++) p32(b, DESC_OFF.stemChecksums + 4 * t, d.stemChecksums[t] ?? 0);
  p32(b, DESC_OFF.songChecksum, d.songChecksum);
  p16(b, DESC_OFF.formatMajor, d.formatMajor);
  p16(b, DESC_OFF.formatMinor, d.formatMinor);
  p32(b, DESC_OFF.addedGeneration, d.addedGeneration);
  b.set(d.contentId.subarray(0, 16), DESC_OFF.contentId);
  putUtf8(b, DESC_OFF.title, DESC_TEXT_BYTES, d.title);
  putUtf8(b, DESC_OFF.artist, DESC_TEXT_BYTES, d.artist);
  p32(b, DESC_OFF.crc32, crc32(b, 0, DESC_OFF.crc32));
  return b;
}

export function descriptorCrcOk(b: Uint8Array): boolean {
  return b.length >= DESCRIPTOR_BYTES && g32(b, DESC_OFF.crc32) === crc32(b, 0, DESC_OFF.crc32);
}

export function parseDescriptor(b: Uint8Array): SongDescriptor {
  if (!descriptorCrcOk(b)) throw new Error("song descriptor CRC mismatch");
  return {
    songId: g32(b, DESC_OFF.songId),
    startBlock: g32(b, DESC_OFF.startBlock),
    blockCount: g32(b, DESC_OFF.blockCount),
    frames: g32(b, DESC_OFF.frames),
    sectorCount: g32(b, DESC_OFF.sectorCount),
    sampleRate: g32(b, DESC_OFF.sampleRate),
    channels: g16(b, DESC_OFF.channels),
    bitDepth: g16(b, DESC_OFF.bitDepth),
    bpmQ8: g32(b, DESC_OFF.bpmQ8),
    downbeatFrame: g32(b, DESC_OFF.downbeatFrame),
    originalFrames: u32s(b.subarray(DESC_OFF.originalFrames), 4),
    stemChecksums: u32s(b.subarray(DESC_OFF.stemChecksums), 4),
    songChecksum: g32(b, DESC_OFF.songChecksum),
    formatMajor: g16(b, DESC_OFF.formatMajor),
    formatMinor: g16(b, DESC_OFF.formatMinor),
    addedGeneration: g32(b, DESC_OFF.addedGeneration),
    contentId: b.slice(DESC_OFF.contentId, DESC_OFF.contentId + 16),
    title: getUtf8(b, DESC_OFF.title, DESC_TEXT_BYTES),
    artist: getUtf8(b, DESC_OFF.artist, DESC_TEXT_BYTES),
  };
}

export function contentIdHex(id: Uint8Array): string {
  return Array.from(id.subarray(0, 16), (b) => b.toString(16).padStart(2, "0")).join("");
}
export function isZeroContentId(id: Uint8Array): boolean {
  return id.subarray(0, 16).every((b) => b === 0);
}

export const SAMPLES_PER_SECOND = 48000;
export function descriptorDurationSeconds(d: Pick<SongDescriptor, "frames">): number {
  return d.frames / SAMPLES_PER_SECOND;
}
export function descriptorBpm(d: Pick<SongDescriptor, "bpmQ8">): number | null {
  return d.bpmQ8 === 0 ? null : d.bpmQ8 / 256;
}
/** blockCount = 16 × ceil(frames / 510). */
export function blockCountForFrames(frames: number): number {
  return 16 * Math.ceil(frames / 510);
}

/* st79 stream negotiation and device measurements. */
export function encodeStreamOpen(firstSeq: number, rxChunk = 0): Uint8Array {
  const p = new Uint8Array(8);
  p32(p, 0, firstSeq); p16(p, 4, rxChunk);
  return p;
}
export interface StreamOpen {
  nextSeq: number; window: number; burst: number; rxChunk: number;
  frameBytes: number; headerBytes: number; ackBytes: number; streamVersion: number;
}
export function parseStreamOpen(p: Uint8Array): StreamOpen {
  if (p.length !== 16) throw new Error("invalid STREAM reply length");
  return { nextSeq: g32(p, 0), window: g16(p, 4), burst: g16(p, 6), rxChunk: g16(p, 8),
    frameBytes: g16(p, 10), headerBytes: p[12] ?? 0, ackBytes: p[13] ?? 0, streamVersion: p[14] ?? 0 };
}
export const XSTATS_KEYS = ["mode", "sectors", "bursts", "resends", "dropped", "rxWaits", "rxCalls", "rxBytes",
  "rxUs", "writeUs", "readUs", "crcUs", "hashUs", "ackUs", "idleUs", "streamMs", "burstMaxUs", "commitMs",
  "totalMs", "rxChunk", "writeRetries", "blocks", "streamBytesPerSecond", "totalBytesPerSecond"] as const;
export type XStats = Record<(typeof XSTATS_KEYS)[number], number>;
export function parseXStats(p: Uint8Array): XStats {
  if (p.length !== 96) throw new Error("invalid XSTATS length");
  return Object.fromEntries(XSTATS_KEYS.map((k, i) => [k, g32(p, i * 4)])) as XStats;
}
export function encodeXStats(s: XStats): Uint8Array { return u32Payload(...XSTATS_KEYS.map(k => s[k])); }
