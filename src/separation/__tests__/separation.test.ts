import { describe, expect, it } from "vitest";
import { encodeWav24, peaks } from "../wav";
import { estimateSeconds, remainingSeconds, safeguard, type DeviceInfo } from "../estimate";
import { MODEL_STEMS, SEPARATION_MODEL, STEM_TO_SLOT } from "../models";
import { STEM_ORDER } from "@/sp1/prepare";

const desktop: DeviceInfo = { webgpu: true, deviceMemoryGB: 8, ios: false, mobile: false };

describe("separation models", () => {
  it("exposes exactly one commercially permissible four-stem model", () => {
    expect(SEPARATION_MODEL.preset).toBe("umxhq");
    expect(SEPARATION_MODEL.files.map(f => f.stem)).toEqual(MODEL_STEMS);
    expect(SEPARATION_MODEL.sizeBytes).toBe(142504000);
    for (const f of SEPARATION_MODEL.files) {
      expect(f.url.startsWith("/__l5e/assets-v1/")).toBe(true);
      expect(f.sha256).toMatch(/^[a-f0-9]{64}$/);
      expect(f.url).not.toMatch(/scnet/i);
    }
  });
  it("maps every model stem onto a distinct SP-1 slot", () => {
    const slots = MODEL_STEMS.map((k) => STEM_TO_SLOT[k]);
    expect([...slots].sort()).toEqual([...STEM_ORDER].sort());
    expect(STEM_TO_SLOT.other).toBe("instrument");
  });
});

describe("estimates", () => {
  it("scales with duration and the reported real-time factor", () => {
    const e = estimateSeconds(SEPARATION_MODEL, "webgpu", 240, false);
    expect(e.low).toBeCloseTo(69.6);
    expect(e.high).toBeCloseTo(208.8);
  });
  it("projects remaining time from measured segments", () => {
    expect(remainingSeconds(0, 10, 5)).toBeNull();
    expect(remainingSeconds(2, 10, 20)).toBe(80);
    expect(remainingSeconds(10, 10, 50)).toBe(0);
  });
});

describe("device safeguards", () => {
  it("does not impose artificial limits", () => {
    for (const d of [desktop, { ...desktop, ios: true, mobile: true }, { ...desktop, deviceMemoryGB: 2, webgpu: false }])
      expect(safeguard(SEPARATION_MODEL, d, 3600).allowed).toBe(true);
  });
  it("does not block local separation when GPU acceleration is absent", () => {
    expect(safeguard(SEPARATION_MODEL, { ...desktop, webgpu: false }, 200).allowed).toBe(true);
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
    expect(worker).toMatch(/new URL\(file\.url/);
  });
});
