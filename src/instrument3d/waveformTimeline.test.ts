import { describe, expect, it } from "vitest";
import { chapterState, effectSignal, signalAt, STEM_ORDER, TRANSITION_ORDER, transitionMix } from "./waveformTimeline";
import { showcaseSample } from "./showcaseTimeline";
describe("chapter-specific audio choreography", () => {
  it("gives all six chapters separate sequences", () => {
    expect([0,1,2,3,4,5].map(p=>chapterState(p).chapter)).toEqual([0,1,2,3,4,5]);
    expect(chapterState(0).edge).toBe(1);
  });
  it("splits one recording then changes independent amplitudes with the faders", () => {
    expect(STEM_ORDER).toEqual(["vocals","drums","bass","instruments"]);
    expect(chapterState(0.55).split).toBe(0);
    expect(chapterState(1).split).toBe(1);
    expect(new Set(chapterState(1).faders).size).toBe(4);
    showcaseSample(1).frame.faders.forEach((v,lane)=>expect(v).toBeCloseTo(chapterState(1).faders[lane]!,12));
    expect(chapterState(1.2).faders).not.toEqual(chapterState(1).faders);
  });
  it("shows forward, reverse, scratch and speed with a continuous moving playhead", () => {
    const states=[1.65,1.85,2.15,2.35].map(p=>chapterState(p));
    expect(states.map(s=>s.playback)).toEqual(["FORWARD →","← REVERSE","SCRATCH ↔","VARISPEED →"]);
    expect(states[0]!.speed).toBeGreaterThan(0); expect(states[1]!.speed).toBeLessThan(0);
    expect(showcaseSample(1.85).rocker).toBeLessThan(0);
    for(const p of [1.75,2,2.25]) expect(chapterState(p-1e-7).phase).toBeCloseTo(chapterState(p+1e-7).phase,5);
  });
  it("captures a loop from one bar down to an eighth note and applies four distinct effects", () => {
    expect(chapterState(2.6).loopLength).toBe(1);
    expect(chapterState(3.4).loopLength).toBe(0.125);
    const states=[2.8,2.98,3.12,3.28,3.4].map(p=>chapterState(p));
    expect(states.map(s=>s.effect)).toEqual(["capture","filter","echo","distortion","stutter"]);
    expect(new Set(states.map(s=>effectSignal(0.42,s))).size).toBe(5);
    const s=chapterState(3.28);expect(effectSignal(0.2,s)).toBeCloseTo(effectSignal(0.2+s.loopLength*4,s),10);
  });
  it("replaces drums, bass, instruments then vocals with a visible intermediate mashup", () => {
    expect(TRANSITION_ORDER.map(l=>STEM_ORDER[l])).toEqual(["drums","bass","instruments","vocals"]);
    expect([0,1,2,3].map(l=>transitionMix(3.55,l))).toEqual([0,0,0,0]);
    expect([0,1,2,3].map(l=>transitionMix(4,l))).toEqual([0,1,1,0]);
    expect([0,1,2,3].map(l=>transitionMix(4.4,l))).toEqual([1,1,1,1]);
    expect(signalAt(0.3,1,0)).not.toBe(signalAt(0.3,1,1));
  });
  it("holds B drums and bass with A instruments and vocals before completing the transition", () => {
    for (const p of [3.93, 4, 4.11]) {
      expect(TRANSITION_ORDER.map(lane => transitionMix(p, lane))).toEqual([1, 1, 0, 0]);
    }
    let previous = [0, 0, 0, 0];
    for (let step = 0; step <= 90; step++) {
      const p = 3.5 + step / 100;
      const mixes = TRANSITION_ORDER.map(lane => transitionMix(p, lane));
      mixes.forEach((value, i) => {
        expect(value).toBeGreaterThanOrEqual(previous[i] ?? 0);
        if (i > 0 && value > 0) expect(mixes[i - 1]).toBe(1);
      });
      previous = mixes;
    }
    expect(previous).toEqual([1, 1, 1, 1]);
  });
  it("imports a recording into the browser, separates it, then hands it to the virtual instrument", () => {
    expect(chapterState(4.55).browserSplit).toBe(0);
    expect(chapterState(4.85).browserSplit).toBe(1);
    expect(chapterState(4.85).browserPlay).toBe(0);
    expect(chapterState(5).browserPlay).toBe(1);
    expect(showcaseSample(4.875).frame.pressed).toContain("play");
    expect(showcaseSample(5).frame.leds[4]).toBe(1);
    expect(showcaseSample(5).frame.pressed).toEqual([]);
  });
  it("is reversible and reduced motion freezes each chapter at a readable sample", () => {
    for(const p of [0,1,2.15,3.28,4,5]) {const a=chapterState(p);chapterState(5-p);expect(chapterState(p)).toEqual(a);}
    expect(chapterState(1,true).t).toBe(chapterState(1.2,true).t);
    expect(chapterState(2,true).chapter).toBe(2);
    for (const lane of [0,1,2,3]) expect(transitionMix(4,lane,true)).toBe(transitionMix(4.2,lane,true));
  });
});
