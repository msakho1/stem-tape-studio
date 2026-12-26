import { describe, expect, it } from "vitest";
import {
  HW_GUIDE_PLAYBACK_RATE,
  hwGuideTimelineMs,
} from "@/guide/hardwareTimeline";

/**
 * Hardware-guide animations must stay slower than the device. Lesson timelines
 * are authored in the firmware's own milliseconds, so the only place to slow
 * them is the clock that advances them.
 */
describe("hardware guide playback rate", () => {
  it("speeds up the previous 40% clock modestly to 50%", () => {
    expect(HW_GUIDE_PLAYBACK_RATE).toBe(0.5);
    expect(hwGuideTimelineMs(1000)).toBe(500);
    expect(5200 / HW_GUIDE_PLAYBACK_RATE).toBe(10400);
  });
  it("plays in slow motion, never faster than the device", () => {
    expect(HW_GUIDE_PLAYBACK_RATE).toBeGreaterThan(0);
    expect(HW_GUIDE_PLAYBACK_RATE).toBeLessThan(1);
  });

  it("maps wall-clock time to timeline time linearly", () => {
    expect(hwGuideTimelineMs(0)).toBe(0);
    expect(hwGuideTimelineMs(1000)).toBeCloseTo(1000 * HW_GUIDE_PLAYBACK_RATE, 6);
    expect(hwGuideTimelineMs(2500)).toBeCloseTo(2 * hwGuideTimelineMs(1250), 6);
  });

  it("needs longer in real time than the lesson's own duration", () => {
    const duration = 5000;
    const wall = duration / HW_GUIDE_PLAYBACK_RATE;
    expect(hwGuideTimelineMs(wall)).toBeCloseTo(duration, 6);
    // Half way through the watch, only half the lesson has played.
    expect(hwGuideTimelineMs(wall / 2)).toBeCloseTo(duration / 2, 6);
    // At the old real-speed moment the lesson is far from finished.
    expect(hwGuideTimelineMs(duration)).toBeLessThan(duration);
  });
});
