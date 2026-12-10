/**
 * Browser-side job runner: decode → worker → AudioBuffers. One job at a time.
 * Cancel terminates the worker (the engine has no abort), so nothing keeps
 * running and the next job starts from a fresh worker.
 */
import { MODEL_CACHE, MODEL_STEMS, type ModelStem, type SeparationModel } from "./models";
import type { Backend, DeviceInfo } from "./estimate";
import type { FromWorker, SeparationErrorCode } from "./protocol";
import type { SeparationDiagnostics } from "./diagnostics";

export async function detectDevice(): Promise<DeviceInfo> {
  const nav = navigator as Navigator & { gpu?: { requestAdapter(): Promise<unknown> }; deviceMemory?: number };
  let webgpu = false;
  try {
    webgpu = !!nav.gpu && !!(await nav.gpu.requestAdapter());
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
    return !!(await store.match(new URL(model.url, location.origin).href));
  } catch { return false; }
}

export async function clearModels(models: SeparationModel[]): Promise<void> {
  if (typeof caches === "undefined") return;
  const store = await caches.open(MODEL_CACHE);
  await Promise.all(models.map((m) => store.delete(new URL(m.url, location.origin).href)));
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
  | { phase: "separating"; done: number; total: number; elapsedS: number; backend: Backend };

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
  const worker = new Worker(new URL("./separation.worker.ts", import.meta.url), { type: "module" });
  let settle: ((e: SeparationError) => void) | null = null;
  const promise = new Promise<{ stems: StemBuffers; backend: Backend; fellBack: boolean }>((resolve, reject) => {
    settle = reject;
    // one copy of the input into transferable arrays; mono is duplicated
    const copyStart = performance.now();
    const l = song.getChannelData(0);
    const r = song.numberOfChannels > 1 ? song.getChannelData(1) : l;
    const channels = [l.slice(), r.slice()];
    const inputCopyMs = performance.now() - copyStart;
    let lastReport: SeparationDiagnostics | null = null;
    let started = 0;
    let current: Backend = backend;
    let fellBack = false;
    worker.onmessage = (ev: MessageEvent<FromWorker>) => {
      const m = ev.data;
      if (m.type === "diagnostics") {
        lastReport = { ...m.report, decodeMs: diagnostics?.decodeMs ?? null, inputCopyMs };
        diagnostics?.onReport(lastReport);
      }
      else if (m.type === "download") onProgress({ phase: "download", loaded: m.loaded, total: m.total });
      else if (m.type === "loading") { current = m.backend; started = performance.now(); onProgress({ phase: "loading", backend: m.backend }); }
      else if (m.type === "fallback") fellBack = true;
      else if (m.type === "segment") onProgress({ phase: "separating", done: m.done, total: m.total, elapsedS: (performance.now() - started) / 1000, backend: current });
      else if (m.type === "error") { worker.terminate(); reject(new SeparationError(m.code, m.message)); }
      else if (m.type === "result") {
        worker.terminate();
        // the worker's arrays become AudioBuffers once; the arrays are then dropped
        const outputStart = performance.now();
        const stems = {} as StemBuffers;
        for (const k of MODEL_STEMS) {
          const chs = m.stems[k];
          const len = chs[0]?.length ?? 0;
          const buf = new AudioBuffer({ numberOfChannels: chs.length, length: Math.max(1, len), sampleRate: m.sampleRate });
          chs.forEach((c, i) => buf.copyToChannel(c as Float32Array<ArrayBuffer>, i));
          stems[k] = buf;
        }
        if (lastReport) diagnostics?.onReport({ ...lastReport, outputCopyMs: performance.now() - outputStart });
        resolve({ stems, backend: m.backend, fellBack });
      }
    };
    worker.onerror = (e) => {
      worker.terminate();
      reject(new SeparationError("crash", e.message || "The separation process stopped unexpectedly."));
    };
    worker.postMessage(
      { type: "run", url: model.url, sha256: model.sha256, sizeBytes: model.sizeBytes, preset: model.preset, backend, profiling: diagnostics?.profiling ?? false, sampleRate: song.sampleRate, channels },
      channels.map((c) => c.buffer),
    );
  });
  return {
    promise,
    cancel() {
      worker.terminate();
      settle?.(new SeparationError("cancelled", "Separation cancelled."));
    },
  };
}

/** Plain-language next step for each failure. */
export function explain(e: unknown): string {
  if (!(e instanceof SeparationError)) return `Separation failed: ${e instanceof Error ? e.message : String(e)}. Try again.`;
  switch (e.code) {
    case "cancelled": return "Separation cancelled.";
    case "download": return "The model could not be downloaded. Check your connection and try again.";
    case "integrity": return "The model download was damaged and has been removed. Try again to download it fresh.";
    case "memory": return "This device ran out of memory. Try Fast mode, close other tabs, or use a shorter recording.";
    case "crash": return "The separation process stopped, most likely from low memory. Try Fast mode or close other tabs.";
    case "load": return "The model could not start in this browser. Try an up-to-date Chrome, Edge or Safari.";
    default: return `Separation failed (${e.message}). Try again, or try Fast mode.`;
  }
}
