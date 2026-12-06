import { describe, expect, it } from "vitest";
import { SONG_LED_FRAMES, songLedTrack, songLedDurationMs } from "../lessons.hardware";
import { evalLed } from "../hardwareTimeline";

const at = (e: keyof typeof SONG_LED_FRAMES, ms: number) => songLedTrack(e, 1).map((s) => Math.round(evalLed(s, ms) * 255));

describe("st78 song-navigation LED confirmations are exact steps (§8.2)", () => {
  it("NEXT: one light T1→T4, 45 ms each, 180 ms", () => {
    expect(at("next", 0)).toEqual([255, 0, 0, 0]);
    expect(at("next", 44)).toEqual([255, 0, 0, 0]);
    expect(at("next", 45)).toEqual([0, 255, 0, 0]);
    expect(at("next", 135)).toEqual([0, 0, 0, 255]);
    expect(at("next", 180)).toEqual([0, 0, 0, 0]);
    expect(songLedDurationMs("next", 1)).toBe(180);
  });
  it("PREVIOUS: T4→T1", () => {
    expect(at("previous", 0)).toEqual([0, 0, 0, 255]);
    expect(at("previous", 179)).toEqual([255, 0, 0, 0]);
  });
  it("RESTART: ████ → ███· → ██·· → █···, 200 ms", () => {
    expect([0, 50, 100, 150].map((t) => at("restart", t))).toEqual([[255, 255, 255, 255], [255, 255, 255, 0], [255, 255, 0, 0], [255, 0, 0, 0]]);
    expect(songLedDurationMs("restart", 1)).toBe(200);
  });
  it("EMPTY 240 ms and FAILED 250 ms", () => {
    expect([0, 80, 160].map((t) => at("empty", t))).toEqual([[255, 0, 0, 255], [0, 0, 0, 0], [255, 0, 0, 255]]);
    expect(songLedDurationMs("empty", 1)).toBe(240);
    expect([0, 50, 100, 150, 200].map((t) => at("failed", t)[0])).toEqual([255, 0, 255, 0, 255]);
    expect(songLedDurationMs("failed", 1)).toBe(250);
  });
  it("lesson animation is slowed 4×", () => {
    expect(songLedDurationMs("next")).toBe(720);
  });
});
