import { describe, expect, it } from "vitest";
import { encodeWav24, peaks } from "../wav";
import { estimateSeconds, remainingSeconds, safeguard, type DeviceInfo } from "../estimate";
import { DEFAULT_MODE, MODEL_STEMS, SEPARATION_MODELS, STEM_TO_SLOT } from "../models";
import { STEM_ORDER } from "@/sp1/prepare";

const desktop: DeviceInfo = { webgpu: true, deviceMemoryGB: 8, ios: false, mobile: false };

describe("separation models", () => {
  it("defaults to Fast (SCNet)", () => {
    expect(DEFAULT_MODE).toBe("fast");
    expect(SEPARATION_MODELS.fast.preset).toBe("scnet");
    expect(SEPARATION_MODELS.hq.preset).toBe("scnet-large");
  });
  it("pins the published SHA-256 and sizes", () => {
    expect(SEPARATION_MODELS.fast.sha256).toBe("98228931494151762a1c4ab1ec7899a894b1f81fd4a509921a9d2f9bacc50845");
    expect(SEPARATION_MODELS.hq.sha256).toBe("b2dc586a1e0e6c0afe4915e9057ea29111397b7bbf589edc3d85de91de79cd72");
    expect(SEPARATION_MODELS.fast.sizeBytes).toBe(12900277);
    expect(SEPARATION_MODELS.hq.sizeBytes).toBe(45082486);
    for (const m of Object.values(SEPARATION_MODELS)) expect(m.url.startsWith("/__l5e/assets-v1/")).toBe(true);
  });
  it("maps every model stem onto a distinct SP-1 slot", () => {
    const slots = MODEL_STEMS.map((k) => STEM_TO_SLOT[k]);
    expect([...slots].sort()).toEqual([...STEM_ORDER].sort());
    expect(STEM_TO_SLOT.other).toBe("instrument");
  });
});

describe("estimates", () => {
  it("scales with duration and the reported real-time factor", () => {
    const e = estimateSeconds(SEPARATION_MODELS.fast, "webgpu", 240, false);
    expect(e.low).toBeCloseTo(218.4);
    expect(e.high).toBeCloseTo(655.2);
    expect(estimateSeconds(SEPARATION_MODELS.hq, "wasm", 100, true).high).toBeCloseTo(3900);
  });
  it("projects remaining time from measured segments", () => {
    expect(remainingSeconds(0, 10, 5)).toBeNull();
    expect(remainingSeconds(2, 10, 20)).toBe(80);
    expect(remainingSeconds(10, 10, 50)).toBe(0);
  });
});

describe("device safeguards", () => {
  it("never blocks Fast", () => {
    for (const d of [desktop, { ...desktop, ios: true, mobile: true }, { ...desktop, deviceMemoryGB: 2, webgpu: false }])
      expect(safeguard(SEPARATION_MODELS.fast, d, 3600).allowed).toBe(true);
  });
  it("blocks High quality on iOS and on devices reporting under 8 GB", () => {
    expect(safeguard(SEPARATION_MODELS.hq, { ...desktop, ios: true, mobile: true }, 200).allowed).toBe(false);
    expect(safeguard(SEPARATION_MODELS.hq, { ...desktop, deviceMemoryGB: 4 }, 200).allowed).toBe(false);
    expect(safeguard(SEPARATION_MODELS.hq, desktop, 200).allowed).toBe(true);
    expect(safeguard(SEPARATION_MODELS.hq, { ...desktop, deviceMemoryGB: null }, 200).allowed).toBe(true);
  });
  it("warns without blocking when there is no GPU", () => {
    const g = safeguard(SEPARATION_MODELS.fast, { ...desktop, webgpu: false }, 200);
    expect(g.allowed).toBe(true);
    expect(g.warning).toMatch(/slower/);
  });
});

describe("WAV encoder", () => {
  it("writes a 24-bit stereo header and round-trips samples", () => {
    const l = new Float32Array([0, 0.5, -0.5, 1]);
    const r = new Float32Array([-1, 0.25, 0, -0.25]);
    const w = encodeWav24([l, r], 44100);
    const v = new DataView(w.buffer);
    expect(String.fromCharCode(...w.slice(0, 4))).toBe("RIFF");
    expect(v.getUint16(22, true)).toBe(2);
    expect(v.getUint32(24, true)).toBe(44100);
    expect(v.getUint16(34, true)).toBe(24);
    expect(v.getUint32(40, true)).toBe(4 * 2 * 3);
    expect(w.length).toBe(44 + 24);
    const read = (i: number) => { const o = 44 + i * 3; let n = w[o]! | (w[o + 1]! << 8) | (w[o + 2]! << 16); if (n & 0x800000) n -= 0x1000000; return n; };
    expect(read(0)).toBe(0);
    expect(read(1)).toBe(-0x800000);
    expect(read(2) / 0x7fffff).toBeCloseTo(0.5, 5);
    expect(read(6)).toBe(0x7fffff);
  });
  it("computes waveform peaks", () => {
    const p = peaks([new Float32Array(400).fill(0.5)], 4);
    expect(p[1]).toBeCloseTo(0.5);
  });
});

describe("privacy: separation opens no network path for audio", () => {
  it("the only network call in src/separation is the model fetch from the approved manifest", async () => {
    const { readFileSync, readdirSync } = await import("node:fs");
    const dir = new URL("..", import.meta.url).pathname;
    const files = readdirSync(dir).filter((f) => /\.(ts|tsx)$/.test(f));
    const src = files.map((f) => [f, readFileSync(dir + f, "utf8")] as const);
    for (const [f, s] of src) {
      expect(s, f).not.toMatch(/\bfetch\(|XMLHttpRequest|WebSocket|sendBeacon|EventSource/);
    }
    const worker = src.find(([f]) => f === "separation.worker.ts")?.[1] ?? "";
    expect(worker.match(/fetchModel\(/g)?.length).toBe(1);
    expect(worker).toMatch(/fetchModel\(url,/);
    expect(worker).toMatch(/new URL\(job\.url/);
  });
});
