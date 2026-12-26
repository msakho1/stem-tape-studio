import { describe, expect, it } from "vitest";
import { FRAME_MAX, FRAME_MIN } from "./modelMap";
import { DJ_CENTRE, DJ_HALF_D, DJ_HALF_W, DJ_TOP, djWarp, introState, pullWeight } from "./djIntroTimeline";
import { showcaseSample } from "./showcaseTimeline";

const corners = [-1, 1].flatMap((x) => [-1, 1].flatMap((z) => [0, DJ_TOP].map((y) => [DJ_CENTRE[0] + x * DJ_HALF_W, DJ_CENTRE[1] + y, DJ_CENTRE[2] + z * DJ_HALF_D] as const)));

describe("chapter 01: DJ setup condensed into the SP-1", () => {
  it("opens on an untouched full-size setup with the SP-1 absent and its LEDs dark", () => {
    const s = introState(0);
    expect(s).toMatchObject({ pull: 0, sink: 0, camera: 0, setup: true, product: false, leds: 0 });
    for (const c of corners) djWarp(c, s.pull, s.sink).forEach((v, i) => expect(v).toBeCloseTo(c[i] ?? 0, 9));
    expect(showcaseSample(0, false, 0).frame.leds.every((v) => v === 0)).toBe(true);
  });
  it("pulls the centre first and the outer edges last", () => {
    expect(pullWeight(DJ_CENTRE[0], DJ_CENTRE[2], 0.4)).toBeGreaterThan(pullWeight(DJ_CENTRE[0] + DJ_HALF_W, DJ_CENTRE[2], 0.4));
    expect(pullWeight(DJ_CENTRE[0] + DJ_HALF_W, DJ_CENTRE[2] + DJ_HALF_D, 1)).toBeCloseTo(1, 9);
  });
  it("covers the SP-1 silhouette when fully drawn in, then drains inside it", () => {
    const covered = corners.map((c) => djWarp(c, 1, 0));
    // The setup's long axis lands on the SP-1's long edge: a quarter-turn, not a plain shrink.
    expect(Math.max(...covered.map((c) => c[0]))).toBeGreaterThanOrEqual(FRAME_MAX[0]);
    expect(Math.min(...covered.map((c) => c[0]))).toBeLessThanOrEqual(FRAME_MIN[0]);
    expect(Math.max(...covered.map((c) => c[2]))).toBeGreaterThanOrEqual(FRAME_MAX[2]);
    expect(Math.min(...covered.map((c) => c[2]))).toBeLessThanOrEqual(FRAME_MIN[2]);
    expect(Math.max(...covered.map((c) => c[1]))).toBeGreaterThan(FRAME_MAX[1]);
    expect(Math.max(...covered.map((c) => Math.abs(c[0])))).toBeLessThan(FRAME_MAX[0] * 1.15);
    const drained = corners.map((c) => djWarp(c, 1, 1));
    expect(Math.max(...drained.map((c) => c[0]))).toBeLessThan(FRAME_MAX[0]);
    expect(Math.max(...drained.map((c) => c[2]))).toBeLessThan(FRAME_MAX[2]);
    expect(Math.max(...drained.map((c) => c[1]))).toBeLessThan(FRAME_MAX[1] - 4);
  });
  it("shows the SP-1 only once it is covered, and removes the setup only once it is inside", () => {
    for (let i = 0; i <= 200; i++) {
      const s = introState(i / 200);
      if (s.product) expect(s.pull).toBeCloseTo(1, 6);
      if (!s.setup) expect(s.sink).toBe(1);
      if (s.leds > 0) expect(s.sink).toBeGreaterThan(0.9);
    }
  });
  it("is a pure function of scroll: reversible, and finished exactly where chapter 01 used to begin", () => {
    for (const v of [0, 0.13, 0.5, 0.77, 1]) expect(introState(v)).toEqual(introState(v));
    expect(introState(1)).toMatchObject({ pull: 1, sink: 1, camera: 1, setup: false, product: true, leds: 1, ripples: 1 });
    expect(showcaseSample(0, false, 1)).toEqual(showcaseSample(0));
    expect(showcaseSample(0).frame.leds.slice(0, 4)).toEqual([1, 1, 1, 1]);
    expect(introState(0.3, true)).toEqual(introState(1));
  });
  it("leaves later chapters untouched by the opening", () => {
    for (const p of [1, 2.125, 3, 4]) expect(showcaseSample(p, false, 1)).toEqual(showcaseSample(p));
  });
});
