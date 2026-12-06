import { describe, expect, it } from "vitest";
import {
  buildRequest, fromHex, hex, parseReply, parseInfo, parseList, parseUploadStatus, parseVerify, u32Payload, u32s,
  encodeReorder, encodeVerify, OP, LSTATUS, buildDescriptor, parseDescriptor, putUtf8, getUtf8, DESC_OFF, g16,
} from "../frame";
import { MockLibraryDevice } from "../mockDevice";
import { sha256 } from "../sha256";

/** Fixtures copied verbatim from the protocol document §9 / §11. */
const FX = {
  infoReq: "4C 01 00 00 25 B3 83 FE",
  infoRep:
    "6C 01 00 40 00 01 00 01 40 01 00 00 00 01 00 00 00 00 00 00 00 10 10 00 00 00 05 00 00 60 00 00 00 A0 04 00 00 A0 04 00 00 10 15 00 00 00 02 10 00 00 00 50 01 73 74 37 38 00 00 00 00 02 00 00 00 00 00 00 00 62 59 60 CF",
  initReq: "4C 04 04 00 01 00 00 00 1E DE 0E 4A",
  initRep: "6C 04 00 08 00 02 00 00 00 01 00 00 00 FC DD 9D 91",
  beginReq: "4C 05 0C 00 02 00 00 00 50 00 00 00 00 00 00 00 18 41 BC 77",
  beginRep: "6C 05 00 0C 00 70 10 00 00 50 00 00 00 05 00 00 00 A5 41 53 54",
  usReq: "4C 0B 00 00 F3 36 14 F3",
  usRep: "6C 0B 00 14 00 01 01 00 00 70 10 00 00 50 00 00 00 05 00 00 00 00 00 00 00 D7 45 9E 81",
  commitRep: "6C 06 00 0C 00 02 00 00 00 04 00 00 00 01 00 00 00 9C 44 12 45",
  listReq: "4C 02 00 00 7C 0D C5 FC",
  listRep: "6C 02 00 10 00 04 00 00 00 02 00 00 00 01 00 00 00 02 00 00 00 14 AB 11 B5",
  getReq: "4C 03 04 00 02 00 00 00 7E 4F 1C 9D",
  reorderReq: "4C 09 10 00 04 00 00 00 02 00 00 00 02 00 00 00 01 00 00 00 AA BA 7B E8",
  reorderRep: "6C 09 00 04 00 06 00 00 00 88 D9 97 C4",
  selectReq: "4C 0A 04 00 02 00 00 00 AD 0A 84 08",
  selectRep: "6C 0A 00 04 00 00 00 00 00 B7 81 73 6F",
  verifyReq: "4C 0C 08 00 02 00 00 00 40 00 01 00 DE 0D 60 B2",
  verifyRep: "6C 0C 00 0C 00 01 00 00 00 05 00 00 00 05 00 00 00 89 BB F7 85",
  delStaleReq: "4C 08 08 00 01 00 00 00 01 00 00 00 A6 77 85 B6",
  delStaleRep: "6C 08 0F 00 00 CE B0 AC EF",
  delReq: "4C 08 08 00 06 00 00 00 01 00 00 00 BF 7E 40 BC",
  delRep: "6C 08 00 04 00 08 00 00 00 25 AE E2 E8",
  bigReq: "4C 05 0C 00 00 00 00 00 00 6A 18 00 00 00 00 00 1C BF E2 0E",
  bigRep: "6C 05 09 08 00 B0 04 00 00 50 04 00 00 C4 9A 51 65",
};

describe("L frame builder matches every firmware request fixture", () => {
  it.each([
    ["INFO", buildRequest(OP.INFO), FX.infoReq],
    ["INIT adopt", buildRequest(OP.INIT, u32Payload(1)), FX.initReq],
    ["BEGIN", buildRequest(OP.BEGIN, u32Payload(2, 80, 0)), FX.beginReq],
    ["UPLOAD_STATUS", buildRequest(OP.UPLOAD_STATUS), FX.usReq],
    ["LIST", buildRequest(OP.LIST), FX.listReq],
    ["GET 2", buildRequest(OP.GET, u32Payload(2)), FX.getReq],
    ["REORDER [2,1]", buildRequest(OP.REORDER, encodeReorder(4, [2, 1])), FX.reorderReq],
    ["SELECT 2", buildRequest(OP.SELECT, u32Payload(2)), FX.selectReq],
    ["VERIFY", buildRequest(OP.VERIFY, encodeVerify(2, 64, true)), FX.verifyReq],
    ["DELETE stale", buildRequest(OP.DELETE, u32Payload(1, 1)), FX.delStaleReq],
    ["DELETE", buildRequest(OP.DELETE, u32Payload(6, 1)), FX.delReq],
    ["BEGIN too large", buildRequest(OP.BEGIN, u32Payload(0, 0x186a00, 0)), FX.bigReq],
  ])("%s", (_n, built, want) => expect(hex(built)).toBe(want));
});

describe("L reply parser decodes every firmware reply fixture (CRC verified)", () => {
  it("INFO on v1.3 storage", () => {
    const r = parseReply(fromHex(FX.infoRep));
    const i = parseInfo(r.payload);
    expect(i).toMatchObject({
      libProtoVersion: 1, mode: 1, maxSongs: 64, songCount: 1, selectedPosition: 0, selectedSongId: 1, generation: 0,
      poolStartBlock: 4112, totalBlocks: 1280, usedBlocks: 96, freeBlocks: 1184, largestFreeBlocks: 1184,
      deviceBlocks: 5392, blockBytes: 512, blocksPerSector: 16, uploadOpen: false, legacyBlank: false, maxPayload: 336,
      buildTag: "st78", nextSongId: 2,
    });
  });
  it("INIT, BEGIN, UPLOAD_STATUS, COMMIT, LIST, REORDER, SELECT, VERIFY, DELETE, NO_SPACE", () => {
    expect(u32s(parseReply(fromHex(FX.initRep)).payload, 2)).toEqual([2, 1]);
    expect(u32s(parseReply(fromHex(FX.beginRep)).payload, 3)).toEqual([4208, 80, 5]);
    expect(parseUploadStatus(parseReply(fromHex(FX.usRep)).payload)).toEqual({ open: true, hashValid: true, startBlock: 4208, blockCount: 80, nextSeq: 5, replaceSongId: 0 });
    const c = parseReply(fromHex(FX.commitRep)).payload;
    expect([...u32s(c, 2), g16(c, 8)]).toEqual([2, 4, 1]);
    expect(parseList(parseReply(fromHex(FX.listRep)).payload)).toEqual({ generation: 4, ids: [1, 2] });
    expect(u32s(parseReply(fromHex(FX.reorderRep)).payload, 1)).toEqual([6]);
    expect(g16(parseReply(fromHex(FX.selectRep)).payload, 0)).toBe(0);
    expect(parseVerify(parseReply(fromHex(FX.verifyRep)).payload)).toEqual({ state: 1, sectorsDone: 5, sectorsTotal: 5 });
    expect(parseReply(fromHex(FX.delStaleRep))).toMatchObject({ status: LSTATUS.STALE });
    expect(u32s(parseReply(fromHex(FX.delRep)).payload, 1)).toEqual([8]);
    const big = parseReply(fromHex(FX.bigRep));
    expect(big.status).toBe(LSTATUS.NO_SPACE);
    expect(u32s(big.payload, 2)).toEqual([1200, 1104]);
  });
  it("rejects a reply with one flipped CRC bit", () => {
    const b = fromHex(FX.selectRep);
    b[b.length - 1]! ^= 1;
    expect(() => parseReply(b)).toThrow(/CRC/);
  });
});

/** The mock device replays the firmware's own byte sequence (§11). */
describe("mock device reproduces the §11 transcript byte for byte", () => {
  it("INFO → INIT → BEGIN → U×5 → UPLOAD_STATUS → COMMIT → LIST → REORDER → SELECT → VERIFY → DELETE → NO_SPACE", async () => {
    const dev = new MockLibraryDevice({ legacySongBlocks: 96 });
    const rt = async (req: string, n: number) => {
      await dev.write(fromHex(req));
      return hex(await dev.read(n));
    };
    const len = (s: string) => fromHex(s).length;
    expect(await rt(FX.infoReq, len(FX.infoRep))).toBe(FX.infoRep);
    expect(await rt(FX.initReq, len(FX.initRep))).toBe(FX.initRep);
    expect(await rt(FX.beginReq, len(FX.beginRep))).toBe(FX.beginRep);
    // 2077 frames, 5 sectors of zeroed planar audio with valid checksums
    const image = new Uint8Array(5 * 8192);
    for (let s = 0; s < 5; s++) {
      const r = await dev.writeSector(s, 4208 + 16 * s, image.subarray(s * 8192, (s + 1) * 8192));
      expect(r.status).toBe(0);
    }
    expect(await rt(FX.usReq, len(FX.usRep))).toBe(FX.usRep);
    const stems = dev.stemHashes(4208, 5, 2077);
    const { songChecksumFromStems } = await import("../../pcm16");
    const desc = buildDescriptor({
      songId: 0, startBlock: 0, blockCount: 80, frames: 2077, sectorCount: 5, sampleRate: 48000, channels: 2, bitDepth: 16,
      bpmQ8: 26112, downbeatFrame: 0, originalFrames: [2077, 2077, 2077, 2077], stemChecksums: stems,
      songChecksum: songChecksumFromStems(stems), formatMajor: 1, formatMinor: 3, addedGeneration: 0,
      contentId: sha256(image).subarray(0, 16), title: "Test", artist: "",
    });
    const commit = buildRequest(OP.COMMIT, (() => { const p = new Uint8Array(324); p[0] = 0xff; p[1] = 0xff; p.set(desc, 4); return p; })());
    expect(hex(commit.subarray(0, 8))).toBe("4C 06 44 01 FF FF 00 00");
    expect(commit.length).toBe(332);
    expect(hex(desc.subarray(0, 32))).toBe("00 00 00 00 00 00 00 00 50 00 00 00 1D 08 00 00 05 00 00 00 80 BB 00 00 02 00 10 00 00 66 00 00");
    await dev.write(commit);
    expect(hex(await dev.read(len(FX.commitRep)))).toBe(FX.commitRep);
    expect(await rt(FX.listReq, len(FX.listRep))).toBe(FX.listRep);
    await dev.write(fromHex(FX.getReq));
    const get = parseReply(await dev.read(5 + 324 + 4));
    expect(hex(get.payload.subarray(0, 16))).toBe("01 00 00 00 02 00 00 00 70 10 00 00 50 00 00 00");
    expect(await rt(FX.reorderReq, len(FX.reorderRep))).toBe(FX.reorderRep);
    expect(await rt(FX.selectReq, len(FX.selectRep))).toBe(FX.selectRep);
    expect(await rt(FX.verifyReq, len(FX.verifyRep))).toBe(FX.verifyRep);
    expect(await rt(FX.delStaleReq, len(FX.delStaleRep))).toBe(FX.delStaleRep);
    expect(await rt(FX.delReq, len(FX.delRep))).toBe(FX.delRep);
    expect(await rt(FX.bigReq, len(FX.bigRep))).toBe(FX.bigRep);
  });
});

describe("descriptor + text", () => {
  it("round-trips and truncates UTF-8 on a code-point boundary", () => {
    const b = new Uint8Array(8);
    putUtf8(b, 0, 8, "abcdeé€"); // 'é' = 2 bytes, '€' = 3 — only "abcdeé" (7 bytes) fits
    expect(getUtf8(b, 0, 8)).toBe("abcdeé");
    const d = buildDescriptor({
      songId: 0, startBlock: 0, blockCount: 16, frames: 510, sectorCount: 1, sampleRate: 48000, channels: 2, bitDepth: 16, bpmQ8: 0,
      downbeatFrame: 0, originalFrames: [510, 510, 510, 510], stemChecksums: [1, 2, 3, 4], songChecksum: 9, formatMajor: 1, formatMinor: 3,
      addedGeneration: 0, contentId: new Uint8Array(16).fill(7), title: "x".repeat(200), artist: "Ünïcode",
    });
    const p = parseDescriptor(d);
    expect(p.title.length).toBe(96);
    expect(p.artist).toBe("Ünïcode");
    d[DESC_OFF.title] = 0x41;
    expect(() => parseDescriptor(d)).toThrow(/CRC/);
  });
  it("SHA-256 matches the FIPS test vector", () => {
    expect(hex(sha256(new TextEncoder().encode("abc"))).replace(/ /g, "").toLowerCase())
      .toBe("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  });
});
