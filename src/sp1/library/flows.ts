/**
 * Library workflows over LibraryClient: capability branching, sync with a
 * generation cache, contentId matching, single/batch upload, replace,
 * delete / reorder / select with STALE handling, and lost-reply recovery.
 * The device assigns IDs and block addresses; nothing here computes either.
 */
import { CAP_FLAG, STEM_TAPE_FIRMWARE_ID } from "../stemTapeFormat";
import type { StemTapeCapabilities } from "../compatibility";
import { crc32 } from "../crc32";
import { bulkStatusIsRetryable, describeBulkStatus } from "../bulkTransfer";
import { LibraryClient, LibraryError, LinkError, UploadLostError, noSpaceDetail } from "./client";
import {
  APPEND_POSITION, LIB_MODE, contentIdHex, isZeroContentId, buildDescriptor,
  type LibInfo, type SongDescriptor, type UploadStats, type XStats, type LibMode,
} from "./frame";

import { recordMeasuredRate } from "./stream";

/* ---------- capability (§2) ---------- */

export type LibraryCapability =
  | { kind: "not-stem-tape" }
  | { kind: "legacy-firmware" }
  | { kind: "multi-song" };

/** Separate from evaluate(): that gate must keep requiring formatMinor 3. */
export function evaluateLibrary(caps: StemTapeCapabilities | null): LibraryCapability {
  if (!caps || caps.firmwareId !== STEM_TAPE_FIRMWARE_ID) return { kind: "not-stem-tape" };
  if ((caps.flags & CAP_FLAG.MULTI_SONG) === 0) return { kind: "legacy-firmware" };
  return { kind: "multi-song" };
}

export type StorageScreen = "legacy-firmware" | "v13-storage" | "library" | "corrupt" | "unavailable";
export function screenFor(cap: LibraryCapability, mode: LibMode | null): StorageScreen {
  if (cap.kind !== "multi-song") return "legacy-firmware";
  switch (mode) {
    case LIB_MODE.LEGACY: return "v13-storage";
    case LIB_MODE.LIBRARY: return "library";
    case LIB_MODE.CORRUPT: return "corrupt";
    default: return "unavailable";
  }
}

/* ---------- device cache + sync (§7.1) ---------- */

export interface DeviceSong {
  id: number;
  position: number;
  descriptor: SongDescriptor;
}
export interface DeviceCacheEntry {
  generation: number;
  order: number[];
  descriptors: Record<number, SongDescriptor>;
}
export interface DeviceCacheStore {
  load(key: string): DeviceCacheEntry | null;
  save(key: string, e: DeviceCacheEntry): void;
  clear(key: string): void;
}
export function memoryCache(): DeviceCacheStore & { map: Map<string, DeviceCacheEntry> } {
  const map = new Map<string, DeviceCacheEntry>();
  return { map, load: (k) => map.get(k) ?? null, save: (k, e) => void map.set(k, e), clear: (k) => void map.delete(k) };
}

/** Device identity fallback (§7.1): no USB serial is available over WebSerial. */
export function deviceKey(info: Pick<LibInfo, "deviceBlocks" | "poolStartBlock">, portId?: string): string {
  return portId ? `sp1:${portId}` : `sp1:${info.deviceBlocks}:${info.poolStartBlock}`;
}

export interface SyncResult {
  info: LibInfo;
  songs: DeviceSong[];
  selectedSongId: number;
  fromCache: boolean;
  listed: boolean;
  fetched: number[];
}

export async function syncDevice(client: LibraryClient, cache: DeviceCacheStore, key: string): Promise<SyncResult> {
  const info = await client.info();
  if (info.mode !== LIB_MODE.LIBRARY && info.mode !== LIB_MODE.LEGACY) {
    return { info, songs: [], selectedSongId: 0, fromCache: false, listed: false, fetched: [] };
  }
  const cached = info.mode === LIB_MODE.LIBRARY ? cache.load(key) : null;
  if (cached && cached.generation === info.generation) {
    return { info, songs: toSongs(cached), selectedSongId: info.selectedSongId, fromCache: true, listed: false, fetched: [] };
  }
  const { generation, ids } = await client.list();
  const descriptors: Record<number, SongDescriptor> = {};
  const fetched: number[] = [];
  for (const id of ids) {
    const have = cached?.descriptors[id];
    if (have) descriptors[id] = have;
    else {
      descriptors[id] = (await client.get(id)).descriptor;
      fetched.push(id);
    }
  }
  const entry: DeviceCacheEntry = { generation, order: ids, descriptors };
  if (info.mode === LIB_MODE.LIBRARY) cache.save(key, entry);
  return { info, songs: toSongs(entry), selectedSongId: info.selectedSongId, fromCache: false, listed: true, fetched };
}

function toSongs(e: DeviceCacheEntry): DeviceSong[] {
  return e.order.flatMap((id, position) => {
    const d = e.descriptors[id];
    return d ? [{ id, position, descriptor: d }] : [];
  });
}

/* ---------- matching ---------- */

export interface LocalSongRef {
  localId: string;
  contentId: Uint8Array;
  songChecksum: number;
  frames: number;
  blockCount: number;
}

/** contentId first; an adopted v1.3 song (zero contentId) matches by songChecksum + frames. */
export function matchSongs<L extends LocalSongRef>(device: DeviceSong[], local: L[]) {
  const byContent = new Map(local.map((l) => [contentIdHex(l.contentId), l]));
  const deviceToLocal = new Map<number, L>();
  for (const s of device) {
    const d = s.descriptor;
    const hit = isZeroContentId(d.contentId)
      ? local.find((l) => l.songChecksum === d.songChecksum && l.frames === d.frames)
      : byContent.get(contentIdHex(d.contentId));
    if (hit) deviceToLocal.set(s.id, hit);
  }
  const localOnDevice = new Map<string, number>();
  for (const [id, l] of deviceToLocal) localOnDevice.set(l.localId, id);
  return { deviceToLocal, localOnDevice };
}

/* ---------- messages ---------- */

export function noSpaceMessage(blockCount: number, freeBlocks: number, largestFreeBlocks: number): string {
  if (blockCount > freeBlocks) {
    return `Not enough space. Free ${((blockCount - freeBlocks) * 512).toLocaleString("en-US")} bytes.`;
  }
  return "There is enough free space in total, but it is split into pieces smaller than this song. Delete a song next to free space, or delete and re-add songs.";
}

export function addBlockedReason(blockCount: number, info: Pick<LibInfo, "largestFreeBlocks" | "songCount" | "maxSongs">): string | null {
  if (info.songCount >= info.maxSongs) return "The SP-1 already holds 64 songs. Delete a song first.";
  if (blockCount > info.largestFreeBlocks) return `Larger than the biggest free space (${(info.largestFreeBlocks * 512).toLocaleString("en-US")} bytes).`;
  return null;
}

/* ---------- upload one song (§7.2, §7.5) ---------- */

export interface PreparedImage {
  frames: number;
  sectorCount: number;
  /** Sector `seq` of the planar song image, exactly 8192 bytes. */
  sector(seq: number): Promise<Uint8Array>;
  /** Optional chunk-aware read-ahead; sector() remains unchanged. */
  sectors?(from: number, count: number): Promise<Uint8Array>;
  descriptor: Omit<SongDescriptor, "songId" | "startBlock" | "addedGeneration">;
}

export interface UploadProgress {
  seq: number;
  sectorCount: number;
  bytesSent: number;
  phase: "begin" | "sending" | "committing" | "done";
}

export interface UploadOutcome {
  songId: number;
  generation: number;
  position: number;
  stats: UploadStats | null;
  xstats: XStats | null;
  companion: CompanionStats;
}
export type TransferPath = "st79" | "mixed-st79-u" | "u" | "unknown";
export interface StreamNegotiation {
  firstSeq: number; window: number; burst: number; rxChunk: number;
  frameBytes: number; headerBytes: number; ackBytes: number; streamVersion: number;
}
export interface FallbackEvent {
  fromSeq: number;
  reason: string;
  /** Firmware CLOSE reason, or null for a host-side fallback. */
  code: number | null;
}
export interface CompanionStats {
  queries: number; resends: number; ackResyncBytes: number; cacheFillMs: number;
  fellBackToU: boolean; wallMs: number; wallBytesPerSecond: number; songBytes: number;
  transferPath: TransferPath;
  fastUploadEligible: boolean;
  negotiatedWindow: number | null;
  negotiations: StreamNegotiation[];
  fallbacks: FallbackEvent[];
  /** Highest cumulative nextSeq confirmed through ST79, not a retransmission count. */
  st79MaxNextSeq: number;
  /** New sectors accepted through U; retransmissions are counted separately. */
  uSectors: number;
  uRetries: number;
}
export function useFastUpload(flags: number, info: LibInfo | null): boolean {
  return (flags & CAP_FLAG.FAST_UPLOAD) !== 0 && info?.streamVersion === 1 && (info.streamWindow ?? 0) >= 1;
}
function recordFallback(counters: CompanionStats, fromSeq: number, reason: string, code: number | null = null): void {
  counters.fellBackToU = true;
  counters.fallbacks.push({ fromSeq, reason, code });
}

function closeReason(code: number): string {
  return ({
    1: "payload CRC", 2: "write", 3: "read-back", 4: "verification", 5: "framing",
    6: "bounds", 7: "stall", 8: "storage gave up", 9: "short END", 10: "sequence", 11: "host close",
  } as Record<number, string>)[code] ?? `reason ${code}`;
}

export async function sendSectorsFast(client: LibraryClient, img: PreparedImage, from: number,
  counters: CompanionStats, onProgress?: (p: UploadProgress) => void, signal?: AbortSignal): Promise<number> {
  let seq = from, closes = 0, reported = from;
  while (seq < img.sectorCount) {
    const r = await client.stream(seq, img, next => {
      reported = Math.max(reported, next);
      counters.st79MaxNextSeq = Math.max(counters.st79MaxNextSeq, next);
      onProgress?.({ seq: reported, sectorCount: img.sectorCount, bytesSent: reported * 8192, phase: "sending" });
    }, signal);
    counters.queries += r.queries; counters.resends += r.resends;
    counters.ackResyncBytes += r.ackResyncBytes; counters.cacheFillMs += r.cacheFillMs;
    counters.st79MaxNextSeq = Math.max(counters.st79MaxNextSeq, r.nextSeq);
    if (r.negotiation) {
      counters.negotiations.push({ firstSeq: seq, ...r.negotiation });
      counters.negotiatedWindow = r.negotiation.window;
    }
    if (r.outcome === "done") return img.sectorCount;
    seq = r.nextSeq; closes++;
    if (r.unsupported || r.reason === 8 || closes >= 3) {
      const reason = r.unsupported
        ? "ST79 was unsupported or returned invalid stream geometry"
        : r.reason === 8
          ? `Device closed ST79: ${closeReason(r.reason)}`
          : `Three ST79 sessions closed without completion; last close: ${closeReason(r.reason)}`;
      recordFallback(counters, seq, reason, r.reason || null);
      return seq;
    }
  }
  return seq;
}

export async function sendSectors(
  client: LibraryClient,
  startBlock: number,
  from: number,
  img: PreparedImage,
  onProgress?: (p: UploadProgress) => void,
  counters?: CompanionStats,
): Promise<void> {
  const link = client.rawLink;
  for (let seq = from; seq < img.sectorCount; seq++) {
    const payload = await img.sector(seq);
    const want = crc32(payload);
    let ok = false;
    for (let attempt = 0; attempt < 4 && !ok; attempt++) {
      if (counters && attempt > 0) counters.uRetries++;
      const r = await link.writeSector(seq, startBlock + 16 * seq, payload);
      if (r.status === 0 && r.verifiedCrc32 === want) ok = true;
      else if (r.status !== 0 && !bulkStatusIsRetryable(r.status)) {
        throw new Error(`sector ${seq}: ${describeBulkStatus(r.status)}`);
      }
    }
    if (!ok) throw new Error(`sector ${seq} was not accepted after 4 attempts`);
    if (counters) counters.uSectors++;
    onProgress?.({ seq: seq + 1, sectorCount: img.sectorCount, bytesSent: (seq + 1) * 8192, phase: "sending" });
  }
}

export async function uploadSong(
  client: LibraryClient,
  img: PreparedImage,
  opts: { expectGeneration: number; position?: number; replaceSongId?: number; onProgress?: (p: UploadProgress) => void; signal?: AbortSignal },
): Promise<UploadOutcome> {
  const started = performance.now();
  const signal = opts.signal ?? client.uploadSignal;
  if (signal?.aborted) throw new DOMException("Upload cancelled", "AbortError");
  const progress = (p: UploadProgress) => {
    opts.onProgress?.(p);
    if (signal?.aborted) throw new DOMException("Upload cancelled", "AbortError");
  };
  const fast = useFastUpload(client.capabilityFlags, client.negotiatedInfo);
  const companion: CompanionStats = {
    queries: 0, resends: 0, ackResyncBytes: 0, cacheFillMs: 0, fellBackToU: false,
    wallMs: 0, wallBytesPerSecond: 0, songBytes: img.sectorCount * 8192,
    transferPath: "unknown", fastUploadEligible: fast, negotiatedWindow: null,
    negotiations: [], fallbacks: [], st79MaxNextSeq: 0, uSectors: 0, uRetries: 0,
  };
  const transfer = async (start: number, from: number) => {
    const reached = fast && !companion.fellBackToU ? await sendSectorsFast(client, img, from, companion, progress, signal) : from;
    if (reached < img.sectorCount) {
      const st = fast ? await client.uploadStatus() : null;
      if (st && (!st.open || !st.hashValid)) throw new UploadLostError("upload state was lost before fallback");
      await sendSectors(client, st?.startBlock ?? start, st?.nextSeq ?? reached, img, progress, companion);
    }
  };
  const blockCount = img.descriptor.blockCount;
  opts.onProgress?.({ seq: 0, sectorCount: img.sectorCount, bytesSent: 0, phase: "begin" });
  let b = await client.begin(opts.expectGeneration, blockCount, opts.replaceSongId ?? 0);
  if (b.sectorCount !== img.sectorCount || b.blockCount !== blockCount) {
    await client.abort();
    throw new Error(`device reserved ${b.sectorCount} sectors, the song has ${img.sectorCount}`);
  }
  try { await transfer(b.startBlock, 0); }
  catch (e) {
    if (signal?.aborted) { await client.abort().catch(() => {}); throw e; }
    if (!(e instanceof UploadLostError)) throw e;
    await client.abort();
    b = await client.begin(opts.expectGeneration, blockCount, opts.replaceSongId ?? 0);
    if (b.sectorCount !== img.sectorCount || b.blockCount !== blockCount) { await client.abort(); throw new Error("invalid restarted reservation"); }
    // A lost hash state restarts once, using the proven U path.
    recordFallback(companion, 0, "Upload state or hash state was lost; restarted with verified-sector U");
    await sendSectors(client, b.startBlock, 0, img, progress, companion);
  }
  opts.onProgress?.({ seq: img.sectorCount, sectorCount: img.sectorCount, bytesSent: img.sectorCount * 8192, phase: "committing" });
  const desc = buildDescriptor({ ...img.descriptor, songId: 0, startBlock: 0, addedGeneration: 0 });
  let c;
  try {
    c = await client.commit(opts.position ?? APPEND_POSITION, desc);
  } catch (e) {
    if (e instanceof LibraryError && e.is("INCOMPLETE")) {
      const st = await client.uploadStatus();
      if (!st.open || !st.hashValid) {
        await client.abort();
        throw e;
      }
      await transfer(st.startBlock, st.nextSeq);
      c = await client.commit(opts.position ?? APPEND_POSITION, desc);
    } else {
      if (e instanceof LibraryError && e.is("VERIFY_FAILED")) await client.abort().catch(() => {});
      throw e;
    }
  }
  companion.wallMs = performance.now() - started;
  companion.wallBytesPerSecond = companion.songBytes * 1000 / Math.max(1, companion.wallMs);
  companion.transferPath = companion.uSectors > 0
    ? companion.st79MaxNextSeq > 0 ? "mixed-st79-u" : "u"
    : companion.st79MaxNextSeq === img.sectorCount ? "st79" : "unknown";
  let stats: UploadStats | null = null;
  let xstats: XStats | null = null;
  try {
    stats = await client.stats();
  } catch { /* diagnostics only */ }
  // Bit 13 is informational for older firmware: never probe new commands there.
  if ((client.capabilityFlags & CAP_FLAG.FAST_UPLOAD) !== 0) {
    try { xstats = await client.xstats(); } catch { /* existing STATS remains available */ }
  }
  const outcome = { ...c, stats, xstats, companion };
  client.lastUpload = outcome;
  if (xstats) recordMeasuredRate(xstats.totalBytesPerSecond);
  opts.onProgress?.({ seq: img.sectorCount, sectorCount: img.sectorCount, bytesSent: img.sectorCount * 8192, phase: "done" });
  return outcome;
}

/* ---------- lost reply (§4: all-or-nothing) ---------- */

/**
 * Run a mutating command. If its reply is lost, INFO decides: a different
 * generation means it was applied.
 */
export async function mutate<T>(
  client: LibraryClient,
  knownGeneration: number,
  fn: () => Promise<T>,
): Promise<{ applied: true; value: T | null; generation: number | null }> {
  try {
    return { applied: true, value: await fn(), generation: null };
  } catch (e) {
    if (!(e instanceof LinkError)) throw e;
    const info = await client.info();
    if (info.generation !== knownGeneration) return { applied: true, value: null, generation: info.generation };
    throw e;
  }
}

/* ---------- batch (§7.4) ---------- */

export interface QueueItem {
  localId: string;
  position: number;
}
export interface QueueStore {
  load(key: string): QueueItem[];
  save(key: string, items: QueueItem[]): void;
}
export function memoryQueue(): QueueStore & { map: Map<string, QueueItem[]> } {
  const map = new Map<string, QueueItem[]>();
  return { map, load: (k) => map.get(k) ?? [], save: (k, v) => void (v.length ? map.set(k, v) : map.delete(k)) };
}

export interface BatchSong extends LocalSongRef {
  title: string;
  image: () => Promise<PreparedImage>;
}

export interface BatchEvent {
  kind: "start" | "progress" | "committed" | "skipped" | "stopped";
  localId?: string;
  message?: string;
  songBytesSent?: number;
  committedBytes: number;
  totalBytes: number;
  songId?: number;
}

/** Largest first when the queue is more than half the free space (§7.4). */
export function orderQueue<T extends { blockCount: number }>(songs: T[], freeBlocks: number): T[] {
  const total = songs.reduce((n, s) => n + s.blockCount, 0);
  return total > freeBlocks / 2 ? [...songs].sort((a, b) => b.blockCount - a.blockCount) : songs;
}

export async function runBatch(
  client: LibraryClient,
  songs: BatchSong[],
  opts: {
    key: string;
    queue: QueueStore;
    generation: number;
    freeBlocks: number;
    onDevice: Set<string>; // contentId hex already on the device
    onEvent?: (e: BatchEvent) => void;
    onCommitted?: (localId: string, songId: number) => void;
  },
): Promise<{ generation: number; committed: string[]; skipped: { localId: string; reason: string }[]; stopped: string | null; stats: UploadStats | null }> {
  const ordered = orderQueue(songs, opts.freeBlocks);
  let remaining: QueueItem[] = ordered.map((s) => ({ localId: s.localId, position: APPEND_POSITION }));
  opts.queue.save(opts.key, remaining);
  const totalBytes = ordered.reduce((n, s) => n + s.blockCount * 512, 0);
  let committedBytes = 0;
  let generation = opts.generation;
  const committed: string[] = [];
  const skipped: { localId: string; reason: string }[] = [];
  let lastStats: UploadStats | null = null;
  const drop = (id: string) => {
    remaining = remaining.filter((q) => q.localId !== id);
    opts.queue.save(opts.key, remaining);
  };
  for (const s of ordered) {
    if (opts.onDevice.has(contentIdHex(s.contentId))) {
      skipped.push({ localId: s.localId, reason: "already on device" });
      opts.onEvent?.({ kind: "skipped", localId: s.localId, message: "Already on this SP-1", committedBytes, totalBytes });
      drop(s.localId);
      continue;
    }
    opts.onEvent?.({ kind: "start", localId: s.localId, committedBytes, totalBytes });
    try {
      const img = await s.image();
      const out = await uploadSong(client, img, {
        expectGeneration: generation,
        onProgress: (p) => opts.onEvent?.({ kind: "progress", localId: s.localId, songBytesSent: p.bytesSent, committedBytes, totalBytes }),
      });
      generation = out.generation;
      lastStats = out.stats;
      committedBytes += s.blockCount * 512;
      committed.push(s.localId);
      opts.onDevice.add(contentIdHex(s.contentId));
      opts.onCommitted?.(s.localId, out.songId);
      drop(s.localId);
      opts.onEvent?.({ kind: "committed", localId: s.localId, songId: out.songId, committedBytes, totalBytes });
    } catch (e) {
      if (e instanceof LibraryError && e.is("NO_SPACE")) {
        const d = noSpaceDetail(e);
        const reason = noSpaceMessage(s.blockCount, d.freeBlocks, d.largestFreeBlocks);
        skipped.push({ localId: s.localId, reason });
        drop(s.localId);
        opts.onEvent?.({ kind: "skipped", localId: s.localId, message: reason, committedBytes, totalBytes });
        continue;
      }
      const reason =
        e instanceof LibraryError && e.is("FULL") ? "The SP-1 already holds 64 songs. Delete a song first."
        : e instanceof LibraryError && e.is("STALE") ? "The SP-1 changed since it was read. Refresh and try again."
        : e instanceof Error ? e.message : String(e);
      opts.onEvent?.({ kind: "stopped", localId: s.localId, message: reason, committedBytes, totalBytes });
      return { generation, committed, skipped, stopped: reason, stats: lastStats };
    }
  }
  return { generation, committed, skipped, stopped: null, stats: lastStats };
}

/** After a reconnect: what is still to do, skipping songs now on the device. */
export function resumable(queue: QueueItem[], localOnDevice: Map<string, number>): QueueItem[] {
  return queue.filter((q) => !localOnDevice.has(q.localId));
}
