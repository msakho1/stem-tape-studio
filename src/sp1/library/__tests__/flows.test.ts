import { describe, expect, it } from "vitest";
import { LibraryClient, LibraryError, LinkError } from "../client";
import { MockLibraryDevice, planarStemChecksums } from "../mockDevice";
import {
  evaluateLibrary, screenFor, syncDevice, memoryCache, matchSongs, uploadSong, runBatch, memoryQueue, mutate,
  noSpaceMessage, resumable, type PreparedImage, type BatchSong,
} from "../flows";
import { LIB_MODE, INIT_FLAG, blockCountForFrames, contentIdHex, L_CMD } from "../frame";
import { sha256 } from "../sha256";
import { songChecksumFromStems } from "../../pcm16";
import { CAP_FLAG, REQUIRED_CAP_FLAGS, STEM_TAPE_FIRMWARE_ID } from "../../stemTapeFormat";
import type { StemTapeCapabilities } from "../../compatibility";
import { evaluate } from "../../compatibility";
import { MockSp1 } from "../../__tests__/mockSerial";

const noSleep = { sleep: async () => {} };

function makeImage(sectors: number, seed: number, title = `Song ${seed}`): PreparedImage & { contentId: Uint8Array; bytes: Uint8Array } {
  const frames = sectors * 510 - 7;
  const bytes = new Uint8Array(sectors * 8192);
  let x = seed * 2654435761;
  for (let i = 0; i < bytes.length; i++) { x = (x * 1103515245 + 12345) >>> 0; bytes[i] = x >>> 24; }
  const stems = planarStemChecksums(bytes, sectors, frames);
  const contentId = sha256(bytes).subarray(0, 16);
  return {
    frames, sectorCount: sectors, bytes, contentId,
    sector: async (s) => bytes.subarray(s * 8192, (s + 1) * 8192),
    descriptor: {
      blockCount: blockCountForFrames(frames), frames, sectorCount: sectors, sampleRate: 48000, channels: 2, bitDepth: 16,
      bpmQ8: 120 * 256, downbeatFrame: 0, originalFrames: [frames, frames, frames, frames], stemChecksums: stems,
      songChecksum: songChecksumFromStems(stems), formatMajor: 1, formatMinor: 3, contentId, title, artist: "Mounir",
    },
  };
}
function batchSong(img: ReturnType<typeof makeImage>, id: string): BatchSong {
  return { localId: id, title: img.descriptor.title, contentId: img.contentId, songChecksum: img.descriptor.songChecksum, frames: img.frames, blockCount: img.descriptor.blockCount, image: async () => img };
}
function lib(o: ConstructorParameters<typeof MockLibraryDevice>[0] = {}) {
  const dev = new MockLibraryDevice(o);
  return { dev, client: new LibraryClient(dev, noSleep) };
}
function caps(flags: number): StemTapeCapabilities {
  return { firmwareId: STEM_TAPE_FIRMWARE_ID, flags, formatMinor: 3 } as StemTapeCapabilities;
}

describe("capability branching (§2)", () => {
  it("flag bit 12 clear → legacy firmware; set → multi-song; never inferred otherwise", () => {
    expect(CAP_FLAG.MULTI_SONG).toBe(0x1000);
    expect(evaluateLibrary(caps(REQUIRED_CAP_FLAGS))).toEqual({ kind: "legacy-firmware" });
    expect(evaluateLibrary(caps(REQUIRED_CAP_FLAGS | CAP_FLAG.MULTI_SONG))).toEqual({ kind: "multi-song" });
    expect(evaluateLibrary(null)).toEqual({ kind: "not-stem-tape" });
    expect(screenFor({ kind: "legacy-firmware" }, null)).toBe("legacy-firmware");
    expect(screenFor({ kind: "multi-song" }, LIB_MODE.LEGACY)).toBe("v13-storage");
    expect(screenFor({ kind: "multi-song" }, LIB_MODE.LIBRARY)).toBe("library");
    expect(screenFor({ kind: "multi-song" }, LIB_MODE.CORRUPT)).toBe("corrupt");
    expect(screenFor({ kind: "multi-song" }, LIB_MODE.UNAVAILABLE)).toBe("unavailable");
  });
  it("evaluate() still refuses a library device (formatMinor 4) — single-song writer stays away", () => {
    const real = new MockSp1({ stemTape: true }).capabilities;
    expect(evaluate(real).writable).toBe(true);
    const lib4 = { ...real, flags: real.flags | CAP_FLAG.MULTI_SONG, formatMinor: 4 };
    expect(evaluate(lib4).writable).toBe(false);
    expect(evaluate({ ...real, flags: real.flags | CAP_FLAG.MULTI_SONG }).writable).toBe(true);
  });
});

describe("client framing paths", () => {
  it("'E' (framing lost) → resend once, then succeeds", async () => {
    let n = 0;
    const { dev, client } = lib({ onRequest: () => (n++ === 0 ? "framing" : undefined) });
    const info = await client.info();
    expect(info.mode).toBe(LIB_MODE.LIBRARY);
    expect(dev.received.filter((b) => b === L_CMD)).toHaveLength(2);
  });
  it("lost reply → LinkError; INFO generation change proves the command was applied", async () => {
    const { dev, client } = lib();
    const img = makeImage(2, 1);
    await uploadSong(client, img, { expectGeneration: 0 });
    const g = (await client.info()).generation;
    const ids = (await client.list()).ids;
    let drop = true;
    (dev as unknown as { o: { onRequest: (op: number) => "drop" | void } }).o.onRequest = (op) => (op === 0x08 && drop ? ((drop = false), "drop") : undefined);
    await expect(client.remove(g, ids[0]!)).rejects.toBeInstanceOf(LinkError);
    drop = true;
    const r = await mutate(client, g, () => client.remove(g, ids[0]!));
    expect(r.applied).toBe(true);
    expect(r.generation).not.toBe(g);
    expect((await client.list()).ids).toEqual([]);
  });
});

describe("sync, cache and matching (§7.1)", () => {
  it("generation cache hit skips LIST/GET; selection always comes from INFO", async () => {
    const { dev, client } = lib();
    await uploadSong(client, makeImage(2, 1), { expectGeneration: 0 });
    await uploadSong(client, makeImage(2, 2), { expectGeneration: dev.generation });
    const cache = memoryCache();
    const a = await syncDevice(client, cache, "k");
    expect(a).toMatchObject({ fromCache: false, listed: true, fetched: [1, 2] });
    client.sent = [];
    await client.select(2);
    client.sent = [];
    const b = await syncDevice(client, cache, "k");
    expect(b.fromCache).toBe(true);
    expect(b.selectedSongId).toBe(2);
    expect(client.sent).toEqual([0x01]); // INFO only
    // a change elsewhere: only the new id is fetched
    await uploadSong(client, makeImage(2, 3), { expectGeneration: dev.generation });
    const c = await syncDevice(client, cache, "k");
    expect(c.fetched).toEqual([3]);
  });
  it("matches by contentId, and an adopted v1.3 song (zero contentId) by songChecksum + frames", async () => {
    const { client } = lib({ legacySongBlocks: 96 });
    await client.init(INIT_FLAG.ADOPT_LEGACY);
    const img = makeImage(2, 9);
    await uploadSong(client, img, { expectGeneration: (await client.info()).generation });
    const s = await syncDevice(client, memoryCache(), "k");
    const adopted = s.songs[0]!.descriptor;
    const m = matchSongs(s.songs, [
      { localId: "new", contentId: img.contentId, songChecksum: 0, frames: 0, blockCount: 32 },
      { localId: "old", contentId: new Uint8Array(16).fill(1), songChecksum: adopted.songChecksum, frames: adopted.frames, blockCount: 96 },
      { localId: "absent", contentId: new Uint8Array(16).fill(2), songChecksum: 5, frames: 5, blockCount: 16 },
    ]);
    expect(m.localOnDevice.get("old")).toBe(1);
    expect(m.localOnDevice.get("new")).toBe(2);
    expect(m.localOnDevice.has("absent")).toBe(false);
  });
});

describe("upload / replace / delete / reorder / select against the mock", () => {
  it("upload: device assigns id + address; replace keeps id and position", async () => {
    const { dev, client } = lib();
    const a = await uploadSong(client, makeImage(3, 1), { expectGeneration: 0 });
    const b = await uploadSong(client, makeImage(2, 2), { expectGeneration: dev.generation });
    expect([a.songId, b.songId]).toEqual([1, 2]);
    const r = await uploadSong(client, makeImage(2, 3, "Replaced"), { expectGeneration: dev.generation, replaceSongId: 1 });
    expect(r.songId).toBe(1);
    expect(r.position).toBe(0);
    expect((await client.get(1)).descriptor.title).toBe("Replaced");
    expect(r.stats?.sectorsOk).toBe(2);
  });
  it("STALE on delete/reorder with an old generation; reorder sends ids only", async () => {
    const { dev, client } = lib();
    await uploadSong(client, makeImage(1, 1), { expectGeneration: 0 });
    const old = dev.generation;
    await uploadSong(client, makeImage(1, 2), { expectGeneration: old });
    await expect(client.reorder(old, [2, 1])).rejects.toSatisfy((e: LibraryError) => e.is("STALE"));
    await expect(client.remove(old, 1)).rejects.toSatisfy((e: LibraryError) => e.is("STALE"));
    const flashBefore = dev.flash.size;
    await client.reorder(dev.generation, [2, 1]);
    expect(dev.order).toEqual([2, 1]);
    expect(dev.flash.size).toBe(flashBefore);
    await expect(client.reorder(dev.generation, [2, 2])).rejects.toSatisfy((e: LibraryError) => e.is("BAD_ORDER"));
  });
  it("deleting the selected song selects the song now at that position (last if it was last)", async () => {
    const { dev, client } = lib();
    for (let i = 1; i <= 3; i++) await uploadSong(client, makeImage(1, i), { expectGeneration: dev.generation });
    await client.select(2);
    await client.remove(dev.generation, 2);
    expect((await client.info()).selectedSongId).toBe(3);
    await client.remove(dev.generation, 3);
    expect((await client.info()).selectedSongId).toBe(1);
  });
  it("NO_SPACE: not enough in total vs fragmented", async () => {
    // pool 160 blocks = 10 sectors
    const { dev, client } = lib({ totalBlocks: 160 });
    for (let i = 1; i <= 3; i++) await uploadSong(client, makeImage(3, i), { expectGeneration: dev.generation });
    // free: 16 blocks at end. Delete the middle song → free 48 + 16 = 64 total, largest 48
    await client.remove(dev.generation, 2);
    const err = await uploadSong(client, makeImage(4, 9), { expectGeneration: dev.generation }).catch((e) => e as LibraryError);
    expect(err).toBeInstanceOf(LibraryError);
    expect((err as LibraryError).is("NO_SPACE")).toBe(true);
    const { noSpaceDetail } = await import("../client");
    const d = noSpaceDetail(err as LibraryError);
    expect(d).toEqual({ freeBlocks: 64, largestFreeBlocks: 48 });
    expect(noSpaceMessage(64, d.freeBlocks, d.largestFreeBlocks)).toMatch(/split into pieces/);
    expect(noSpaceMessage(96, d.freeBlocks, d.largestFreeBlocks)).toBe("Not enough space. Free 16,384 bytes.");
  });
  it("FULL at 64 songs", async () => {
    const { dev, client } = lib({ totalBlocks: 16 * 70 });
    for (let i = 0; i < 64; i++) await uploadSong(client, makeImage(1, i + 1), { expectGeneration: dev.generation });
    await expect(uploadSong(client, makeImage(1, 99), { expectGeneration: dev.generation })).rejects.toSatisfy((e: LibraryError) => e.is("FULL"));
  });
  it("VERIFY_FAILED aborts the upload and leaves the library unchanged", async () => {
    const { dev, client } = lib({ corruptFlash: true });
    const g = dev.generation;
    await expect(uploadSong(client, makeImage(2, 1), { expectGeneration: g })).rejects.toSatisfy((e: LibraryError) => e.is("VERIFY_FAILED"));
    expect(dev.upload).toBeNull();
    expect(dev.order).toEqual([]);
    expect(dev.generation).toBe(g);
  });
  it("INCOMPLETE → UPLOAD_STATUS → send the rest → COMMIT", async () => {
    const { dev, client } = lib();
    const img = makeImage(4, 1);
    let skip = true;
    const realSector = img.sector;
    // first pass sends only 2 sectors (simulates sectors the device never accepted)
    const partial: PreparedImage = { ...img, sectorCount: 4, sector: realSector };
    const origWrite = dev.writeSector.bind(dev);
    dev.writeSector = async (seq, dest, payload) => {
      if (skip && seq >= 2) { skip = seq < 3; return { status: 0, verifiedCrc32: (await import("../../crc32")).crc32(payload), retryable: false }; }
      return origWrite(seq, dest, payload);
    };
    const out = await uploadSong(client, partial, { expectGeneration: 0 });
    expect(out.songId).toBe(1);
    expect((await client.verify(1)).state).toBe(1);
  });
});

describe("batch (§7.4)", () => {
  it("interruption after song 2 of 5 keeps songs 1–2 and resumes with 3", async () => {
    const { dev, client } = lib();
    const imgs = [1, 2, 3, 4, 5].map((i) => makeImage(2, i));
    const songs = imgs.map((im, i) => batchSong(im, `L${i + 1}`));
    const queue = memoryQueue();
    let commits = 0;
    const res = await runBatch(client, songs, {
      key: "dev", queue, generation: 0, freeBlocks: 10_000, onDevice: new Set(),
      onCommitted: () => { if (++commits === 2) dev.leaveTransferMode(); },
    });
    expect(res.committed).toEqual(["L1", "L2"]);
    expect(res.stopped).not.toBeNull();
    expect(queue.load("dev").map((q) => q.localId)).toEqual(["L3", "L4", "L5"]);
    // reconnect: library unchanged, finished songs safe
    dev.reenter();
    const s = await syncDevice(client, memoryCache(), "dev");
    expect(s.songs.map((x) => x.descriptor.title)).toEqual(["Song 1", "Song 2"]);
    const m = matchSongs(s.songs, songs);
    const left = resumable(queue.load("dev"), m.localOnDevice);
    const again = await runBatch(client, songs.filter((x) => left.some((q) => q.localId === x.localId)), {
      key: "dev", queue, generation: s.info.generation, freeBlocks: 10_000,
      onDevice: new Set(s.songs.map((x) => contentIdHex(x.descriptor.contentId))),
    });
    expect(again.committed).toEqual(["L3", "L4", "L5"]);
    expect(queue.load("dev")).toEqual([]);
    expect(dev.order).toHaveLength(5);
  });
  it("never uploads a song whose contentId is already on the device; skips NO_SPACE and continues", async () => {
    const { dev, client } = lib({ totalBlocks: 96 });
    const small = makeImage(2, 1);
    const huge = makeImage(8, 2);
    const other = makeImage(2, 3);
    await uploadSong(client, small, { expectGeneration: 0 });
    const res = await runBatch(client, [batchSong(small, "a"), batchSong(huge, "b"), batchSong(other, "c")], {
      key: "k", queue: memoryQueue(), generation: dev.generation, freeBlocks: 64, onDevice: new Set([contentIdHex(small.contentId)]),
    });
    expect(res.skipped.map((s) => s.localId).sort()).toEqual(["a", "b"]);
    expect(res.committed).toEqual(["c"]);
  });
});
