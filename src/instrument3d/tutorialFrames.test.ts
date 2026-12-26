import { describe, expect, it } from "vitest";
import { LESSONS } from "@/device/ControlsGuide";
import { HARDWARE_LESSONS } from "@/guide/lessons.hardware";
import { evaluateTimeline } from "@/guide/hardwareTimeline";
import type { Control } from "@/device/geometry";
import { viewDirFor } from "./modelMap";
import { hardwareLessonTimeline, webLessonTimeline } from "./tutorialFrames";

/** Press intervals of one control across a loop, sampled every 10 ms. */
function presses(tl: ReturnType<typeof webLessonTimeline>, control: Control): [number, number][] {
  const out: [number, number][] = [];
  let down: number | null = null;
  for (let t = 0; t <= tl.cycle; t += 10) {
    const on = t < tl.cycle && tl.frameAt(t).pressed.includes(control);
    if (on && down == null) down = t;
    if (!on && down != null) {
      out.push([down, t]);
      down = null;
    }
  }
  return out;
}

describe("tutorial frames", () => {
  it("a single press is one press and one release", () => {
    expect(presses(webLessonTimeline(["play"], [], "press"), "play")).toHaveLength(1);
  });

  it("a double-tap is two separate presses with a release between, a triple is three", () => {
    const d = presses(webLessonTimeline(["play"], [], "double"), "play");
    expect(d).toHaveLength(2);
    expect((d[1]?.[0] ?? 0) - (d[0]?.[1] ?? 0)).toBeGreaterThanOrEqual(100);
    expect(presses(webLessonTimeline(["function", "play"], ["function"], "triple"), "play")).toHaveLength(3);
  });

  it("a combination holds the qualifier first, through every tap, and releases it last", () => {
    const tl = webLessonTimeline(["function", "track-button-2"], ["function"], "double");
    const fn = presses(tl, "function");
    const taps = presses(tl, "track-button-2");
    expect(fn).toHaveLength(1);
    expect(taps).toHaveLength(2);
    expect(fn[0]?.[0]).toBeLessThan(taps[0]?.[0] ?? 0);
    expect(fn[0]?.[1]).toBeGreaterThanOrEqual(taps[1]?.[1] ?? Infinity);
  });

  it("a sustained hold stays down far longer than a tap", () => {
    const [hold] = presses(webLessonTimeline(["track-button-1"], [], "hold"), "track-button-1");
    const [tap] = presses(webLessonTimeline(["track-button-1"], [], "press"), "track-button-1");
    expect((hold?.[1] ?? 0) - (hold?.[0] ?? 0)).toBeGreaterThan(4 * ((tap?.[1] ?? 0) - (tap?.[0] ?? 0)));
  });

  it("a sequence presses one control at a time, in order", () => {
    const tl = webLessonTimeline(["track-button-1", "track-button-3"], [], "sequence");
    const a = presses(tl, "track-button-1");
    const b = presses(tl, "track-button-3");
    expect(a).toHaveLength(1);
    expect(b).toHaveLength(1);
    expect(a[0]?.[1]).toBeLessThan(b[0]?.[0] ?? 0);
  });

  it("the rocker never leans both ways at once, and a fader lesson moves only its fader", () => {
    const rk = webLessonTimeline(["rocker-fwd", "rocker-rwd"], [], "rocker");
    for (let t = 0; t < rk.cycle; t += 25) {
      const p = rk.frameAt(t).pressed;
      expect(p.includes("rocker-fwd") && p.includes("rocker-rwd")).toBe(false);
    }
    expect(presses(rk, "rocker-fwd")).toHaveLength(1);
    expect(presses(rk, "rocker-rwd")).toHaveLength(1);
    const fd = webLessonTimeline(["fader-2"], [], "fader");
    const seen = new Set<number>();
    for (let t = 0; t < fd.cycle; t += 25) {
      const f = fd.frameAt(t).faders;
      seen.add(Math.round((f[1] ?? 0) * 100));
      expect([f[0], f[2], f[3]]).toEqual([0.8, 0.8, 0.8]);
    }
    expect(Math.max(...seen) - Math.min(...seen)).toBeGreaterThanOrEqual(60);
  });

  it("every Web lesson only ever shows its own controls", () => {
    expect(LESSONS.length).toBeGreaterThan(0);
    for (const l of LESSONS) {
      const tl = webLessonTimeline(l.highlight, l.held ?? [], l.motion);
      const allowed = new Set<Control>([...l.highlight, ...(l.held ?? [])]);
      let any = false;
      for (let t = 0; t < tl.cycle; t += 20) {
        const f = tl.frameAt(t);
        for (const c of f.highlight) expect(allowed.has(c), `${l.id}: ${c}`).toBe(true);
        any ||= f.highlight.length > 0;
      }
      expect(any, l.id).toBe(true);
    }
  });

  it("every hardware lesson shows exactly what its firmware timeline says", () => {
    const withTimeline = HARDWARE_LESSONS.filter((l) => l.timeline);
    expect(withTimeline.length).toBeGreaterThan(0);
    for (const l of withTimeline) {
      const src = l.timeline;
      if (!src) continue;
      const tl = hardwareLessonTimeline(src);
      expect(tl.cycle).toBe(src.duration + 900);
      for (let t = 0; t <= src.duration; t += Math.max(10, src.duration / 80)) {
        const want = evaluateTimeline(src, t);
        const got = tl.frameAt(t);
        expect(got.pressed.filter((c) => !c.startsWith("rocker")).length, l.id).toBe(want.pressed.length);
        expect(got.pressed.includes("rocker-fwd"), l.id).toBe(want.rocker === 1);
        expect(got.pressed.includes("rocker-rwd"), l.id).toBe(want.rocker === -1);
        expect(got.faders).toEqual(want.faders);
        expect(got.leds).toEqual([...want.track, ...want.side]);
        expect(got.ghost ?? null).toEqual(want.ghost);
      }
    }
  });

  it.each(["fx-mode", "fx-feedback"])("%s: the 3D frames never show just one volume button pressed", (id) => {
    const lesson = HARDWARE_LESSONS.find((l) => l.id === id);
    if (!lesson?.timeline) throw new Error(`missing ${id}`);
    const demo = hardwareLessonTimeline(lesson.timeline);
    let chordFrames = 0;
    for (let t = 0; t <= lesson.timeline.duration; t++) {
      const frame = demo.frameAt(t);
      const minus = frame.pressed.includes("volume-minus");
      const plus = frame.pressed.includes("volume-plus");
      expect(minus).toBe(plus);
      if (minus) chordFrames++;
    }
    expect(chordFrames).toBe(id === "fx-mode" ? 600 : 250);
  });

  it("the default camera leans toward the edge that carries the lesson's controls", () => {
    const flat = viewDirFor({ controls: [{ control: "track-button-1", weight: 1 }] });
    expect(viewDirFor({ controls: [{ control: "play", weight: 1 }] })[0]).toBeGreaterThan(flat[0] + 0.3);
    expect(viewDirFor({ controls: [{ control: "rocker-fwd", weight: 1 }] })[0]).toBeLessThan(-0.3);
    expect(viewDirFor({ controls: [{ control: "volume-plus", weight: 1 }] })[2]).toBeLessThan(flat[2] - 0.3);
    // FUNCTION held while the rocker is the gesture: the rocker's edge wins.
    const combo = webLessonTimeline(["function", "rocker-fwd"], ["function"], "rocker");
    expect(viewDirFor(combo.focus)[0]).toBeLessThan(0);
    expect(viewDirFor({ controls: [], sideLeds: true })[0]).toBeGreaterThan(flat[0]);
  });
});
