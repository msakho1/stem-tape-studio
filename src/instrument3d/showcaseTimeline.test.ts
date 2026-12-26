import { describe, expect, it } from "vitest";
import { clampProgress, showcaseSample } from "./showcaseTimeline";

describe("scroll-driven SP-1 showcase", () => {
  it("bounds native scroll before and after the story", () => {
    expect(clampProgress(-10)).toBe(0);
    expect(clampProgress(8)).toBe(5);
    expect(clampProgress(NaN)).toBe(0);
    expect(showcaseSample(-1)).toEqual(showcaseSample(0));
    expect(showcaseSample(8)).toEqual(showcaseSample(5));
  });
  it("is deterministic and reversible without an elapsed-time clock", () => {
    const forward = Array.from({ length: 101 }, (_, i) => showcaseSample(i / 20));
    const reverse = Array.from({ length: 101 }, (_, i) => showcaseSample(5 - i / 20)).reverse();
    for (let i = 0; i <= 100; i++) {
      expect(reverse[i]?.zoom).toBeCloseTo(forward[i]?.zoom ?? 0, 12);
      expect(reverse[i]?.frame.faders).toHaveLength(4);
      forward[i]?.frame.faders.forEach((value, lane) => expect(reverse[i]?.frame.faders[lane]).toBeCloseTo(value, 12));
    }
  });
  it("keeps camera, zoom, faders and LEDs continuous across chapters", () => {
    for (const boundary of [1, 2, 3, 4]) {
      const before = showcaseSample(boundary - 0.000001);
      const after = showcaseSample(boundary + 0.000001);
      expect(before.zoom).toBeCloseTo(after.zoom, 5);
      before.direction.forEach((n, i) => expect(n).toBeCloseTo(after.direction[i] ?? 0, 5));
      before.target.forEach((n, i) => expect(n).toBeCloseTo(after.target[i] ?? 0, 4));
      before.frame.faders.forEach((n, i) => expect(n).toBeCloseTo(after.frame.faders[i] ?? 0, 4));
      before.frame.leds.forEach((n, i) => expect(n).toBeCloseTo(after.frame.leds[i] ?? 0, 5));
    }
  });
  it("moves all four faders independently and lights the four track LEDs", () => {
    const sample = showcaseSample(1);
    expect(new Set(sample.frame.faders).size).toBe(4);
    expect(sample.frame.leds.slice(0, 4)).toEqual([1, 1, 1, 1]);
  });
  it("demonstrates rocker travel and simultaneous button holds, then release", () => {
    expect(Math.abs(showcaseSample(2.125).rocker)).toBeGreaterThan(0.5);
    expect(showcaseSample(3).frame.pressed).toEqual(["function", "track-button-1", "track-button-3"]);
    expect(showcaseSample(4).frame.pressed).toEqual([]);
  });
  it("keeps the reduced-motion product view completely static", () => {
    for (const progress of [0, 0.5, 1, 2.125, 3, 4, 5]) {
      expect(showcaseSample(progress, true)).toEqual(showcaseSample(0, true));
    }
  });
});