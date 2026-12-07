/**
 * Library `L` client: one request, one reply, over the existing transfer-mode
 * link. Every round trip runs under the session's CommandLock so the 7 s
 * keep-alive ping can never interleave with a frame.
 */
import {
  buildRequest, L_FRAMING_LOST, L_REPLY, LSTATUS, LSTATUS_NAME, OP, timeoutFor, g16, g32,
  parseReply, parseInfo, parseList, parseDescriptor, parseUploadStatus, parseVerify, parseStats,
  u32Payload, u32s, encodeCommit, encodeReorder, encodeVerify, DESCRIPTOR_BYTES,
  encodeStreamOpen, parseStreamOpen, parseXStats,
  type StreamOpen, type XStats, type LibInfo, type SongDescriptor, type UploadStatus, type VerifyProgress, type UploadStats,
} from "./frame";
import { FU_CLOSE, streamSectors, type StreamResult } from "./stream";
import type { PreparedImage } from "./flows";

/** The minimum the client needs from Sp1Transport / Sp1Session. */
export interface LibraryLink {
  write(bytes: Uint8Array): Promise<void>;
  read(n: number, timeoutMs: number): Promise<Uint8Array>;
  readAvailable(timeoutMs: number): Promise<Uint8Array>;
  drain(): void;
  /** Serialize with every other command on the port. */
  run<T>(fn: () => Promise<T>): Promise<T>;
  /** Existing bulk `U` round trip. Returns the device status + verified CRC. */
  writeSector(seq: number, destBlock: number, payload: Uint8Array): Promise<{ status: number; verifiedCrc32: number; retryable: boolean }>;
  /** `P` probe — true when the device is still in transfer mode. */
  ping(): Promise<boolean>;
}

export class LibraryError extends Error {
  constructor(public op: number, public status: number, public payload: Uint8Array) {
    super(`L op 0x${op.toString(16)} → ${LSTATUS_NAME[status] ?? `status ${status}`}`);
  }
  is(name: keyof typeof LSTATUS): boolean {
    return this.status === LSTATUS[name];
  }
}

/** The link failed (timeout, bad CRC, disconnect) — the outcome is unknown. */
export class LinkError extends Error {}

export interface CallOptions {
  sleep?: (ms: number) => Promise<void>;
}

const defaultSleep = (ms: number) => new Promise<void>((r) => setTimeout(r, ms));

export class LibraryClient {
  /** Bytes written per op — lets tests prove `L` is never sent to old firmware. */
  sent: number[] = [];
  capabilityFlags = 0;
  streamRxChunk = 0;
  uploadSignal: AbortSignal | undefined;
  negotiatedInfo: LibInfo | null = null;
  lastUpload: import("./flows").UploadOutcome | null = null;
  constructor(private link: LibraryLink, private opts: CallOptions = {}) {}

  /** Raw round trip; returns the OK payload or throws LibraryError / LinkError. */
  async call(op: number, payload?: Uint8Array): Promise<Uint8Array> {
    const req = buildRequest(op, payload);
    const timeout = timeoutFor(op);
    const sleep = this.opts.sleep ?? defaultSleep;
    return this.link.run(async () => {
      for (let attempt = 0; attempt < 2; attempt++) {
        this.sent.push(op);
        await this.link.write(req);
        let first: number;
        try {
          first = (await this.link.read(1, timeout))[0]!;
        } catch (e) {
          this.link.drain();
          throw new LinkError(e instanceof Error ? e.message : String(e));
        }
        if (first === L_FRAMING_LOST) {
          await sleep(50);
          this.link.drain();
          continue; // resend once
        }
        if (first !== L_REPLY) {
          this.link.drain();
          throw new LinkError(`unexpected reply byte 0x${first.toString(16)}`);
        }
        try {
          const head = await this.link.read(4, timeout);
          const len = g16(head, 2);
          const rest = await this.link.read(len + 4, timeout);
          const frame = new Uint8Array(5 + len + 4);
          frame[0] = L_REPLY;
          frame.set(head, 1);
          frame.set(rest, 5);
          const r = parseReply(frame);
          if (r.op !== op) throw new Error(`reply op 0x${r.op.toString(16)} does not echo 0x${op.toString(16)}`);
          if (r.status !== LSTATUS.OK) throw new LibraryError(op, r.status, r.payload);
          return r.payload;
        } catch (e) {
          if (e instanceof LibraryError) throw e;
          this.link.drain();
          throw new LinkError(e instanceof Error ? e.message : String(e));
        }
      }
      throw new LinkError("the SP-1 lost framing twice");
    });
  }

  async info(): Promise<LibInfo> {
    const info = parseInfo(await this.call(OP.INFO));
    this.negotiatedInfo = info;
    return info;
  }
  async list(): Promise<{ generation: number; ids: number[] }> {
    return parseList(await this.call(OP.LIST));
  }
  async get(songId: number): Promise<{ position: number; descriptor: SongDescriptor }> {
    const p = await this.call(OP.GET, u32Payload(songId));
    return { position: g16(p, 0), descriptor: parseDescriptor(p.subarray(4, 4 + DESCRIPTOR_BYTES)) };
  }
  async init(flags: number): Promise<{ generation: number; firstSongId: number }> {
    const [generation = 0, firstSongId = 0] = u32s(await this.call(OP.INIT, u32Payload(flags)), 2);
    return { generation, firstSongId };
  }
  async begin(expectGeneration: number, blockCount: number, replaceSongId = 0): Promise<{ startBlock: number; blockCount: number; sectorCount: number }> {
    const [startBlock = 0, bc = 0, sectorCount = 0] = u32s(await this.call(OP.BEGIN, u32Payload(expectGeneration, blockCount, replaceSongId)), 3);
    return { startBlock, blockCount: bc, sectorCount };
  }
  async commit(position: number, descriptor: Uint8Array): Promise<{ songId: number; generation: number; position: number }> {
    const p = await this.call(OP.COMMIT, encodeCommit(position, descriptor));
    return { songId: g32(p, 0), generation: g32(p, 4), position: g16(p, 8) };
  }
  async abort(): Promise<void> {
    await this.call(OP.ABORT);
  }
  async remove(expectGeneration: number, songId: number): Promise<number> {
    return g32(await this.call(OP.DELETE, u32Payload(expectGeneration, songId)), 0);
  }
  async reorder(expectGeneration: number, ids: number[]): Promise<number> {
    return g32(await this.call(OP.REORDER, encodeReorder(expectGeneration, ids)), 0);
  }
  async select(songId: number): Promise<number> {
    return g16(await this.call(OP.SELECT, u32Payload(songId)), 0);
  }
  async uploadStatus(): Promise<UploadStatus> {
    return parseUploadStatus(await this.call(OP.UPLOAD_STATUS));
  }
  async verifyStep(songId: number, restart: boolean, maxSectors = 64): Promise<VerifyProgress> {
    return parseVerify(await this.call(OP.VERIFY, encodeVerify(songId, maxSectors, restart)));
  }
  async stats(): Promise<UploadStats> {
    return parseStats(await this.call(OP.STATS));
  }

  async xstats(): Promise<XStats> { return parseXStats(await this.call(OP.XSTATS)); }
  async streamOpen(firstSeq: number, rxChunk = 0): Promise<StreamOpen> {
    return parseStreamOpen(await this.call(OP.STREAM, encodeStreamOpen(firstSeq, rxChunk)));
  }
  /** No retries or nested lock: STREAM changes the wire grammar after OK. */
  private async lockedCall(op: number, payload?: Uint8Array): Promise<Uint8Array> {
    this.sent.push(op);
    await this.link.write(buildRequest(op, payload));
    try {
      const head = await this.link.read(5, timeoutFor(op));
      if (head[0] !== L_REPLY) throw new Error("unexpected L reply");
      const len = g16(head, 3);
      if (len > 336) throw new Error("oversized L reply");
      const rest = await this.link.read(len + 4, timeoutFor(op));
      const bytes = new Uint8Array(5 + rest.length); bytes.set(head); bytes.set(rest, 5);
      const r = parseReply(bytes);
      if (r.op !== op) throw new Error("wrong L reply op");
      if (r.status !== LSTATUS.OK) throw new LibraryError(op, r.status, r.payload);
      return r.payload;
    } catch (e) {
      if (e instanceof LibraryError) throw e;
      throw new LinkError(e instanceof Error ? e.message : String(e));
    }
  }
  async stream(firstSeq: number, img: PreparedImage, onVerified: (nextSeq: number) => void, signal?: AbortSignal): Promise<StreamResult> {
    return this.link.run(async () => {
      const sleep = this.opts.sleep ?? defaultSleep;
      let r: StreamResult = { outcome: "silent", nextSeq: firstSeq, reason: 0, resends: 0, queries: 0, ackResyncBytes: 0, cacheFillMs: 0 };
      let seq = firstSeq;
      let unsupported = false;
      let negotiation: StreamOpen | undefined;
      try {
        let payload: Uint8Array;
        try { payload = await this.lockedCall(OP.STREAM, encodeStreamOpen(seq, this.streamRxChunk)); }
        catch (e) {
          if (e instanceof LibraryError && e.is("BAD_SEQ")) {
            const d = badSeqDetail(e);
            if (!d.hashValid) throw new UploadLostError("stream hash state was lost");
            seq = d.nextSeq;
            payload = await this.lockedCall(OP.STREAM, encodeStreamOpen(seq, this.streamRxChunk));
          } else throw e;
        }
        // The device is now in stream mode, even if its payload is malformed.
        let opened: StreamOpen | null = null;
        try { opened = parseStreamOpen(payload); } catch { /* close below */ }
        if (!opened || opened.nextSeq !== seq || opened.frameBytes !== 8208 || opened.headerBytes !== 16 ||
          opened.ackBytes !== 12 || opened.streamVersion !== 1 || opened.window < 1 || opened.window > 255) {
          await this.link.write(FU_CLOSE);
          unsupported = true;
        } else {
          negotiation = opened;
          r = await streamSectors(this.link, img, seq, opened.window, onVerified, signal);
        }
      } catch (e) {
        if (e instanceof UploadLostError || (e instanceof LibraryError && e.is("NO_UPLOAD"))) throw new UploadLostError("open upload was lost");
        if (e instanceof LibraryError && (e.is("UNKNOWN_OP") || e.is("BAD_ARG"))) unsupported = true;
        // Any other stream exception is an unknown wire outcome. Stop writing,
        // retain the lock, allow firmware to leave stream mode, then query status.
      }
      if (r.outcome === "done" && !signal?.aborted) return negotiation ? { ...r, negotiation } : r;
      let st: UploadStatus | null = null;
      for (let attempt = 0; attempt < 2; attempt++) {
        await sleep(600); this.link.drain();
        try { st = parseUploadStatus(await this.lockedCall(OP.UPLOAD_STATUS)); break; }
        catch (e) { if (attempt === 1) throw new LinkError(e instanceof Error ? e.message : String(e)); }
      }
      if (signal?.aborted) {
        await this.lockedCall(OP.ABORT);
        throw new DOMException("Upload cancelled", "AbortError");
      }
      if (!st?.open || !st.hashValid) throw new UploadLostError("open upload or hash state was lost");
      return { ...r, nextSeq: st.nextSeq, ...(unsupported ? { unsupported: true } : {}), ...(negotiation ? { negotiation } : {}) };
    });
  }

  /** VERIFY loop: restart=1 first, then restart=0 until state ≠ running. */
  async verify(songId: number, onProgress?: (p: VerifyProgress) => void): Promise<VerifyProgress> {
    let p = await this.verifyStep(songId, true);
    onProgress?.(p);
    while (p.state === 0) {
      p = await this.verifyStep(songId, false);
      onProgress?.(p);
    }
    return p;
  }

  get rawLink(): LibraryLink {
    return this.link;
  }
}

/** `NO_SPACE` payload: freeBlocks, largestFreeBlocks. */
export function noSpaceDetail(e: LibraryError): { freeBlocks: number; largestFreeBlocks: number } {
  const [freeBlocks = 0, largestFreeBlocks = 0] = u32s(e.payload, 2);
  return { freeBlocks, largestFreeBlocks };
}

export class UploadLostError extends Error {}
export function badSeqDetail(e: LibraryError): { nextSeq: number; hashValid: boolean } {
  if (e.payload.length < 8) throw new LinkError("short BAD_SEQ payload");
  return { nextSeq: g32(e.payload, 0), hashValid: e.payload[4] === 1 };
}
