import { describe, expect, it } from "vitest";
import { SONG_LED_FRAMES, songLedTrack, songLedDurationMs, songLedTimingNote } from "../lessons.hardware";
import { evalLed, HW_GUIDE_PLAYBACK_RATE } from "../hardwareTimeline";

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
  it("timing notes include both the timeline stretch and playback clock", () => {
    expect(songLedDurationMs("next") / HW_GUIDE_PLAYBACK_RATE).toBe(1440);
    expect(songLedTimingNote(["next"])).toBe("LED confirmation slowed 8× — on the SP-1 it takes 0.18 s");
    expect(songLedTimingNote(["restart"])).toContain("0.2 s");
    expect(songLedTimingNote(["empty", "failed"])).toBe("LED confirmations slowed 8× — on the SP-1 they take 0.24 s and 0.25 s");
  });
});
