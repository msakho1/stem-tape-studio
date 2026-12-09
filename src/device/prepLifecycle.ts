/**
 * Local-only audio ingestion/preparation lifecycle recorder.
 *
 * Records every stage (file read, decode, AudioContext state, tempo analysis,
 * resampling, encoding, IndexedDB writes) with start/end timestamps, elapsed
 * time, status and failure reason. Never transmits anything: records live in
 * memory and leave the browser only through the user's diagnostic download.
 * It observes the pipeline from its call sites and never alters it.
 */

export type StageName =
  | "ingest"
  | "audiocontext"
  | "file-read"
  | "decode"
  | "tempo-analysis"
  | "cache-lookup"
  | "resample"
  | "pack"
  | "encode"
  | "idb-write-chunk"
  | "idb-write-manifest"
  | "idb-prune"
  | "library-write";

export type StageStatus = "pending" | "ok" | "error" | "superseded";

export interface StageRecord {
  id: number;
  stage: StageName;
  /** Stem role or song title the stage belongs to. */
  subject: string;
  startedAt: string;
  startedMs: number;
  endedMs: number | null;
  elapsedMs: number | null;
  status: StageStatus;
  detail: Record<string, string | number | boolean | null>;
  error: string | null;
}

export interface StallReport {
  id: number;
  stage: StageName;
  subject: string;
  pendingMs: number;
}

/** A stage pending longer than this is reported as stalled. */
export const STALL_MS = 30_000;
const MAX_RECORDS = 2000;

type Clock = () => number;
type Detail = StageRecord["detail"];

export class PrepLifecycle {
  private records: StageRecord[] = [];
  private nextId = 1;
  private listeners = new Set<() => void>();
  constructor(private now: Clock = () => performance.now(), private wall: Clock = () => Date.now()) {}

  begin(stage: StageName, subject: string, detail: Detail = {}) {
    const rec: StageRecord = {
      id: this.nextId++, stage, subject,
      startedAt: new Date(this.wall()).toISOString(),
      startedMs: this.now(), endedMs: null, elapsedMs: null,
      status: "pending", detail: { ...detail }, error: null,
    };
    this.records.push(rec);
    if (this.records.length > MAX_RECORDS) this.records.splice(0, this.records.length - MAX_RECORDS);
    this.emit();
    const finish = (status: StageStatus, extra: Detail, error: string | null) => {
      if (rec.status !== "pending") return rec;
      rec.endedMs = this.now();
      rec.elapsedMs = Math.round((rec.endedMs - rec.startedMs) * 10) / 10;
      rec.status = status;
      rec.detail = { ...rec.detail, ...extra };
      rec.error = error;
      this.emit();
      return rec;
    };
    return {
      record: rec,
      ok: (extra: Detail = {}) => finish("ok", extra, null),
      fail: (e: unknown, extra: Detail = {}) =>
        finish("error", extra, e instanceof Error ? `${e.name}: ${e.message}` : String(e)),
      supersede: () => finish("superseded", {}, null),
    };
  }

  /** Run fn as one stage; rethrows after recording the failure. */
  async track<T>(stage: StageName, subject: string, fn: () => Promise<T> | T, detail: Detail = {},
    summarize?: (v: T) => Detail): Promise<T> {
    const h = this.begin(stage, subject, detail);
    try {
      const v = await fn();
      h.ok(summarize ? summarize(v) : {});
      return v;
    } catch (e) {
      h.fail(e);
      throw e;
    }
  }

  /** Mark every pending stage of a subject as superseded (newer attempt started). */
  supersedePending(subject?: string) {
    for (const r of this.records) {
      if (r.status === "pending" && (subject === undefined || r.subject === subject)) {
        r.status = "superseded";
        r.endedMs = this.now();
        r.elapsedMs = Math.round((r.endedMs - r.startedMs) * 10) / 10;
      }
    }
    this.emit();
  }

  stalls(thresholdMs = STALL_MS): StallReport[] {
    const t = this.now();
    return this.records
      .filter((r) => r.status === "pending" && t - r.startedMs >= thresholdMs)
      .map((r) => ({ id: r.id, stage: r.stage, subject: r.subject, pendingMs: Math.round(t - r.startedMs) }));
  }

  pending(): StageRecord[] { return this.records.filter((r) => r.status === "pending"); }
  all(): readonly StageRecord[] { return this.records; }
  clear() { this.records = []; this.emit(); }

  snapshot(thresholdMs = STALL_MS) {
    const t = this.now();
    return {
      stallThresholdMs: thresholdMs,
      pending: this.pending().map((r) => ({ id: r.id, stage: r.stage, subject: r.subject, pendingMs: Math.round(t - r.startedMs) })),
      stalled: this.stalls(thresholdMs),
      records: this.records.map((r) => ({ ...r, detail: { ...r.detail } })),
    };
  }

  subscribe(fn: () => void) { this.listeners.add(fn); return () => { this.listeners.delete(fn); }; }
  private emit() { for (const l of this.listeners) l(); }
}

/** Wrap a PrepStorage-shaped object so each IndexedDB write is recorded. */
export function observeStorage<S extends {
  putChunk(f: string, i: number, b: Uint8Array): Promise<void>;
  putManifest(m: { fingerprint: string; totalBytes: number }): Promise<void>;
  prune(keep: string): Promise<void>;
}>(storage: S, lc: PrepLifecycle, subject: string): S {
  return new Proxy(storage, {
    get(target, prop, recv) {
      const v = Reflect.get(target, prop, recv);
      if (typeof v !== "function") return v;
      if (prop === "putChunk")
        return (f: string, i: number, b: Uint8Array) =>
          lc.track("idb-write-chunk", subject, () => target.putChunk(f, i, b), { chunk: i, bytes: b.byteLength });
      if (prop === "putManifest")
        return (m: { fingerprint: string; totalBytes: number }) =>
          lc.track("idb-write-manifest", subject, () => target.putManifest(m), { totalBytes: m.totalBytes });
      if (prop === "prune")
        return (k: string) => lc.track("idb-prune", subject, () => target.prune(k));
      return v.bind(target);
    },
  });
}

export function describeStall(s: StallReport): string {
  return `Stalled: ${s.stage} for ${s.subject} pending ${(s.pendingMs / 1000).toFixed(1)}s`;
}
