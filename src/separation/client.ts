/**
 * Browser-side job runner: decode → worker → AudioBuffers. One job at a time.
 * Cancel terminates the worker (the engine has no abort), so nothing keeps
 * running and the next job starts from a fresh worker.
 */
import { MODEL_CACHE, MODEL_STEMS, type ModelStem, type SeparationModel } from "./models";
import type { Backend, DeviceInfo } from "./estimate";
import type { FromWorker, SeparationErrorCode } from "./protocol";
import { fastestProvider, hardwareAdapter, wasmThreads, type ProviderMeasurement } from "./provider";
import { timingSummary, type SeparationDiagnostics } from "./diagnostics";
import { createSeparationWorker } from "./workerFactory";

export async function detectDevice(): Promise<DeviceInfo> {
  const nav = navigator as Navigator & { gpu?: { requestAdapter(): Promise<{ info?: { isFallbackAdapter?: boolean; architecture?: string } } | null> }; deviceMemory?: number };
  let webgpu = false;
  try {
    const adapter = await nav.gpu?.requestAdapter();
    webgpu = !!adapter && hardwareAdapter(adapter.info ?? {});
  } catch { webgpu = false; }
  const ua = navigator.userAgent;
  const ios = /iPad|iPhone|iPod/.test(ua) || (ua.includes("Mac") && navigator.maxTouchPoints > 1);
  const mobile = ios || /Android|Mobile/i.test(ua);
  return { webgpu, deviceMemoryGB: typeof nav.deviceMemory === "number" ? nav.deviceMemory : null, ios, mobile };
}

export async function isModelCached(model: SeparationModel): Promise<boolean> {
  if (typeof caches === "undefined") return false;
  try {
    const store = await caches.open(MODEL_CACHE);
    const matches = await Promise.all(model.files.map(f => store.match(new URL(f.url, location.origin).href)));
    return matches.every(Boolean);
  } catch { return false; }
}

export async function clearModels(models: SeparationModel[]): Promise<void> {
  if (typeof caches === "undefined") return;
  const store = await caches.open(MODEL_CACHE);
  await Promise.all(models.flatMap(m => m.files.map(f => store.delete(new URL(f.url, location.origin).href))));
}

/** Decode at the model's 44.1 kHz so the engine does no extra resampling. */
export async function decodeSong(file: File): Promise<AudioBuffer> {
  const bytes = await file.arrayBuffer();
  const ac = new OfflineAudioContext(2, 1, 44100);
  return ac.decodeAudioData(bytes);
}

export type Progress =
  | { phase: "download"; loaded: number; total: number }
  | { phase: "loading"; backend: Backend }
  | { phase: "separating"; done: number; total: number; elapsedS: number; backend: Backend; remainingS: number | null };

export type StemBuffers = Record<ModelStem, AudioBuffer>;

export class SeparationError extends Error {
  constructor(public code: SeparationErrorCode | "cancelled" | "crash", message: string) { super(message); }
}

export interface Job {
  promise: Promise<{ stems: StemBuffers; backend: Backend; fellBack: boolean }>;
  cancel(): void;
}

export function runSeparation(
  song: AudioBuffer,
  model: SeparationModel,
  backend: Backend,
  onProgress: (p: Progress) => void,
  diagnostics?: { profiling: boolean; decodeMs: number | null; onReport: (report: SeparationDiagnostics) => void },
): Job {
  const workers = new Map<string, Worker>();
  const timers = new Set<ReturnType<typeof setTimeout>>();
  const pending = new Set<(e: SeparationError) => void>();
  let cancelled = false;
  let rejectJob: ((e: SeparationError) => void) | null = null;
  let lastReport: SeparationDiagnostics | null = null;
  let inputCopyMs = 0;
  let current: Backend = "wasm";
  let currentThreads = 1;
  const dispose = () => { for (const w of workers.values()) w.terminate(); workers.clear(); for (const t of timers) clearTimeout(t); timers.clear(); };
  const invoke = (provider: Backend, type: "run" | "probe", channels: Float32Array[], threads: number, deadline?: number): Promise<FromWorker> => new Promise((resolve, reject) => {
    if (cancelled) { reject(new SeparationError("cancelled", "Separation cancelled.")); return; }
    const key = `${provider}/${threads}`;
    const worker = workers.get(key) ?? createSeparationWorker();
    workers.set(key, worker);
    pending.add(reject);
    let timer: ReturnType<typeof setTimeout> | undefined;
    const clear = () => { pending.delete(reject); if (timer) { clearTimeout(timer); timers.delete(timer); } };
    if (deadline) {
      timer = setTimeout(() => { clear(); worker.terminate(); workers.delete(key); reject(new SeparationError("inference", "Acceleration trial exceeded its time budget.")); }, deadline);
      timers.add(timer);
    }
    worker.onmessage = (ev: MessageEvent<FromWorker>) => {
      const m = ev.data;
      if (cancelled) return;
      if (m.type === "probe-result" || m.type === "result") { clear(); resolve(m); }
      else if (m.type === "error") { clear(); worker.terminate(); workers.delete(key); reject(new SeparationError(m.code, m.message)); }
      else if (m.type === "diagnostics") {
        lastReport = { ...m.report, decodeMs: diagnostics?.decodeMs ?? null, inputCopyMs };
        diagnostics?.onReport(lastReport);
      } else if (m.type === "download") onProgress({ phase: "download", loaded: m.loaded, total: m.total });
      else if (m.type === "loading") onProgress({ phase: "loading", backend: provider });
      else if (m.type === "segment" && type === "run") onProgress({ phase: "separating", done: m.done, total: m.total, elapsedS: 0, backend: current, remainingS: lastReport ? timingSummary(lastReport).measuredRemainingS : null });
    };
    worker.onerror = e => { clear(); worker.terminate(); workers.delete(key); reject(new SeparationError("crash", e.message || "The separation process stopped.")); };
    worker.postMessage({ type, files: model.files, preset: model.preset, backend: provider, threads, sampleRate: song.sampleRate, channels, profiling: false }, channels.map(c => c.buffer));
  });
  const promise = new Promise<{ stems: StemBuffers; backend: Backend; fellBack: boolean }>((resolve, reject) => {
    rejectJob = reject;
    void (async () => {
      const left = song.getChannelData(0), right = song.numberOfChannels > 1 ? song.getChannelData(1) : left;
      const count = Math.min(song.length, Math.round(song.sampleRate * 3));
      const measurements: ProviderMeasurement[] = [];
      const multi = wasmThreads(crossOriginIsolated, navigator.hardwareConcurrency);
      const candidates: { provider: Backend; threads: number }[] = [{ provider: "wasm", threads: 1 }];
      if (multi > 1) candidates.push({ provider: "wasm", threads: multi });
      if (backend === "webgpu") candidates.push({ provider: "webgpu", threads: 1 });
      for (const { provider, threads } of candidates) {
        onProgress({ phase: "loading", backend: provider });
        try {
          const m = await invoke(provider, "probe", [left.slice(0, count), right.slice(0, count)], threads, provider === "webgpu" ? 15000 : threads > 1 ? 20000 : undefined);
          if (m.type === "probe-result") measurements.push(m.measurement);
        } catch (e) {
          if (cancelled) throw e;
          if (provider === "wasm" && threads === 1 && candidates.length === 1) throw e;
        }
      }
      if (cancelled) throw new SeparationError("cancelled", "Separation cancelled.");
      const best = fastestProvider(measurements);
      if (!best) throw new SeparationError("inference", "No execution provider completed the local trial.");
      current = best.backend; currentThreads = best.threads ?? 1;
      for (const [key, w] of workers) if (key !== `${current}/${currentThreads}`) { w.terminate(); workers.delete(key); }
      const copy = performance.now();
      const channels = [left.slice(), right.slice()];
      inputCopyMs = performance.now() - copy;
      let result: FromWorker;
      let fellBack = false;
      try { result = await invoke(current, "run", channels, currentThreads); }
      catch (e) {
        if (cancelled || (current === "wasm" && currentThreads === 1)) throw e;
        current = "wasm"; currentThreads = 1; fellBack = true;
        result = await invoke("wasm", "run", [left.slice(), right.slice()], 1);
      }
      if (result.type !== "result") throw new SeparationError("inference", "Missing separation results.");
      const outputStart = performance.now(), stems = {} as StemBuffers;
      for (const k of MODEL_STEMS) {
        const chs = result.stems[k], len = chs[0]?.length ?? 0;
        const buf = new AudioBuffer({ numberOfChannels: chs.length, length: Math.max(1, len), sampleRate: result.sampleRate });
        chs.forEach((c, i) => buf.copyToChannel(c as Float32Array<ArrayBuffer>, i));
        stems[k] = buf;
      }
      if (lastReport) diagnostics?.onReport({ ...lastReport, outputCopyMs: performance.now() - outputStart });
      dispose();
      resolve({ stems, backend: result.backend, fellBack });
    })().catch(e => { dispose(); reject(e); });
  });
  return { promise, cancel() { cancelled = true; for (const reject of pending) reject(new SeparationError("cancelled", "Separation cancelled.")); pending.clear(); dispose(); rejectJob?.(new SeparationError("cancelled", "Separation cancelled.")); } };
}

/** Plain-language next step for each failure. */
export function explain(e: unknown): string {
  if (!(e instanceof SeparationError)) return `Separation failed: ${e instanceof Error ? e.message : String(e)}. Try again.`;
  switch (e.code) {
    case "cancelled": return "Separation cancelled.";
    case "download": return "The model could not be downloaded. Check your connection and try again.";
    case "integrity": return "The model download was damaged and has been removed. Try again to download it fresh.";
    case "memory": return "This device ran out of memory. Close other tabs or try a shorter recording.";
    case "crash": return "The separation process stopped, most likely from low memory. Close other tabs and try again.";
    case "load": return "The model could not start in this browser. Try an up-to-date Chrome, Edge or Safari.";
    default: return `Separation failed (${e.message}). Close other tabs and try again.`;
  }
}
