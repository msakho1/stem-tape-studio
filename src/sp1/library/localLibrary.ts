/**
 * Persistent local library of prepared songs (IndexedDB "stem-tape-library").
 * Each entry keeps its planar image as 512 KiB chunks so the whole image is
 * never held in memory. `contentId` = first 16 bytes of SHA-256(image).
 */
import type { PrepStorage, PreparedManifest } from "../preparation";
import { SECTORS_PER_CHUNK } from "../preparation";
import type { CanonicalSong } from "../song";
import { stemChecksums16, songChecksumFromStems } from "../pcm16";
import { Sha256 } from "./sha256";
import { blockCountForFrames, contentIdHex, type SongDescriptor } from "./frame";
import type { BatchSong, PreparedImage, DeviceCacheEntry, DeviceCacheStore, QueueItem, QueueStore } from "./flows";

export interface LocalSong {
  localId: string; // = contentId hex
  contentIdHex: string;
  title: string;
  artist: string;
  bpm: number;
  downbeatFrame: number;
  frames: number;
  durationSeconds: number;
  sectorCount: number;
  blockCount: number;
  originalFrames: number[];
  stemChecksums: number[];
  songChecksum: number;
  chunkCount: number;
  addedAt: number;
  /** Newly prepared audio stays out of the visible library until device commit. */
  pendingUpload?: boolean;
}

export interface LibraryStore {
  list(): Promise<LocalSong[]>;
  get(id: string): Promise<LocalSong | null>;
  put(song: LocalSong): Promise<void>;
  putChunk(id: string, n: number, bytes: Uint8Array): Promise<void>;
  getChunk(id: string, n: number): Promise<Uint8Array | null>;
  remove(id: string): Promise<void>;
}

export function memoryLibrary(): LibraryStore {
  const songs = new Map<string, LocalSong>();
  const chunks = new Map<string, Uint8Array>();
  return {
    async list() { return [...songs.values()].sort((a, b) => a.addedAt - b.addedAt); },
    async get(id) { return songs.get(id) ?? null; },
    async put(s) { songs.set(s.localId, s); },
    async putChunk(id, n, b) { chunks.set(`${id}#${n}`, b); },
    async getChunk(id, n) { return chunks.get(`${id}#${n}`) ?? null; },
    async remove(id) {
      songs.delete(id);
      for (const k of [...chunks.keys()]) if (k.startsWith(`${id}#`)) chunks.delete(k);
    },
  };
}

function req<T>(r: IDBRequest): Promise<T> {
  return new Promise((res, rej) => {
    r.onsuccess = () => res(r.result as T);
    r.onerror = () => rej(r.error);
  });
}

export function browserLibrary(): LibraryStore {
  if (typeof indexedDB === "undefined") return memoryLibrary();
  let dbp: Promise<IDBDatabase> | null = null;
  const db = () =>
    (dbp ??= new Promise((resolve, reject) => {
      const r = indexedDB.open("stem-tape-library", 1);
      r.onupgradeneeded = () => {
        if (!r.result.objectStoreNames.contains("songs")) r.result.createObjectStore("songs");
        if (!r.result.objectStoreNames.contains("chunks")) r.result.createObjectStore("chunks");
      };
      r.onsuccess = () => resolve(r.result);
      r.onerror = () => reject(r.error);
    }));
  const store = async (name: string, mode: IDBTransactionMode) => (await db()).transaction(name, mode).objectStore(name);
  return {
    async list() {
      const all = await req<LocalSong[]>((await store("songs", "readonly")).getAll());
      return all.sort((a, b) => a.addedAt - b.addedAt);
    },
    async get(id) { return (await req<LocalSong | undefined>((await store("songs", "readonly")).get(id))) ?? null; },
    async put(s) { await req((await store("songs", "readwrite")).put(s, s.localId)); },
    async putChunk(id, n, b) { await req((await store("chunks", "readwrite")).put(b, `${id}#${n}`)); },
    async getChunk(id, n) {
      const v = await req<Uint8Array | undefined>((await store("chunks", "readonly")).get(`${id}#${n}`));
      return v ? new Uint8Array(v) : null;
    },
    async remove(id) {
      const s = await store("chunks", "readwrite");
      await req(s.delete(IDBKeyRange.bound(`${id}#`, `${id}#\uffff`)));
      await req((await store("songs", "readwrite")).delete(id));
    },
  };
}

/**
 * Copy a freshly prepared song into the library. Reads the prep chunks once,
 * hashing as it goes. Returns the existing entry if the same image is there.
 */
export async function addPreparedSong(
  lib: LibraryStore,
  prep: PrepStorage,
  manifest: PreparedManifest,
  song: CanonicalSong,
  artist = "",
): Promise<LocalSong> {
  const h = new Sha256();
  const chunks: Uint8Array[] = [];
  for (let n = 0; n < manifest.chunkCount; n++) {
    const c = await prep.getChunk(manifest.fingerprint, n);
    if (!c) throw new Error("prepared audio is missing a chunk — prepare the song again");
    h.update(c);
    chunks.push(c);
  }
  const id = contentIdHex(h.digest().subarray(0, 16));
  const existing = await lib.get(id);
  if (existing) return existing;
  for (let n = 0; n < chunks.length; n++) await lib.putChunk(id, n, chunks[n]!);
  const stemChecksums = stemChecksums16(song);
  const entry: LocalSong = {
    localId: id,
    contentIdHex: id,
    title: song.metadata.title,
    artist: artist || song.metadata.artist,
    bpm: song.metadata.bpm,
    downbeatFrame: Math.min(song.frames - 1, Math.max(0, Math.round(song.metadata.downbeatSeconds * 48000))),
    frames: song.frames,
    durationSeconds: song.frames / 48000,
    sectorCount: manifest.sectorCount,
    blockCount: blockCountForFrames(song.frames),
    originalFrames: song.stems.map((s) => s.originalFrames),
    stemChecksums,
    songChecksum: songChecksumFromStems(stemChecksums),
    chunkCount: manifest.chunkCount,
    addedAt: Date.now(),
    pendingUpload: true,
  };
  await lib.put(entry);
  return entry;
}

export function contentIdBytes(hexId: string): Uint8Array {
  const out = new Uint8Array(16);
  for (let i = 0; i < 16; i++) out[i] = parseInt(hexId.slice(2 * i, 2 * i + 2), 16) || 0;
  return out;
}

export function descriptorFor(s: LocalSong): PreparedImage["descriptor"] {
  return {
    blockCount: s.blockCount,
    frames: s.frames,
    sectorCount: s.sectorCount,
    sampleRate: 48000,
    channels: 2,
    bitDepth: 16,
    bpmQ8: s.bpm > 0 ? Math.round(s.bpm * 256) : 0,
    downbeatFrame: s.downbeatFrame,
    originalFrames: s.originalFrames,
    stemChecksums: s.stemChecksums,
    songChecksum: s.songChecksum,
    formatMajor: 1,
    formatMinor: 3,
    contentId: contentIdBytes(s.contentIdHex),
    title: s.title,
    artist: s.artist,
  } satisfies Omit<SongDescriptor, "songId" | "startBlock" | "addedGeneration">;
}

/** Sector reader over stored chunks; keeps one chunk in memory. */
export function imageFor(lib: LibraryStore, s: LocalSong): PreparedImage {
  let cached: { n: number; bytes: Uint8Array } | null = null;
  return {
    frames: s.frames,
    sectorCount: s.sectorCount,
    descriptor: descriptorFor(s),
    async sectors(from, count) {
      const out = new Uint8Array(count * 8192);
      for (let copied = 0; copied < count;) {
        const seq = from + copied;
        const n = Math.floor(seq / SECTORS_PER_CHUNK);
        if (!cached || cached.n !== n) {
          const bytes = await lib.getChunk(s.localId, n);
          if (!bytes) throw new Error(`“${s.title}” is missing stored audio — prepare it again`);
          cached = { n, bytes };
        }
        const available = Math.min(count - copied, SECTORS_PER_CHUNK - seq % SECTORS_PER_CHUNK);
        const off = seq % SECTORS_PER_CHUNK * 8192;
        const run = cached.bytes.subarray(off, off + available * 8192);
        if (run.length !== available * 8192) throw new Error("short stored audio chunk");
        out.set(run, copied * 8192); copied += available;
      }
      return out;
    },
    async sector(seq) {
      const n = Math.floor(seq / SECTORS_PER_CHUNK);
      if (!cached || cached.n !== n) {
        const bytes = await lib.getChunk(s.localId, n);
        if (!bytes) throw new Error(`“${s.title}” is missing stored audio — prepare it again`);
        cached = { n, bytes };
      }
      const off = (seq % SECTORS_PER_CHUNK) * 8192;
      return cached.bytes.subarray(off, off + 8192);
    },
  };
}

export function batchSongFor(lib: LibraryStore, s: LocalSong): BatchSong {
  return {
    localId: s.localId,
    title: s.title,
    contentId: contentIdBytes(s.contentIdHex),
    songChecksum: s.songChecksum,
    frames: s.frames,
    blockCount: s.blockCount,
    image: async () => imageFor(lib, s),
  };
}

/* ---------- small persistent stores (localStorage) ---------- */


function ls(): Storage | null {
  try {
    return typeof localStorage === "undefined" ? null : localStorage;
  } catch {
    return null;
  }
}

/** Descriptor cache keyed by device; contentId stored as hex. */
export function browserDeviceCache(): DeviceCacheStore {
  const k = (key: string) => `stem-tape-lib-cache:${key}`;
  return {
    load(key) {
      const raw = ls()?.getItem(k(key));
      if (!raw) return null;
      try {
        const e = JSON.parse(raw) as DeviceCacheEntry & { descriptors: Record<number, SongDescriptor & { contentId: unknown }> };
        for (const d of Object.values(e.descriptors)) d.contentId = contentIdBytes(String(d.contentId));
        return e;
      } catch {
        return null;
      }
    },
    save(key, e) {
      const plain = { ...e, descriptors: Object.fromEntries(Object.entries(e.descriptors).map(([id, d]) => [id, { ...d, contentId: contentIdHex(d.contentId) }])) };
      ls()?.setItem(k(key), JSON.stringify(plain));
    },
    clear(key) {
      ls()?.removeItem(k(key));
    },
  };
}

export function browserQueue(): QueueStore {
  const k = (key: string) => `stem-tape-lib-queue:${key}`;
  return {
    load(key) {
      try {
        return JSON.parse(ls()?.getItem(k(key)) ?? "[]") as QueueItem[];
      } catch {
        return [];
      }
    },
    save(key, items) {
      if (items.length) ls()?.setItem(k(key), JSON.stringify(items));
      else ls()?.removeItem(k(key));
    },
  };
}
