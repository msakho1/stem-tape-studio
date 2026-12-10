import { afterEach, describe, expect, it, vi } from "vitest";
import { runSeparation } from "../client";
import { SEPARATION_MODEL } from "../models";

const workers: FakeWorker[] = [];
vi.mock("../workerFactory", () => ({ createSeparationWorker: () => new FakeWorker() }));
class FakeWorker {
  onmessage: ((e: { data: unknown }) => void) | null = null;
  onerror: unknown;
  stopped = false;
  messages: string[] = [];
  constructor() { workers.push(this); }
  terminate() { this.stopped = true; }
  postMessage(m: { type: string; backend: string }) {
    this.messages.push(`${m.type}:${m.backend}`);
    if (hold || (holdRun && m.type === "run")) return;
    queueMicrotask(() => this.onmessage?.({ data: m.type === "probe" ? {
      type: "probe-result", threads: 1,
      measurement: { backend: m.backend, coldMs: 100, warmMs: m.backend === "wasm" ? 10 : 100, sampleSeconds: 3 },
    } : {
      type: "result", backend: m.backend, sampleRate: 44100,
      stems: Object.fromEntries(["vocals", "drums", "bass", "other"].map(k => [k, [new Float32Array([0.1]), new Float32Array([0.2])]])),
    } }));
  }
}
let hold = false;
let holdRun = false;
const channel = new Float32Array([1]);
const song = { length: 1, sampleRate: 44100, numberOfChannels: 2, getChannelData: () => channel } as unknown as AudioBuffer;
afterEach(() => { workers.length = 0; hold = false; holdRun = false; vi.unstubAllGlobals(); });

describe("local worker job lifecycle", () => {
  it("cancels full-song inference and allows a fresh job to complete", async () => {
    vi.stubGlobal("crossOriginIsolated", false);
    vi.stubGlobal("navigator", { hardwareConcurrency: 8 });
    vi.stubGlobal("AudioBuffer", class { copyToChannel() {} });
    holdRun = true;
    const job = runSeparation(song, SEPARATION_MODEL, "wasm", () => {});
    await vi.waitFor(() => expect(workers[0]?.messages).toContain("run:wasm"));
    job.cancel();
    await expect(job.promise).rejects.toMatchObject({ code: "cancelled" });
    expect(workers.every(w => w.stopped)).toBe(true);
    holdRun = false;
    await expect(runSeparation(song, SEPARATION_MODEL, "wasm", () => {}).promise).resolves.toMatchObject({ backend: "wasm" });
    expect(workers.every(w => w.stopped)).toBe(true);
  });
  it("reuses the winning measured provider worker for full separation and stops all workers", async () => {
    vi.stubGlobal("Worker", FakeWorker);
    vi.stubGlobal("crossOriginIsolated", false);
    vi.stubGlobal("navigator", { hardwareConcurrency: 8 });
    vi.stubGlobal("AudioBuffer", class { copyToChannel() {} });
    const result = await runSeparation(song, SEPARATION_MODEL, "webgpu", () => {}).promise;
    expect(result.backend).toBe("wasm");
    expect(workers).toHaveLength(2);
    expect(workers[0]?.messages).toEqual(["probe:wasm", "run:wasm"]);
    expect(workers[1]?.messages).toEqual(["probe:webgpu"]);
    expect(workers.every(w => w.stopped)).toBe(true);
  });
  it("cancels a pending provider trial immediately without starting song inference", async () => {
    vi.stubGlobal("Worker", FakeWorker);
    vi.stubGlobal("crossOriginIsolated", false);
    vi.stubGlobal("navigator", { hardwareConcurrency: 8 });
    hold = true;
    const job = runSeparation(song, SEPARATION_MODEL, "wasm", () => {});
    job.cancel();
    await expect(job.promise).rejects.toMatchObject({ code: "cancelled" });
    expect(workers[0]?.messages).toEqual(["probe:wasm"]);
    expect(workers.every(w => w.stopped)).toBe(true);
  });
});