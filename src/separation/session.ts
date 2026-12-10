/** ORT adapter with explicit tensor ownership: no orphaned per-segment tensors. */
import type { Session, Tensor } from "@audio/neural-runtime";
import type { Backend } from "./estimate";
import { wasmThreads } from "./provider";
import { threadedRuntimePaths } from "./threadedRuntime";

export async function loadSession(bytes: Uint8Array, backend: Backend, threads?: number): Promise<Session> {
  const ort = backend === "webgpu" ? await import("onnxruntime-web/webgpu") : await import("onnxruntime-web/wasm");
  ort.env.wasm.numThreads = Math.min(threads ?? 4, wasmThreads(self.crossOriginIsolated, navigator.hardwareConcurrency));
  if (backend === "wasm" && ort.env.wasm.numThreads > 1) ort.env.wasm.wasmPaths = threadedRuntimePaths();
  ort.env.wasm.initTimeout = 15000;
  const raw = await ort.InferenceSession.create(bytes, {
    executionProviders: [backend], graphOptimizationLevel: "all",
    enableCpuMemArena: true, enableMemPattern: true,
  });
  let freed = false;
  return {
    inputs: raw.inputNames.map(name => ({ name })),
    outputs: raw.outputNames.map(name => ({ name })), backend,
    async run(feeds, outputs) {
      if (freed) throw new Error("Session already released");
      const tensors: Record<string, InstanceType<typeof ort.Tensor>> = {};
      let result: Record<string, InstanceType<typeof ort.Tensor>> | null = null;
      try {
        for (const [name, t] of Object.entries(feeds)) {
          if (t.type !== "float32") throw new Error("Expected float32 model input");
          // Wrap the library's existing allocation; do not copy the spectrogram.
          tensors[name] = new ort.Tensor("float32", t.data as Float32Array, t.dims);
        }
        result = outputs ? await raw.run(tensors, outputs) : await raw.run(tensors);
        const plain: Record<string, Tensor> = {};
        for (const [name, t] of Object.entries(result)) {
          if (t.type !== "float32") throw new Error("Expected float32 model output");
          plain[name] = { data: t.data as Float32Array, dims: [...t.dims], type: "float32" };
        }
        return plain;
      } finally {
        for (const t of Object.values(tensors)) t.dispose();
        if (result) for (const t of Object.values(result)) t.dispose();
      }
    },
    free() { if (!freed) { freed = true; void raw.release(); } },
  };
}