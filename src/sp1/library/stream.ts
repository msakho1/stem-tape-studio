/** st79 continuous upload. No command-mode bytes or destination addresses here. */
import { crc32 } from "../crc32";
import { g32, p32, type StreamOpen } from "./frame";
import type { LibraryLink } from "./client";
import type { PreparedImage } from "./flows";

export const FU_QUERY = Uint8Array.from([0xa6,0x59,3,0, 0,0,0,0, 0,0,0,0, 0x35,0x8f,0xda,4]);
export const FU_CLOSE = Uint8Array.from([0xa6,0x59,4,0, 1,0,0,0, 0,0,0,0, 0xd2,0x94,0xac,0x2a]);
export const FU_STATUS = { PROGRESS: 0, DONE: 1, RESEND: 2, CLOSED: 3 } as const;
export const FU_REASON = { PAYLOAD_CRC: 1, WRITE: 2, READBACK: 3, VERIFY: 4, FRAMING: 5,
  BOUNDS: 6, STALL: 7, STORAGE_GAVE_UP: 8, END_SHORT: 9, SEQUENCE: 10, HOST: 11 } as const;
export function streamHeader(type: number, seq: number, payloadCrc = 0, out: Uint8Array = new Uint8Array(16)): Uint8Array {
  out.fill(0, 0, 16); out[0] = 0xa6; out[1] = 0x59; out[2] = type;
  p32(out, 4, seq); p32(out, 8, payloadCrc); p32(out, 12, crc32(out, 0, 12));
  return out;
}
export function dataFrame(seq: number, payload: Uint8Array, out: Uint8Array = new Uint8Array(8208)): Uint8Array {
  if (payload.length !== 8192 || out.length !== 8208) throw new Error("invalid DATA size");
  out.set(payload, 16); return streamHeader(1, seq, crc32(out, 16, 8208), out);
}
export interface StreamAck { status: number; reason: number; free: number; nextSeq: number }
export function buildAck(a: StreamAck): Uint8Array {
  const out = new Uint8Array(12); out.set([0xa7, a.status, a.reason, a.free]);
  p32(out, 4, a.nextSeq); p32(out, 8, crc32(out, 0, 8)); return out;
}
export class AckParser {
  private bytes = new Uint8Array(0);
  ackResyncBytes = 0;
  feed(chunk: Uint8Array): StreamAck[] {
    const merged = new Uint8Array(this.bytes.length + chunk.length);
    merged.set(this.bytes); merged.set(chunk, this.bytes.length);
    let off = 0;
    const acks: StreamAck[] = [];
    while (merged.length - off >= 12) {
      if (merged[off] === 0xa7 && g32(merged, off + 8) === crc32(merged, off, off + 8)) {
        acks.push({ status: merged[off + 1] ?? 0, reason: merged[off + 2] ?? 0, free: merged[off + 3] ?? 0, nextSeq: g32(merged, off + 4) });
        off += 12;
      } else { off++; this.ackResyncBytes++; }
    }
    this.bytes = merged.slice(off); return acks;
  }
}
export interface StreamResult {
  outcome: "done" | "closed" | "silent";
  nextSeq: number; reason: number; resends: number; queries: number; ackResyncBytes: number;
  cacheFillMs: number; cancelled?: boolean; unsupported?: boolean;
  /** Verbatim STREAM-open negotiation, retained for diagnostics only. */
  negotiation?: StreamOpen;
}

/** Fixed pool; all image reads run in the filler, never in the write loop. */
class FrameCache {
  private frames = new Map<number, Uint8Array>();
  private pool: Uint8Array[];
  private filling: Promise<void> | null = null;
  private error: unknown;
  private base: number;
  private cursor: number;
  private stopped = false;
  fillMs = 0;
  constructor(private img: PreparedImage, from: number, private size: number) {
    this.base = this.cursor = from;
    this.pool = Array.from({ length: size }, () => new Uint8Array(8208));
  }
  advance(acked: number): void {
    this.base = acked;
    for (const [seq, frame] of this.frames) if (seq < acked) { this.frames.delete(seq); this.pool.push(frame); }
    this.topUp();
  }
  topUp(): void {
    if (this.filling || this.stopped || this.error) return;
    this.filling = this.fill().catch(e => { this.error = e; }).finally(() => {
      this.filling = null;
      if (!this.stopped && !this.error && this.cursor < Math.min(this.img.sectorCount, this.base + this.size) && this.pool.length) this.topUp();
    });
  }
  private async fill(): Promise<void> {
    while (!this.stopped && this.pool.length && this.cursor < Math.min(this.img.sectorCount, this.base + this.size)) {
      const from = this.cursor;
      const count = Math.min(this.pool.length, this.img.sectorCount - from, this.base + this.size - from);
      const t = performance.now();
      const bytes = this.img.sectors ? await this.img.sectors(from, count) : null;
      for (let i = 0; i < count && !this.stopped; i++) {
        const seq = from + i;
        const payload = bytes ? bytes.subarray(i * 8192, (i + 1) * 8192) : await this.img.sector(seq);
        const out = this.pool.pop();
        if (!out) throw new Error("frame cache exhausted");
        dataFrame(seq, payload, out);
        if (seq < this.base) this.pool.push(out); else this.frames.set(seq, out);
        this.cursor = seq + 1;
      }
      this.fillMs += performance.now() - t;
    }
  }
  get(seq: number): Uint8Array | undefined { if (this.error) throw this.error; return this.frames.get(seq); }
  stop(): void { this.stopped = true; }
}

/** Caller owns the command lock, including negotiation and recovery. */
export async function streamSectors(link: LibraryLink, img: PreparedImage, firstSeq: number, window: number,
  onVerified: (nextSeq: number) => void, signal?: AbortSignal): Promise<StreamResult> {
  if (window < 1 || window > 255 || firstSeq < 0 || firstSeq > img.sectorCount) throw new Error("invalid stream geometry");
  const cache = new FrameCache(img, firstSeq, 4 * window);
  const parser = new AckParser();
  let acked = firstSeq, next = firstSeq, endSent = false, lastHeard = performance.now(), lastQuery = 0;
  let resends = 0, queries = 0, closingAt: number | null = null;
  const result = (outcome: StreamResult["outcome"], reason = 0): StreamResult => ({ outcome, nextSeq: acked,
    reason, resends, queries, ackResyncBytes: parser.ackResyncBytes, cacheFillMs: cache.fillMs,
    ...(signal?.aborted ? { cancelled: true } : {}) });
  cache.topUp();
  try {
    let pending: StreamAck[] = [];
    while (true) {
      pending.push(...parser.feed(await link.readAvailable(0)));
      for (const a of pending) {
        if (a.nextSeq > img.sectorCount || a.nextSeq > next) throw new Error("ACK outside sent extent");
        lastHeard = performance.now();
        if (a.status === FU_STATUS.CLOSED) { acked = a.nextSeq; return result("closed", a.reason); }
        if (a.status === FU_STATUS.DONE) {
          if (!endSent || a.nextSeq !== img.sectorCount) throw new Error("premature DONE");
          acked = a.nextSeq; onVerified(acked); return result("done");
        }
        if (a.status === FU_STATUS.RESEND) { acked = next = a.nextSeq; endSent = false; resends++; }
        else if (a.status === FU_STATUS.PROGRESS) acked = Math.max(acked, a.nextSeq);
        else throw new Error("unknown ACK status");
        cache.advance(acked); onVerified(acked);
      }
      pending = [];
      const now = performance.now();
      if (signal?.aborted && !endSent && closingAt === null) {
        await link.write(FU_CLOSE); closingAt = performance.now(); continue;
      }
      if (closingAt !== null) {
        if (now - closingAt >= 1000) return result("silent", FU_REASON.HOST);
      } else if (!endSent && next < img.sectorCount && next < acked + window) {
        let frame: Uint8Array | undefined;
        try { frame = cache.get(next); }
        catch {
          // A cache failure is a deliberate host closure, not a wire failure.
          // Leave stream grammar clean so the same image can finish via U.
          await link.write(FU_CLOSE); closingAt = performance.now(); continue;
        }
        if (frame) { await link.write(frame); next++; continue; }
      } else if (!endSent && next === img.sectorCount) {
        await link.write(streamHeader(2, img.sectorCount)); endSent = true; lastHeard = performance.now(); continue;
      }
      const quiet = now - lastHeard;
      if (closingAt === null && quiet >= (endSent ? 15000 : 4000)) return result("silent");
      if (closingAt === null && !endSent && next > acked && quiet >= 1000 && now - lastQuery >= 1000) {
        // Drain once more before any write, even a QUERY.
        pending = parser.feed(await link.readAvailable(0));
        if (pending.length) continue;
        await link.write(FU_QUERY); lastQuery = performance.now(); queries++;
      }
      // Short event-driven wait only while the filler is catching up.
      pending = parser.feed(await link.readAvailable(!endSent && next < img.sectorCount && next < acked + window ? 2 : 250));
    }
  } finally { cache.stop(); }
}
/** Rolling verified-byte rate; estimates are never presented as device measurements. */
export class VerifiedRate {
  private points: { t: number; bytes: number }[] = [];
  constructor(private startedAt: number, private previousRate = 122000) {}
  update(bytes: number, t: number): number {
    this.points.push({ t, bytes });
    while (this.points.length > 2 && (this.points[1]?.t ?? t) <= t - 2000) this.points.shift();
    const first = this.points[0];
    if (t - this.startedAt < 2000 || !first || t <= first.t) return this.previousRate;
    return Math.max(0, (bytes - first.bytes) * 1000 / (t - first.t));
  }
}
let measuredRate = 0;
const rateListeners = new Set<() => void>();
export function lastMeasuredRate(): number { return measuredRate; }
export function recordMeasuredRate(rate: number): void {
  if (rate > 0) { measuredRate = rate; for (const fn of rateListeners) fn(); }
}
export function subscribeMeasuredRate(fn: () => void): () => void { rateListeners.add(fn); return () => { rateListeners.delete(fn); }; }
export function uploadReport(out: import("./flows").UploadOutcome, browserOS: string, savedAt?: string): string {
  const c = out.companion;
  return [
    "STEM TAPE upload report",
    `Saved at: ${savedAt ?? "not recorded"}`,
    `Browser / OS: ${browserOS}`,
    `Song size: ${c.songBytes} bytes`,
    `Transfer path: ${c.transferPath}`,
    `Negotiated window: ${c.negotiatedWindow ?? "not negotiated"}`,
    `Actual end-to-end throughput (BEGIN → COMMIT): ${c.wallBytesPerSecond} B/s over ${c.wallMs} ms`,
    `Fallback reasons: ${c.fallbacks.length ? c.fallbacks.map(f => `sector ${f.fromSeq}: ${f.reason}`).join(" | ") : "none"}`,
    `Retransmissions: companion=${c.resends}, U retries=${c.uRetries}, device=${out.xstats?.resends ?? "unavailable"}, dropped=${out.xstats?.dropped ?? "unavailable"}, device write retries=${out.xstats?.writeRetries ?? "unavailable"}`,
    `XSTATS (measured by the SP-1): ${out.xstats ? JSON.stringify(out.xstats) : "unavailable"}`,
    `Companion: ${JSON.stringify(c)}`,
    `STATS: ${JSON.stringify(out.stats)}`,
  ].join("\n");
}
