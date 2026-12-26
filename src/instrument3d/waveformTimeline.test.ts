import { describe, expect, it } from "vitest";
import { signalAt, STEM_ORDER, TRANSITION_ORDER, transitionMix, waveState, waveformAmplitude } from "./waveformTimeline";

describe("cinematic waveform timeline", () => {
  it("keeps vocals/drums/bass/instruments lanes with the requested transition order", () => {
    expect(STEM_ORDER).toEqual(["vocals", "drums", "bass", "instruments"]);
    expect(TRANSITION_ORDER.map((i) => STEM_ORDER[i])).toEqual(["drums", "bass", "instruments", "vocals"]);
    expect(transitionMix(3.8, 1)).toBe(1);
    expect(transitionMix(3.8, 2)).toBe(0);
    expect(transitionMix(4.05, 2)).toBe(1);
    expect(transitionMix(4.05, 3)).toBe(0);
    expect(transitionMix(4.3, 3)).toBe(1);
    expect(transitionMix(4.3, 0)).toBe(0);
    expect(transitionMix(4.6, 0)).toBe(1);
  });
  it("separates a combined signal then separates again into the browser instrument", () => {
    expect(waveState(0).split).toBe(0);
    expect(waveState(1).split).toBe(1);
    expect(waveState(5).browserSplit).toBe(1);
    expect(waveState(5).split).toBe(0);
  });
  it("captures and progressively shortens loop windows", () => {
    expect(waveState(3).loop).toBe(1);
    expect(waveState(3.3).loopLength).toBeLessThan(waveState(2.7).loopLength);
    const state = waveState(3);
    expect(waveformAmplitude(0.2, 1, 0, state)).toBeCloseTo(waveformAmplitude(0.2 + state.loopLength * 2.2, 1, 0, state), 9);
  });
  it("has reversible scroll-only signals, stretching and distinct two-song envelopes", () => {
    expect(waveState(2.1).stretch).not.toBe(1);
    for (const p of [0, 1, 2.1, 3, 4.1, 5]) {
      const before = waveState(p);
      waveState(5 - p);
      expect(waveState(p)).toEqual(before);
    }
    expect(signalAt(0.45, 0, 0)).not.toBe(signalAt(0.45, 0, 1));
  });
  it("keeps all reduced-motion waveforms static", () => {
    for (const p of [0, 1, 2, 3, 4, 5]) expect(waveState(p, true)).toEqual(waveState(0, true));
  });
});