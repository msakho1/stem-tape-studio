import { describe, expect, it } from "vitest";
import manifest from "./modelManifest.json";
import pointer from "@/assets/instrument3d/sp1-stemtape-v1.glb.asset.json";
import { BUTTON_CONTROLS, FADER_CONTROLS, FADER_CY_BOTTOM, FADER_CY_TOP, FADER_X } from "@/device/geometry";
import { PHYSICAL_LED_MAP } from "@/leds/sp1LedEngine";
import {
  CONTROL_NODE,
  FADER_MAX_MM,
  FADER_MIN_MM,
  FADER_X_MM,
  HIT_BOXES,
  LED_NODE,
  faderValueToZmm,
  ledLevel,
  planeToUserSpace,
  springStep,
  zmmToFaderValue,
} from "./modelMap";

type Part = { min: number[]; max: number[]; extras: Record<string, unknown> };
const parts = manifest.parts as unknown as Record<string, Part>;
const centre = (name: string) => {
  const p = parts[name];
  if (!p) throw new Error(`missing part ${name}`);
  return p.min.map((v, i) => ((v + (p.max[i] ?? 0)) / 2) * 1000);
};

describe("SP-1 model map", () => {
  it("every control and LED resolves to a part that exists in the model", () => {
    for (const c of [...BUTTON_CONTROLS, ...FADER_CONTROLS]) expect(manifest.names).toContain(CONTROL_NODE[c]);
    for (const led of PHYSICAL_LED_MAP) expect(manifest.names).toContain(LED_NODE[led.id]);
  });

  it("ships without the manufacturer logo and rear credit prints", () => {
    for (const name of ["Print.RearTELogo0", "Print.RearTELogo1", "Print.RearCredits", "Print.RearModel"]) {
      expect(manifest.removed).toContain(name);
      expect(manifest.names).not.toContain(name);
    }
    expect(pointer.original_filename).toBe("sp1-stemtape-v1.glb");
  });

  it("side LED 1 is the one nearest PLAY and side LED 4 nearest FUNCTION", () => {
    const play = centre("Button.Play")[2] ?? 0;
    const fn = centre("Button.Function")[2] ?? 0;
    const z = [1, 2, 3, 4].map((i) => centre(LED_NODE[`side-led-${i}`] ?? "")[2] ?? 0);
    const dPlay = z.map((v) => Math.abs(v - play));
    const dFn = z.map((v) => Math.abs(v - fn));
    expect(dPlay.indexOf(Math.min(...dPlay))).toBe(0);
    expect(dFn.indexOf(Math.min(...dFn))).toBe(3);
    expect([...z].sort((a, b) => a - b)).toEqual(z);
  });

  it("track LEDs and faders follow the track columns left to right", () => {
    [1, 2, 3, 4].forEach((n, i) => {
      expect(centre(`LED.Track${n}`)[0]).toBeCloseTo(FADER_X_MM[i] ?? NaN, 2);
      expect(centre(`Fader${n}`)[0]).toBeCloseTo(FADER_X_MM[i] ?? NaN, 2);
      expect(centre(`Button.Track${n}`)[0]).toBeCloseTo(FADER_X_MM[i] ?? NaN, 2);
    });
  });

  it("fader travel matches the model and the SVG surface end to end", () => {
    const ex = parts["Fader1"]?.extras ?? {};
    expect((ex["min"] as number) * 1000).toBeCloseTo(FADER_MIN_MM, 6);
    expect((ex["max"] as number) * 1000).toBeCloseTo(FADER_MAX_MM, 6);
    // The model is authored at value 1.
    expect(faderValueToZmm(1)).toBeCloseTo(centre("Fader1")[2] ?? NaN, 1);
    for (const v of [0, 0.25, 0.5, 1]) expect(zmmToFaderValue(faderValueToZmm(v))).toBeCloseTo(v, 9);
    expect(planeToUserSpace(FADER_X_MM[0], faderValueToZmm(1)).y).toBeCloseTo(FADER_CY_TOP, 6);
    expect(planeToUserSpace(FADER_X_MM[0], faderValueToZmm(0)).y).toBeCloseTo(FADER_CY_BOTTOM, 6);
    FADER_X_MM.forEach((x, i) => expect(planeToUserSpace(x, 0).x).toBeCloseTo(FADER_X[i] ?? NaN, 6));
    expect(faderValueToZmm(2)).toBe(faderValueToZmm(1));
  });

  it("each control has one touch volume that contains its part and overlaps no other", () => {
    expect(HIT_BOXES.map((b) => b.control).sort()).toEqual([...BUTTON_CONTROLS, ...FADER_CONTROLS].sort());
    for (const box of HIT_BOXES) {
      if (box.control.startsWith("rocker")) continue;
      const c = centre(CONTROL_NODE[box.control]);
      [0, 2].forEach((ax) => {
        expect(c[ax] ?? NaN).toBeGreaterThanOrEqual(box.min[ax] ?? NaN);
        expect(c[ax] ?? NaN).toBeLessThanOrEqual(box.max[ax] ?? NaN);
      });
    }
    const paddle = centre("Rocker.Paddle");
    const fwd = HIT_BOXES.find((b) => b.control === "rocker-fwd");
    const rwd = HIT_BOXES.find((b) => b.control === "rocker-rwd");
    expect(fwd?.max[2]).toBe(rwd?.min[2]);
    expect(paddle[2]).toBeCloseTo(fwd?.max[2] ?? NaN, 1);
    for (let i = 0; i < HIT_BOXES.length; i++)
      for (let j = i + 1; j < HIT_BOXES.length; j++) {
        const a = HIT_BOXES[i];
        const b = HIT_BOXES[j];
        if (!a || !b) continue;
        const overlap = [0, 2].every((ax) => (a.min[ax] ?? 0) < (b.max[ax] ?? 0) && (b.min[ax] ?? 0) < (a.max[ax] ?? 0));
        expect(overlap, `${a.control} vs ${b.control}`).toBe(false);
      }
  });

  it("LED level follows brightness and the dim lights setting", () => {
    expect(ledLevel(127, "full")).toBe(1);
    expect(ledLevel(0, "full")).toBe(0);
    expect(ledLevel(127, "dim")).toBeCloseTo(0.28, 9);
  });

  it("a pressed control settles at its target at any frame rate and never leaves its travel", () => {
    for (const dt of [1 / 120, 1 / 60, 1 / 20, 0.5]) {
      const s = { x: 0, v: 0 };
      let moving = true;
      let peak = 0;
      for (let i = 0; i < 400 && moving; i++) {
        moving = springStep(s, 1, dt);
        peak = Math.max(peak, Math.abs(s.x));
      }
      expect(moving, `dt ${dt}`).toBe(false);
      expect(s.x).toBe(1);
      expect(peak).toBeLessThan(1.25);
    }
  });
});
