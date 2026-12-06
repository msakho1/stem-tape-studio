/**
 * In-memory st78 song-library device, matching the firmware rules in the
 * protocol document §9 "Mock device". Used by unit tests and by the DEV-only
 * library preview on /device. Speaks real bytes: requests are parsed from the
 * same frames the client writes, replies are framed with buildReply().
 */
import { crc32 } from "../crc32";
import { checksum32 } from "../song";
import { songChecksumFromStems } from "../pcm16";
import { BULK_STATUS, buildBulkResponse, parseBulkHeader, BULK_REQ_HEADER_BYTES, BULK_PAYLOAD_BYTES } from "../bulkTransfer";
import {
  L_CMD, L_FRAMING_LOST, LSTATUS, OP, LIB_MODE, INIT_FLAG, DESCRIPTOR_BYTES, MAX_SONGS, APPEND_POSITION,
  NO_SELECTION, buildReply, parseRequest, g16, g32, p16, p32, u32Payload, encodeInfo, encodeList, encodeStats,
  parseDescriptor, buildDescriptor, descriptorCrcOk, type LibMode, type SongDescriptor, type UploadStats,
} from "./frame";
import type { LibraryLink } from "./client";

interface StoredSong {
  desc: SongDescriptor;
}

export interface MockLibraryOptions {
  poolStart?: number;
  totalBlocks?: number;
  deviceBlocks?: number;
  /** Start in v1.3 storage with one adopted-able song of this many blocks. */
  legacySongBlocks?: number;
  mode?: LibMode;
  buildTag?: string;
  /** Called before each request is handled; return "drop" to swallow the reply (lost reply). */
  onRequest?: (op: number, n: number) => "drop" | "framing" | void;
  /** Corrupt sector payloads on flash after a successful U (forces VERIFY_FAILED). */
  corruptFlash?: boolean;
  /** Simulated latency per round trip, ms (DEV preview only). */
  latencyMs?: number;
}

const ZERO_STATS: UploadStats = {
  sectorsOk: 0, retries: 0, errors: 0, elapsedMs: 0, rxMs: 0, writeMs: 0, verifyMs: 0, maxSectorMs: 0, sectorBytes: 8192, bytesPerSecond: 0,
};

export class MockLibraryDevice implements LibraryLink {
  mode: LibMode;
  poolStart: number;
  totalBlocks: number;
  deviceBlocks: number;
  generation = 0;
  nextId = 1;
  songs = new Map<number, StoredSong>();
  order: number[] = [];
  selected = 0;
  flash = new Map<number, Uint8Array>(); // keyed by sector dest block
  upload: { start: number; blocks: number; sectorCount: number; replaceId: number; nextSeq: number; startedAt: number } | null = null;
  stats: UploadStats = { ...ZERO_STATS };
  inTransferMode = true;
  requests = 0;
  /** Every first byte the device received, in order. */
  received: number[] = [];
  private out = new Uint8Array(0);
  private lastActivity = 0;
  private legacy: SongDescriptor | null = null;

  constructor(private o: MockLibraryOptions = {}) {
    this.poolStart = o.poolStart ?? 4112;
    this.totalBlocks = o.totalBlocks ?? 1280;
    this.deviceBlocks = o.deviceBlocks ?? this.poolStart + this.totalBlocks;
    this.mode = o.mode ?? (o.legacySongBlocks !== undefined ? LIB_MODE.LEGACY : LIB_MODE.LIBRARY);
    if (o.legacySongBlocks) {
      const frames = (o.legacySongBlocks / 16) * 510;
      this.legacy = {
        songId: 1, startBlock: this.poolStart, blockCount: o.legacySongBlocks, frames, sectorCount: o.legacySongBlocks / 16,
        sampleRate: 48000, channels: 2, bitDepth: 16, bpmQ8: 0, downbeatFrame: 0, originalFrames: [frames, frames, frames, frames],
        stemChecksums: [0, 0, 0, 0], songChecksum: songChecksumFromStems([0, 0, 0, 0]), formatMajor: 1, formatMinor: 3,
        addedGeneration: 0, contentId: new Uint8Array(16), title: "Legacy song", artist: "",
      };
    }
  }

  /* ---------- LibraryLink ---------- */

  private tail: Promise<unknown> = Promise.resolve();
  /** Serializes round trips exactly like the session's CommandLock. */
  run<T>(fn: () => Promise<T>): Promise<T> {
    const next = this.tail.then(fn, fn) as Promise<T>;
    this.tail = next.catch(() => {});
    return next;
  }
  drain(): void {
    this.out = new Uint8Array(0);
  }
  async read(n: number): Promise<Uint8Array> {
    if (this.o.latencyMs) await new Promise((r) => setTimeout(r, this.o.latencyMs));
    if (this.out.length < n) throw new Error(`timed out (got ${this.out.length}/${n} bytes)`);
    const r = this.out.slice(0, n);
    this.out = this.out.slice(n);
    return r;
  }
  async write(bytes: Uint8Array): Promise<void> {
    if (!this.inTransferMode) return;
    this.received.push(bytes[0]!);
    this.lastActivity = Date.now();
    if (bytes[0] === L_CMD) this.handleL(bytes);
  }
  async writeSector(seq: number, destBlock: number, payload: Uint8Array) {
    if (this.o.latencyMs) await new Promise((r) => setTimeout(r, this.o.latencyMs));
    if (!this.inTransferMode) throw new Error("timed out (device left transfer mode)");
    const header = new Uint8Array(BULK_REQ_HEADER_BYTES);
    p32(header, 1, seq); p32(header, 5, destBlock); p32(header, 9, BULK_PAYLOAD_BYTES); p32(header, 13, crc32(payload));
    const h = parseBulkHeader(header);
    const resp = this.handleU(h.seq, h.destBlock, payload);
    return { status: resp[0]!, verifiedCrc32: g32(resp, 9), retryable: resp[13] === 1 };
  }
  async ping(): Promise<boolean> {
    return this.inTransferMode;
  }

  /* ---------- test controls ---------- */

  /** `X`, idle timeout, unplug: leaves transfer mode and discards the upload. */
  leaveTransferMode(): void {
    this.inTransferMode = false;
    this.upload = null;
  }
  reenter(): void {
    this.inTransferMode = true;
  }

  /* ---------- device logic ---------- */

  private bump(): void {
    this.generation += 2; // firmware's generation is opaque and may step by more than one
  }
  private reply(op: number, status: number, payload?: Uint8Array): void {
    const r = buildReply(op, status, payload);
    const merged = new Uint8Array(this.out.length + r.length);
    merged.set(this.out);
    merged.set(r, this.out.length);
    this.out = merged;
  }

  private extents(excludeId = 0): { start: number; blocks: number }[] {
    const used = [...this.songs.values()]
      .filter((s) => s.desc.songId !== excludeId)
      .map((s) => ({ start: s.desc.startBlock, end: s.desc.startBlock + s.desc.blockCount }));
    if (this.legacy && this.mode === LIB_MODE.LEGACY) used.push({ start: this.legacy.startBlock, end: this.legacy.startBlock + this.legacy.blockCount });
    used.sort((a, b) => a.start - b.start);
    const free: { start: number; blocks: number }[] = [];
    let cur = this.poolStart;
    for (const u of used) {
      if (u.start > cur) free.push({ start: cur, blocks: u.start - cur });
      cur = Math.max(cur, u.end);
    }
    const end = this.poolStart + this.totalBlocks;
    if (end > cur) free.push({ start: cur, blocks: end - cur });
    return free;
  }
  private usedBlocks(): number {
    let n = 0;
    for (const s of this.songs.values()) n += s.desc.blockCount;
    if (this.legacy && this.mode === LIB_MODE.LEGACY) n += this.legacy.blockCount;
    return n;
  }

  infoPayload(): Uint8Array {
    const free = this.extents();
    const used = this.usedBlocks();
    const legacyMode = this.mode === LIB_MODE.LEGACY;
    const count = legacyMode ? (this.legacy ? 1 : 0) : this.order.length;
    const selId = legacyMode ? (this.legacy ? 1 : 0) : this.selected;
    const selPos = legacyMode ? (this.legacy ? 0 : NO_SELECTION) : selId ? this.order.indexOf(selId) : NO_SELECTION;
    return encodeInfo({
      libProtoVersion: 1, mode: this.mode, maxSongs: MAX_SONGS, songCount: count, selectedPosition: selPos, selectedSongId: selId,
      generation: legacyMode ? 0 : this.generation, poolStartBlock: this.poolStart, totalBlocks: this.totalBlocks, usedBlocks: used,
      freeBlocks: this.totalBlocks - used, largestFreeBlocks: free.reduce((m, e) => Math.max(m, e.blocks), 0),
      deviceBlocks: this.deviceBlocks, blockBytes: 512, blocksPerSector: 16, uploadOpen: !!this.upload,
      legacyBlank: legacyMode && !this.legacy, maxPayload: 336, buildTag: this.o.buildTag ?? "st78",
      nextSongId: legacyMode ? (this.legacy ? 2 : 1) : this.nextId,
    });
  }

  private handleL(frame: Uint8Array): void {
    this.requests++;
    if (frame.length < 8 || g16(frame, 2) > 336 || frame.length < 8 + g16(frame, 2)) {
      this.out = new Uint8Array([L_FRAMING_LOST]);
      return;
    }
    const req = parseRequest(frame);
    const hook = this.o.onRequest?.(req.op, this.requests);
    if (hook === "framing") {
      this.out = new Uint8Array([L_FRAMING_LOST]);
      return;
    }
    const before = this.out.length;
    if (!req.crcOk) this.reply(req.op, LSTATUS.BAD_CRC);
    else this.dispatch(req.op, req.payload);
    if (hook === "drop") this.out = this.out.slice(0, before); // applied, reply lost
  }

  private needLibrary(op: number): boolean {
    if (this.mode === LIB_MODE.LIBRARY) return true;
    this.reply(op, this.mode === LIB_MODE.LEGACY ? LSTATUS.NOT_LIBRARY : this.mode === LIB_MODE.CORRUPT ? LSTATUS.CORRUPT : LSTATUS.UNAVAILABLE);
    return false;
  }
  private stale(op: number, expect: number): boolean {
    if (expect !== 0 && expect !== this.generation) {
      this.reply(op, LSTATUS.STALE);
      return true;
    }
    return false;
  }

  private dispatch(op: number, p: Uint8Array): void {
    switch (op) {
      case OP.INFO:
        return this.reply(op, LSTATUS.OK, this.infoPayload());
      case OP.LIST: {
        if (this.mode === LIB_MODE.LEGACY) return this.reply(op, LSTATUS.OK, encodeList(0, this.legacy ? [1] : []));
        if (!this.needLibrary(op)) return;
        return this.reply(op, LSTATUS.OK, encodeList(this.generation, this.order));
      }
      case OP.GET: {
        if (p.length !== 4) return this.reply(op, LSTATUS.BAD_LENGTH);
        const id = g32(p, 0);
        const desc = this.mode === LIB_MODE.LEGACY && id === 1 && this.legacy ? this.legacy : this.songs.get(id)?.desc;
        if (!desc) return this.reply(op, LSTATUS.NOT_FOUND);
        const out = new Uint8Array(4 + DESCRIPTOR_BYTES);
        p16(out, 0, this.mode === LIB_MODE.LEGACY ? 0 : this.order.indexOf(id));
        out.set(buildDescriptor(desc), 4);
        return this.reply(op, LSTATUS.OK, out);
      }
      case OP.INIT: {
        if (p.length !== 4) return this.reply(op, LSTATUS.BAD_LENGTH);
        const flags = g32(p, 0);
        if ((this.mode === LIB_MODE.LIBRARY || this.mode === LIB_MODE.CORRUPT) && !(flags & INIT_FLAG.FORCE)) {
          return this.reply(op, this.mode === LIB_MODE.LIBRARY ? LSTATUS.ALREADY_INIT : LSTATUS.CORRUPT);
        }
        const adopt = !!(flags & INIT_FLAG.ADOPT_LEGACY) && this.mode === LIB_MODE.LEGACY && this.legacy;
        this.songs.clear();
        this.order = [];
        this.selected = 0;
        this.upload = null;
        this.nextId = 1;
        if (adopt && this.legacy) {
          const d = { ...this.legacy, songId: this.nextId++, addedGeneration: this.generation + 2 };
          this.songs.set(d.songId, { desc: d });
          this.order.push(d.songId);
          this.selected = d.songId;
        }
        this.legacy = null;
        this.mode = LIB_MODE.LIBRARY;
        this.bump();
        return this.reply(op, LSTATUS.OK, u32Payload(this.generation, adopt ? 1 : 0));
      }
      case OP.BEGIN: {
        if (!this.needLibrary(op)) return;
        if (p.length !== 12) return this.reply(op, LSTATUS.BAD_LENGTH);
        const [expect, blocks, replaceId] = [g32(p, 0), g32(p, 4), g32(p, 8)];
        if (this.stale(op, expect)) return;
        if (blocks === 0 || blocks % 16 !== 0) return this.reply(op, LSTATUS.BAD_ARG);
        if (replaceId && !this.songs.has(replaceId)) return this.reply(op, LSTATUS.NOT_FOUND);
        if (!replaceId && this.order.length >= MAX_SONGS) return this.reply(op, LSTATUS.FULL);
        this.upload = null; // a new BEGIN replaces any open upload
        const free = this.extents();
        const fit = free.filter((e) => e.blocks >= blocks).sort((a, b) => a.blocks - b.blocks || a.start - b.start)[0];
        if (!fit) {
          const total = this.totalBlocks - this.usedBlocks();
          return this.reply(op, LSTATUS.NO_SPACE, u32Payload(total, free.reduce((m, e) => Math.max(m, e.blocks), 0)));
        }
        this.upload = { start: fit.start, blocks, sectorCount: blocks / 16, replaceId, nextSeq: 0, startedAt: Date.now() };
        this.stats = { ...ZERO_STATS };
        return this.reply(op, LSTATUS.OK, u32Payload(fit.start, blocks, blocks / 16));
      }
      case OP.COMMIT: {
        if (!this.needLibrary(op)) return;
        if (p.length !== 4 + DESCRIPTOR_BYTES) return this.reply(op, LSTATUS.BAD_LENGTH);
        const u = this.upload;
        if (!u) return this.reply(op, LSTATUS.NO_UPLOAD);
        const raw = p.subarray(4);
        if (!descriptorCrcOk(raw)) return this.reply(op, LSTATUS.BAD_CRC);
        const d = parseDescriptor(raw);
        const sectors = Math.ceil(d.frames / 510);
        const valid =
          d.formatMajor === 1 && d.formatMinor === 3 && d.sampleRate === 48000 && d.channels === 2 && d.bitDepth === 16 &&
          d.frames > 0 && d.sectorCount === sectors && d.blockCount === sectors * 16 && d.blockCount === u.blocks &&
          d.downbeatFrame < d.frames && d.songChecksum === songChecksumFromStems(d.stemChecksums);
        if (!valid) return this.reply(op, LSTATUS.BAD_SONG);
        if (u.nextSeq < u.sectorCount) return this.reply(op, LSTATUS.INCOMPLETE);
        const actual = this.stemHashes(u.start, u.sectorCount, d.frames);
        if (actual.some((h, i) => h !== d.stemChecksums[i])) return this.reply(op, LSTATUS.VERIFY_FAILED);
        const position = g16(p, 0);
        this.bump();
        let id: number;
        if (u.replaceId) {
          id = u.replaceId;
        } else {
          id = this.nextId++;
          const at = position === APPEND_POSITION ? this.order.length : Math.min(position, this.order.length);
          this.order.splice(at, 0, id);
          if (!this.selected) this.selected = id;
        }
        this.songs.set(id, { desc: { ...d, songId: id, startBlock: u.start, addedGeneration: this.generation } });
        this.upload = null;
        return this.reply(op, LSTATUS.OK, (() => {
          const out = new Uint8Array(12);
          p32(out, 0, id); p32(out, 4, this.generation); p16(out, 8, this.order.indexOf(id));
          return out;
        })());
      }
      case OP.ABORT:
        this.upload = null;
        return this.reply(op, LSTATUS.OK);
      case OP.DELETE: {
        if (!this.needLibrary(op)) return;
        if (p.length !== 8) return this.reply(op, LSTATUS.BAD_LENGTH);
        const [expect, id] = [g32(p, 0), g32(p, 4)];
        if (this.stale(op, expect)) return;
        if (!this.songs.has(id)) return this.reply(op, LSTATUS.NOT_FOUND);
        if (this.upload?.replaceId === id) return this.reply(op, LSTATUS.BUSY);
        const pos = this.order.indexOf(id);
        this.order.splice(pos, 1);
        this.songs.delete(id);
        if (this.selected === id) this.selected = this.order[Math.min(pos, this.order.length - 1)] ?? 0;
        this.bump();
        return this.reply(op, LSTATUS.OK, u32Payload(this.generation));
      }
      case OP.REORDER: {
        if (!this.needLibrary(op)) return;
        const expect = g32(p, 0);
        const count = g16(p, 4);
        if (p.length !== 8 + 4 * count) return this.reply(op, LSTATUS.BAD_LENGTH);
        if (this.stale(op, expect)) return;
        const ids = Array.from({ length: count }, (_, k) => g32(p, 8 + 4 * k));
        const perm = count === this.order.length && new Set(ids).size === count && ids.every((i) => this.songs.has(i));
        if (!perm) return this.reply(op, LSTATUS.BAD_ORDER);
        this.order = ids;
        this.bump();
        return this.reply(op, LSTATUS.OK, u32Payload(this.generation));
      }
      case OP.SELECT: {
        if (!this.needLibrary(op)) return;
        const id = g32(p, 0);
        if (!this.songs.has(id)) return this.reply(op, LSTATUS.NOT_FOUND);
        this.selected = id; // persistent, but does not change the generation
        const out = new Uint8Array(4);
        p16(out, 0, this.order.indexOf(id));
        return this.reply(op, LSTATUS.OK, out);
      }
      case OP.UPLOAD_STATUS: {
        const u = this.upload;
        const out = new Uint8Array(20);
        if (u) {
          out[0] = 1; out[1] = 1;
          p32(out, 4, u.start); p32(out, 8, u.blocks); p32(out, 12, u.nextSeq); p32(out, 16, u.replaceId);
        }
        return this.reply(op, LSTATUS.OK, out);
      }
      case OP.VERIFY: {
        if (!this.needLibrary(op)) return;
        const id = g32(p, 0);
        const s = this.songs.get(id);
        if (!s) return this.reply(op, LSTATUS.NOT_FOUND);
        const ok = this.stemHashes(s.desc.startBlock, s.desc.sectorCount, s.desc.frames).every((h, i) => h === s.desc.stemChecksums[i]);
        const out = new Uint8Array(12);
        out[0] = ok ? 1 : 2;
        p32(out, 4, s.desc.sectorCount); p32(out, 8, s.desc.sectorCount);
        return this.reply(op, LSTATUS.OK, out);
      }
      case OP.STATS:
        return this.reply(op, LSTATUS.OK, encodeStats(this.stats));
      default:
        return this.reply(op, LSTATUS.UNKNOWN_OP);
    }
  }

  private handleU(seq: number, dest: number, payload: Uint8Array): Uint8Array {
    const u = this.upload;
    if (!u) return buildBulkResponse(BULK_STATUS.NO_SESSION, seq, dest, 0);
    if (seq !== u.nextSeq && seq !== u.nextSeq - 1) return buildBulkResponse(BULK_STATUS.OUT_OF_SEQUENCE, seq, dest, 0);
    if (dest !== u.start + 16 * seq) return buildBulkResponse(BULK_STATUS.DEST_MISMATCH, seq, dest, 0);
    const stored = payload.slice();
    if (this.o.corruptFlash) stored[100] = stored[100]! ^ 0xff;
    this.flash.set(dest, stored);
    if (seq === u.nextSeq) {
      u.nextSeq++;
      this.stats.sectorsOk++;
    } else this.stats.retries++;
    this.stats.elapsedMs = Math.max(1, Date.now() - u.startedAt);
    this.stats.bytesPerSecond = Math.round((this.stats.sectorsOk * 8192 * 1000) / this.stats.elapsedMs);
    return buildBulkResponse(BULK_STATUS.OK, seq, dest, crc32(payload));
  }

  /** FNV-1a per stem over the planar image on flash (stem-major 2048-byte groups). */
  stemHashes(start: number, sectorCount: number, frames: number): number[] {
    const image = new Uint8Array(sectorCount * 8192);
    for (let s = 0; s < sectorCount; s++) {
      const sec = this.flash.get(start + 16 * s);
      if (sec) image.set(sec, s * 8192);
    }
    return planarStemChecksums(image, sectorCount, frames);
  }
}

/** FNV-1a per stem of a planar v1.3 image: stem-major, 2048-byte groups, 8-byte group header. */
export function planarStemChecksums(image: Uint8Array, sectorCount: number, frames: number): number[] {
  const gps = sectorCount; // 4 groups per sector, 4 stems → groups per stem = sectors
  return [0, 1, 2, 3].map((stem) => {
    const pcm = new Uint8Array(gps * 2040);
    for (let g = 0; g < gps; g++) {
      const off = (stem * gps + g) * 2048 + 8;
      pcm.set(image.subarray(off, off + 2040), g * 2040);
    }
    return checksum32(pcm.subarray(0, frames * 4));
  });
}
