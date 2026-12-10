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

  let bytes: Uint8Array;
  try {
    const url = new URL(job.url, self.location.origin).href;
    bytes = await fetchModel(url, {
      progress: ({ loaded, total }: { loaded: number; total: number | null }) =>
        post({ type: "download", loaded, total: total ?? job.sizeBytes }),
    });
    if ((await sha256Hex(bytes)) !== job.sha256) {
      try { await (await caches.open("audio-neural")).delete(url); } catch { /* ignore */ }
      post({ type: "error", code: "integrity", message: "The downloaded model was incomplete or damaged and has been removed." });
      return;
    }
  } catch (e) {
    post({ type: "error", code: "download", message: e instanceof Error ? e.message : String(e) });
    return;
  }

  const sessionOptions = { enableCpuMemArena: false, enableMemPattern: false };
  const attempt = async (backend: "webgpu" | "wasm") => {
    post({ type: "loading", backend });
    const session = await load(bytes, { backend, sessionOptions });
    try {
      const res = await separate(job.channels, {
        sampleRate: job.sampleRate,
        model: job.preset,
        session: () => session as unknown as SeparateSession,
        progress: ({ chunk, totalChunks }) => post({ type: "segment", done: chunk, total: totalChunks }),
      });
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
    if (backend === "webgpu" && !isMemory(e)) {
      post({ type: "fallback", from: "webgpu", to: "wasm", reason: e instanceof Error ? e.message : String(e) });
      backend = "wasm";
      try {
        res = await attempt("wasm");
      } catch (e2) {
        post({ type: "error", code: isMemory(e2) ? "memory" : "inference", message: e2 instanceof Error ? e2.message : String(e2) });
        return;
      }
    } else {
      post({ type: "error", code: isMemory(e) ? "memory" : "inference", message: e instanceof Error ? e.message : String(e) });
      return;
    }
  }

  const stems = {} as Record<ModelStem, Float32Array[]>;
  const transfer: Transferable[] = [];
  for (const k of ["vocals", "drums", "bass", "other"] as ModelStem[]) {
    const s = res.stems[k];
    if (!s) { post({ type: "error", code: "inference", message: `model returned no ${k} stem` }); return; }
    stems[k] = s;
    for (const c of s) transfer.push(c.buffer);
  }
  post({ type: "result", sampleRate: res.sampleRate, backend, stems }, transfer);
};
