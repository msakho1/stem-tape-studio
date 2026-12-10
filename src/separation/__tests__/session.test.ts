import { afterEach, describe, expect, it, vi } from "vitest";
import { loadSession } from "../session";
vi.mock("../threadedRuntime", () => ({ threadedRuntimePaths: () => ({ mjs: "blob:runtime", wasm: "https://stemtape.com/runtime.wasm" }) }));

const state = vi.hoisted(() => ({ disposed: 0, releases: 0, input: null as unknown, fail: false, options: null as unknown, env: { wasm: { numThreads: 0, wasmPaths: null as unknown } } }));
vi.mock("onnxruntime-web/wasm", () => {
  class Tensor {
    constructor(public type: string, public data: Float32Array, public dims: number[]) {}
    dispose() { state.disposed++; }
  }
  return {
    env: state.env, Tensor,
    InferenceSession: { create: async (_bytes: Uint8Array, options: unknown) => {
      state.options = options;
      return {
        inputNames: ["input"], outputNames: ["output"],
        run: async (feeds: Record<string, Tensor>) => {
          state.input = feeds["input"]?.data;
          if (state.fail) throw new Error("failed run");
          return { output: new Tensor("float32", new Float32Array([2, 4]), [2]) };
        },
        release: async () => { state.releases++; },
      };
    } },
  };
});
afterEach(() => { vi.unstubAllGlobals(); state.disposed = 0; state.releases = 0; state.fail = false; });

describe("inference tensor ownership", () => {
  it("wraps the original input without copying and disposes tensors after returning readable output", async () => {
    vi.stubGlobal("self", { crossOriginIsolated: false });
    vi.stubGlobal("navigator", { hardwareConcurrency: 8 });
    const session = await loadSession(new Uint8Array(), "wasm");
    const input = new Float32Array([1, 2]);
    const result = await session.run({ input: { type: "float32", data: input, dims: [2] } });
    expect(state.input).toBe(input);
    expect(result["output"]?.data).toEqual(new Float32Array([2, 4]));
    expect(state.disposed).toBe(2);
    expect(state.env.wasm.numThreads).toBe(1);
    session.free(); session.free();
    expect(state.releases).toBe(1);
  });
  it("disposes input tensors even when inference fails", async () => {
    vi.stubGlobal("self", { crossOriginIsolated: true });
    vi.stubGlobal("navigator", { hardwareConcurrency: 8 });
    state.fail = true;
    const session = await loadSession(new Uint8Array(), "wasm");
    await expect(session.run({ input: { type: "float32", data: new Float32Array([1]), dims: [1] } })).rejects.toThrow("failed run");
    expect(state.disposed).toBe(1);
    expect(state.env.wasm.numThreads).toBe(4);
    expect(state.env.wasm.wasmPaths).toEqual({ mjs: "blob:runtime", wasm: "https://stemtape.com/runtime.wasm" });
    session.free();
  });
});