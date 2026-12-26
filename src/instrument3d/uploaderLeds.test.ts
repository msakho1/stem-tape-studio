import { describe, expect, it } from "vitest";
import { uploaderLedLevels, uploaderVisualInterval } from "./uploaderLeds";

describe("uploader visual LED adapter", () => {
  const connected = { connected: true, busy: false, fraction: null };
  it("keeps all eight LEDs dark when disconnected", () => {
    expect(uploaderLedLevels({ connected: false, busy: true, fraction: 0.5 }, 100)).toEqual(Array(8).fill(0));
  });
  it("preserves the four-lap 2400ms greeting with 150ms steps", () => {
    for (let step = 0; step < 16; step++) {
      expect(uploaderLedLevels(connected, step * 150).slice(0, 4)).toEqual(
        Array.from({ length: 4 }, (_, i) => Number(i === step % 4)),
      );
    }
  });
  it("preserves the 400ms on / 200ms off connection pulse", () => {
    for (const t of [2400, 2799, 3000]) expect(uploaderLedLevels(connected, t).slice(0, 4)).toEqual([1, 1, 1, 1]);
    for (const t of [2800, 2999]) expect(uploaderLedLevels(connected, t).slice(0, 4)).toEqual([0, 0, 0, 0]);
  });
  it("shows only supplied confirmed progress and never fabricates library progress", () => {
    expect(uploaderLedLevels({ ...connected, busy: true, fraction: 0.375 }, 2400).slice(4)).toEqual([1, 0.5, 0, 0]);
    expect(uploaderLedLevels({ ...connected, busy: true, fraction: null }, 2400).slice(4)).toEqual([0, 0, 0, 0]);
    expect(uploaderLedLevels({ ...connected, fraction: 1 }, 2400).slice(4)).toEqual([0, 0, 0, 0]);
  });
  it("bounds automatic redraw checks to 5Hz during transfers", () => {
    expect(uploaderVisualInterval(true)).toBe(200);
    expect(uploaderVisualInterval(false)).toBe(100);
  });
});