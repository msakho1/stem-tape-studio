import { describe, expect, it } from "vitest";
import { fastestProvider, hardwareAdapter, wasmThreads } from "../provider";

describe("measured provider selection", () => {
  it("keeps one WASM thread when it benchmarks faster than four", () => {
    expect(fastestProvider([
      { backend: "wasm", threads: 4, warmMs: 900, coldMs: 200, sampleSeconds: 3 },
      { backend: "wasm", threads: 1, warmMs: 600, coldMs: 200, sampleSeconds: 3 },
    ])?.threads).toBe(1);
  });
  it("chooses WASM when available GPU processing is slower", () => {
    expect(fastestProvider([
      { backend: "webgpu", warmMs: 3000, coldMs: 100, sampleSeconds: 3 },
      { backend: "wasm", warmMs: 900, coldMs: 400, sampleSeconds: 3 },
    ])?.backend).toBe("wasm");
  });
  it("chooses GPU only when measured pipeline throughput wins", () => {
    expect(fastestProvider([
      { backend: "wasm", warmMs: 900, coldMs: 100, sampleSeconds: 3 },
      { backend: "webgpu", warmMs: 200, coldMs: 500, sampleSeconds: 3 },
    ])?.backend).toBe("webgpu");
  });
  it("excludes failed and invalid measurements", () => {
    expect(fastestProvider([{ backend: "webgpu", warmMs: NaN, coldMs: 0, sampleSeconds: 3 }])).toBeNull();
  });
  it("uses multiple WASM threads only with document isolation", () => {
    expect(wasmThreads(false, 8)).toBe(1);
    expect(wasmThreads(true, 8)).toBe(4);
    expect(wasmThreads(true, 2)).toBe(2);
  });
  it("rejects software WebGPU adapters", () => {
    expect(hardwareAdapter({ isFallbackAdapter: true })).toBe(false);
    expect(hardwareAdapter({ architecture: "swiftshader" })).toBe(false);
    expect(hardwareAdapter({ architecture: "apple" })).toBe(true);
  });
});