/// <reference lib="webworker" />
/**
 * Stem separation worker. Everything happens here, on this device: the only
 * network request is the model file (from our CDN, cached in the Cache API).
 * Audio arrives and leaves as transferred Float32Arrays.
 */
import separate, { type Session as SeparateSession } from "@audio/neural-separate";
import { fetchModel, load } from "@audio/neural-runtime";
import type { FromWorker, ToWorker } from "./protocol";
import type { ModelStem } from "./models";
import { createDiagnostics, installGpuHooks, SegmentRecorder, type AttemptTiming } from "./diagnostics";

const post = (m: FromWorker, transfer: Transferable[] = []) =>
  (self as unknown as DedicatedWorkerGlobalScope).postMessage(m, transfer);

async function sha256Hex(bytes: Uint8Array): Promise<string> {
  const d = await crypto.subtle.digest("SHA-256", bytes as unknown as BufferSource);
  return Array.from(new Uint8Array(d), (b) => b.toString(16).padStart(2, "0")).join("");
}

const isMemory = (e: unknown) => /memory|allocation|out of range|RangeError/i.test(String(e));

self.onmessage = async (ev: MessageEvent<ToWorker>) => {
  const job = ev.data;
  if (job.type !== "run") return;

  const started = performance.now();
  const report = createDiagnostics(job.preset, job.sha256, job.sampleRate, job.channels[0]?.length ?? 0, job.backend, job.profiling);
  report.environment = { userAgent: navigator.userAgent, hardwareConcurrency: navigator.hardwareConcurrency, crossOriginIsolated: self.crossOriginIsolated };
  const emit = () => { report.workerElapsedMs = performance.now() - started; post({ type: "diagnostics", report }); };
  const fail = (e: unknown) => { report.status = "error"; const a = report.attempts.at(-1); if (a) a.error = String(e); emit(); };
  if (job.profiling) installGpuHooks(report.gpu, self as unknown as Record<string, any>);
  emit();
  let bytes: Uint8Array;
  try {
    const url = new URL(job.url, self.location.origin).href;
    bytes = await fetchModel(url, {
      progress: ({ loaded, total }: { loaded: number; total: number | null }) =>
        post({ type: "download", loaded, total: total ?? job.sizeBytes }),
    });
    report.downloadMs = performance.now() - started;
    const hashStart = performance.now();
    const hash = await sha256Hex(bytes);
    report.integrityMs = performance.now() - hashStart;
    emit();
    if (hash !== job.sha256) {
      fail("Model integrity failed");
      try { await (await caches.open("audio-neural")).delete(url); } catch { /* ignore */ }
      post({ type: "error", code: "integrity", message: "The downloaded model was incomplete or damaged and has been removed." });
      return;
    }
  } catch (e) {
    fail(e);
    post({ type: "error", code: "download", message: e instanceof Error ? e.message : String(e) });
    return;
  }

  const sessionOptions = { enableCpuMemArena: false, enableMemPattern: false };
  const attempt = async (backend: "webgpu" | "wasm") => {
    post({ type: "loading", backend });
    const attempt: AttemptTiming = { backend, sessionBackend: null, initializationMs: null, pipelineMs: null, beforeFirstSegmentMs: null, totalSegments: 0, segments: [], error: null };
    report.attempts.push(attempt);
    emit();
    const initStart = performance.now();
    // Configure only observability; leave provider selection and session options intact.
    const ort = backend === "webgpu" ? await import("onnxruntime-web/webgpu") : null;
    if (ort && job.profiling) {
      ort.env.webgpu.profiling = { mode: "default", ondata: (data) => {
        const ms = (data.endTime - data.startTime) / 1e6;
        report.gpu.kernels++; report.gpu.kernelMs += ms;
        const key = `${data.kernelType}/${data.programName}`;
        const bucket = report.gpu.byProgram[key] ?? (report.gpu.byProgram[key] = { calls: 0, ms: 0 });
        bucket.calls++; bucket.ms += ms;
      } };
    }
    let session: Awaited<ReturnType<typeof load>>;
    try { session = await load(bytes, { backend, sessionOptions }); }
    catch (e) { attempt.initializationMs = performance.now() - initStart; attempt.error = String(e); emit(); throw e; }
    attempt.initializationMs = performance.now() - initStart;
    attempt.sessionBackend = session.backend;
    if (ort) {
      try {
        const adapter = ort.env.webgpu.adapter as any;
        const info = adapter?.info ?? (await ort.env.webgpu.device as any)?.adapterInfo;
        if (info) report.adapter = { source: "ONNX Runtime active adapter/device", vendor: info.vendor ?? "", architecture: info.architecture ?? "", device: info.device ?? "", description: info.description ?? "", isFallbackAdapter: info.isFallbackAdapter ?? null, features: adapter ? [...adapter.features] : [] };
      } catch { /* adapter info is optional, do not change the attempt */ }
    }
    const recorder = new SegmentRecorder(attempt);
    const pipelineStart = performance.now();
    const originalRun = session.run.bind(session);
    session.run = async (feeds, outputs) => {
      const runStart = performance.now();
      const size = (values: typeof feeds) => Object.values(values).reduce((n, t) => n + (ArrayBuffer.isView(t.data) ? t.data.byteLength : 0), 0);
      recorder.inferenceStart(runStart, size(feeds)); emit();
      const result = await originalRun(feeds, outputs);
      recorder.inferenceEnd(runStart, performance.now(), size(result)); emit();
      return result;
    };
    emit();
    try {
      const res = await separate(job.channels, {
        sampleRate: job.sampleRate,
        model: job.preset,
        session: () => session as unknown as SeparateSession,
        progress: ({ chunk, totalChunks }) => {
          const now = performance.now();
          if (chunk === 1) attempt.beforeFirstSegmentMs = now - pipelineStart;
          recorder.begin(chunk, totalChunks, now);
          emit();
          post({ type: "segment", done: chunk, total: totalChunks });
        },
      });
      recorder.finish(performance.now());
      attempt.pipelineMs = performance.now() - pipelineStart;
      emit();
      return res;
    } finally {
      session.free?.();
    }
  };

  let backend = job.backend;
  let res: Awaited<ReturnType<typeof attempt>>;
  try {
    res = await attempt(backend);
  } catch (e) {
    const a = report.attempts.at(-1); if (a) a.error = String(e); emit();
    if (backend === "webgpu" && !isMemory(e)) {
      post({ type: "fallback", from: "webgpu", to: "wasm", reason: e instanceof Error ? e.message : String(e) });
      backend = "wasm";
      try {
        res = await attempt("wasm");
      } catch (e2) {
        fail(e2);
        post({ type: "error", code: isMemory(e2) ? "memory" : "inference", message: e2 instanceof Error ? e2.message : String(e2) });
        return;
      }
    } else {
      fail(e);
      post({ type: "error", code: isMemory(e) ? "memory" : "inference", message: e instanceof Error ? e.message : String(e) });
      return;
    }
  }

  const stems = {} as Record<ModelStem, Float32Array[]>;
  const transfer: Transferable[] = [];
  for (const k of ["vocals", "drums", "bass", "other"] as ModelStem[]) {
    const s = res.stems[k];
    if (!s) { fail(`model returned no ${k} stem`); post({ type: "error", code: "inference", message: `model returned no ${k} stem` }); return; }
    stems[k] = s;
    for (const c of s) transfer.push(c.buffer);
  }
  report.status = "completed"; emit();
  post({ type: "result", sampleRate: res.sampleRate, backend, stems }, transfer);
};
