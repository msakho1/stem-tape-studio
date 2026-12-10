/// <reference lib="webworker" />
/** One local model; sessions survive calibration and are reused for the song. */
import separate, { type Session as SeparateSession } from "@audio/neural-separate";
import { fetchModel, type Session } from "@audio/neural-runtime";
import { loadSession } from "./session";
import { createDiagnostics, SegmentRecorder, type AttemptTiming } from "./diagnostics";
import { validStems } from "./validate";
import { wasmThreads } from "./provider";
import type { FromWorker, ToWorker } from "./protocol";
import { MODEL_STEMS, type ModelStem } from "./models";

const post = (m: FromWorker, transfer: Transferable[] = []) => (self as unknown as DedicatedWorkerGlobalScope).postMessage(m, transfer);
const sessions = new Map<string, Session>();
let downloadMs = 0, initializationMs = 0, integrityMs = 0;
let busy = false;
async function sha256(bytes: Uint8Array) {
  const hash = await crypto.subtle.digest("SHA-256", bytes as unknown as BufferSource);
  return [...new Uint8Array(hash)].map(b => b.toString(16).padStart(2, "0")).join("");
}
self.onmessage = async (ev: MessageEvent<ToWorker>) => {
  if (busy) return;
  busy = true;
  const job = ev.data, start = performance.now();
  try {
    if (!sessions.size) {
      let loadedBefore = 0;
      for (const file of job.files) {
        const url = new URL(file.url, self.location.origin).href;
        const fetchStart = performance.now();
        const bytes = await fetchModel(url, { progress: p => post({ type: "download", loaded: loadedBefore + p.loaded, total: job.files.reduce((n, f) => n + f.sizeBytes, 0) }) });
        downloadMs += performance.now() - fetchStart;
        const hashStart = performance.now();
        const hash = await sha256(bytes); integrityMs += performance.now() - hashStart;
        if (hash !== file.sha256) {
          try { await (await caches.open("audio-neural")).delete(url); } catch { /* optional cache */ }
          post({ type: "error", code: "integrity", message: "Separation file integrity check failed." }); return;
        }
        loadedBefore += file.sizeBytes;
        post({ type: "loading", backend: job.backend });
        const init = performance.now();
        sessions.set(file.stem, await loadSession(bytes, job.backend, job.threads));
        initializationMs += performance.now() - init;
      }
    }
    const report = createDiagnostics(job.preset, job.files.map(f => f.sha256).join(":"), job.sampleRate, job.channels[0]?.length ?? 0, job.backend, false);
    report.environment = { userAgent: navigator.userAgent, hardwareConcurrency: navigator.hardwareConcurrency, crossOriginIsolated: self.crossOriginIsolated };
    report.downloadMs = downloadMs; report.integrityMs = integrityMs;
    const attempt: AttemptTiming = { backend: job.backend, sessionBackend: job.backend, initializationMs, pipelineMs: null, beforeFirstSegmentMs: null, totalSegments: 0, segments: [], error: null };
    report.attempts.push(attempt);
    const recorder = new SegmentRecorder(attempt);
    const emit = () => { report.workerElapsedMs = performance.now() - start; if (job.type === "run") post({ type: "diagnostics", report }); };
    const pipeline = async (observe: boolean) => {
      const wrappers = new Map<string, SeparateSession>();
      for (const [name, session] of sessions) {
        wrappers.set(name, {
          ...session, free: () => {},
          run: async (feeds: Record<string, import("@audio/neural-runtime").Tensor>, outputs?: string[]) => {
            const t = performance.now();
            if (observe) { recorder.inferenceStart(t, Object.values(feeds).reduce((n, x) => n + (ArrayBuffer.isView(x.data) ? x.data.byteLength : 0), 0)); }
            const out = await session.run(feeds, outputs);
            if (observe) { recorder.inferenceEnd(t, performance.now(), Object.values(out).reduce((n, x) => n + (ArrayBuffer.isView(x.data) ? x.data.byteLength : 0), 0)); }
            return out;
          },
        } as unknown as SeparateSession);
      }
      return separate(job.channels, {
        sampleRate: job.sampleRate, model: job.preset === "umxhq" ? Object.fromEntries(job.files.map(f => [f.stem, new URL(f.url, self.location.origin).href])) : job.preset, step: 0.5,
        session: spec => {
          const stem = job.files.find(f => new URL(f.url, self.location.origin).href === String(spec))?.stem ?? "all";
          const session = wrappers.get(stem) ?? wrappers.get("all");
          if (!session) throw new Error("Missing model graph");
          return session;
        },
        progress: ({ chunk, totalChunks }) => {
          if (!observe) return;
          recorder.begin(chunk, totalChunks, performance.now()); emit();
          post({ type: "segment", done: chunk - 1, total: totalChunks });
        },
      });
    };
    if (job.type === "probe") {
      const coldStart = performance.now(); const cold = await pipeline(false);
      if (!validStems(cold.stems, job.channels[0]?.length ?? 0)) throw new Error("Invalid provider trial output");
      const coldMs = performance.now() - coldStart;
      const warmStart = performance.now(); const warm = await pipeline(false);
      if (!validStems(warm.stems, job.channels[0]?.length ?? 0)) throw new Error("Invalid provider trial output");
      post({ type: "probe-result", measurement: { backend: job.backend, threads: job.threads, sampleSeconds: report.durationS, warmMs: performance.now() - warmStart, coldMs }, threads: wasmThreads(self.crossOriginIsolated, navigator.hardwareConcurrency) });
      return;
    }
    emit();
    const pipelineStart = performance.now();
    const result = await pipeline(true);
    if (!validStems(result.stems, job.channels[0]?.length ?? 0)) throw new Error("Invalid separation result");
    recorder.finish(performance.now()); attempt.pipelineMs = performance.now() - pipelineStart;
    report.status = "completed"; emit();
    const stems = {} as Record<ModelStem, Float32Array[]>;
    for (const stem of MODEL_STEMS) {
      const channels = result.stems[stem];
      if (!channels || channels.length !== 2 || channels[0]?.length !== job.channels[0]?.length) throw new Error("Invalid separation result");
      stems[stem] = channels;
    }
    post({ type: "result", sampleRate: result.sampleRate, backend: job.backend, stems }, Object.values(stems).flat().map(c => c.buffer));
  } catch (e) {
    post({ type: "error", code: /memory|allocation|out of range/i.test(String(e)) ? "memory" : "inference", message: String(e) });
  } finally { busy = false; }
};
