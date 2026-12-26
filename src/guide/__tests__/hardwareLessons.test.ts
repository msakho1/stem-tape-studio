import { describe, expect, it } from "vitest";
import { HARDWARE_LESSONS, HW_EFFECTS, HW_SECTIONS } from "@/guide/lessons.hardware";
import { WEB_LESSONS } from "@/guide/lessons.web";
import { ackLevel, evaluateTimeline, pressSpans, type PressSpan } from "@/guide/hardwareTimeline";

const lesson = (id: string) => {
  const l = HARDWARE_LESSONS.find((x) => x.id === id);
  if (!l?.timeline) throw new Error(`missing ${id}`);
  return { l, tl: l.timeline, spans: pressSpans(l.timeline) };
};
const of = (spans: PressSpan[], c: PressSpan["control"]) => spans.filter((s) => s.control === c);

describe("hardware lesson definitions", () => {
  it("ids unique; every lesson carries section, ref and version", () => {
    const ids = HARDWARE_LESSONS.map((l) => l.id);
    expect(new Set(ids).size).toBe(ids.length);
    for (const l of HARDWARE_LESSONS) {
      expect(HW_SECTIONS.map((s) => s.id)).toContain(l.section);
      expect(l.firmwareRef.length).toBeGreaterThan(0);
      expect(l.firmwareVersion).toBe(l.section === "transitions" ? "st84" : "st78");
      expect(l.copy.length).toBeGreaterThan(0);
    }
  });
  it("every section has lessons", () => {
    for (const s of HW_SECTIONS) expect(HARDWARE_LESSONS.some((l) => l.section === s.id)).toBe(true);
  });
  it("excludes Web-only, inherited and planned features", () => {
    const text = JSON.stringify(HARDWARE_LESSONS).toLowerCase();
    for (const banned of ["tap tempo", "tap-tempo", "shuttle speed", "1.25×", "bank jump", "chop", "delete song"]) {
      expect(text).not.toContain(banned);
    }
    expect(HW_EFFECTS.map((e) => e.name)).toEqual(["Filter", "Echo", "Distortion", "Stutter"]);
  });
  it("never shows a battery percentage", () => {
    expect(JSON.stringify(HARDWARE_LESSONS)).not.toMatch(/\d+\s?%/);
  });
});

describe("gesture timing respects firmware thresholds", () => {
  it("power on: guide teaches a 3 s hold, lesson shows ≥ 3000 ms", () => {
    const { spans } = lesson("power-on");
    expect(spans).toHaveLength(1);
    expect(spans[0]!.up - spans[0]!.down).toBeGreaterThanOrEqual(3000);
  });
  it("power off: FUNCTION alone ≥ 5000 ms", () => {
    const { spans } = lesson("power-off");
    expect(spans).toHaveLength(1);
    expect(spans[0]!.up - spans[0]!.down).toBeGreaterThanOrEqual(5000);
  });
  it("pitch double-click: second click within 350 ms of the first", () => {
    const ups = of(lesson("pitch").spans, "rocker-up");
    const pair = ups.slice(1, 3);
    expect(pair[1]!.down - pair[0]!.down).toBeLessThan(350);
  });
  it("half speed: FUNCTION before PLAY, tap shorter than 350 ms", () => {
    const { spans } = lesson("half-speed");
    const fn = of(spans, "function")[0]!;
    const play = of(spans, "play")[0]!;
    expect(fn.down).toBeLessThan(play.down);
    expect(play.up - play.down).toBeLessThan(350);
    expect(fn.up).toBeGreaterThan(play.up);
  });
  it("snap home: second PLAY within 450 ms, FUNCTION held throughout", () => {
    const { spans } = lesson("snap-home");
    const [a, b] = of(spans, "play");
    const fn = of(spans, "function")[0]!;
    expect(b!.down - a!.down).toBeLessThan(450);
    expect(fn.down < a!.down && fn.up > b!.up).toBe(true);
  });
  it("reverse: FUNCTION held across both taps, second release within 450 ms of first", () => {
    const { spans } = lesson("reverse");
    const fns = of(spans, "function");
    const taps = of(spans, "track-2");
    for (let k = 0; k < 2; k++) {
      const fn = fns[k]!;
      const [a, b] = taps.slice(k * 2, k * 2 + 2);
      expect(fn.down < a!.down && fn.up > b!.up).toBe(true);
      expect(b!.up - a!.up).toBeLessThan(450);
    }
  });
  it("momentary loop: PLAY held ≥ 450 ms", () => {
    const p = of(lesson("loop-momentary").spans, "play")[0]!;
    expect(p.up - p.down).toBeGreaterThanOrEqual(450);
  });
  it("latched loop: PLAY first, loop engaged (≥450 ms) before FUNCTION, then both released", () => {
    const { spans } = lesson("loop-latch");
    const p = of(spans, "play")[0]!;
    const fn = of(spans, "function")[0]!;
    expect(fn.down - p.down).toBeGreaterThanOrEqual(450);
    expect(fn.down).toBeLessThan(p.up);
    expect(fn.up).toBeGreaterThan(fn.down);
  });
  it.each(["fx-mode", "fx-feedback"])("%s: both volume buttons press and release simultaneously", (id) => {
    const { spans, tl } = lesson(id);
    const minus = of(spans, "volume-minus");
    const plus = of(spans, "volume-plus");
    expect(minus).toHaveLength(id === "fx-mode" ? 2 : 1);
    expect(plus).toHaveLength(minus.length);
    for (let k = 0; k < minus.length; k++) {
      const a = minus[k]!;
      const b = plus[k]!;
      expect(b.down).toBe(a.down);
      expect(b.up).toBe(a.up);
      expect(a.up - a.down).toBeLessThanOrEqual(600);
      expect(evaluateTimeline(tl, a.down - 1).pressed).toEqual([]);
      expect(evaluateTimeline(tl, a.down).pressed.sort()).toEqual(["volume-minus", "volume-plus"]);
      expect(evaluateTimeline(tl, a.up).pressed).toEqual([]);
    }
  });
  it("FX latch: single tap under 600 ms, no second tap", () => {
    const taps = of(lesson("fx-latch").spans, "track-2");
    expect(taps).toHaveLength(1);
    expect(taps[0]!.up - taps[0]!.down).toBeLessThan(600);
  });
  it("FX target: FUNCTION + Track held ≥ 600 ms", () => {
    for (const t of of(lesson("fx-target").spans, "track-3")) expect(t.up - t.down).toBeGreaterThanOrEqual(600);
  });
  it("scrub: one rocker direction held ≥ 750 ms", () => {
    const { spans } = lesson("master-scrub");
    for (const r of spans.filter((s) => s.control.startsWith("rocker"))) expect(r.up - r.down).toBeGreaterThanOrEqual(750);
  });
  it("scratch strokes never reach the 750 ms scrub threshold", () => {
    for (const r of lesson("master-scratch").spans.filter((s) => s.control.startsWith("rocker")))
      expect(r.up - r.down).toBeLessThan(750);
  });
  it("brightness: FUNCTION + PLAY together ≥ 5000 ms", () => {
    const { spans } = lesson("brightness");
    const fn = of(spans, "function")[0]!;
    const p = of(spans, "play")[0]!;
    expect(Math.min(fn.up, p.up) - Math.max(fn.down, p.down)).toBeGreaterThanOrEqual(5000);
  });
  it("no unintended power-off countdown: FUNCTION-alone lead-in < 400 ms outside power lessons", () => {
    for (const l of HARDWARE_LESSONS) {
      if (!l.timeline || l.id.startsWith("power")) continue;
      const spans = pressSpans(l.timeline);
      for (const fn of of(spans, "function")) {
        // Pressed while another control is already down: never "FUNCTION alone".
        if (spans.some((s) => s.control !== "function" && s.down <= fn.down && s.up > fn.down)) continue;
        const firstOther = spans.find((s) => s.control !== "function" && s.down >= fn.down && s.down < fn.up);
        const moves = l.timeline.steps.find((s) => s.at >= fn.down && s.at < fn.up && s.fader);
        const next = Math.min(firstOther?.down ?? Infinity, moves?.at ?? Infinity);
        expect(next - fn.down, l.id).toBeLessThan(400);
      }
    }
  });
});

describe("animation sequences", () => {
  it("control state persists across steps", () => {
    const { tl } = lesson("loop-latch");
    expect(evaluateTimeline(tl, 2000).pressed.sort()).toEqual(["function", "play"]);
    expect(evaluateTimeline(tl, 2600).pressed).toEqual(["function"]);
    expect(evaluateTimeline(tl, 3000).pressed).toEqual([]);
  });
  it("latched loop keeps chasing after both buttons are released", () => {
    const { tl } = lesson("loop-latch");
    const f = evaluateTimeline(tl, 3200);
    expect(f.track.filter((v) => v === 1)).toHaveLength(1);
    expect(f.side[0]).toBe(1);
  });
  it("faders actually travel", () => {
    const { tl } = lesson("stem-volume");
    const a = evaluateTimeline(tl, 300).faders[0]!;
    const b = evaluateTimeline(tl, 650).faders[0]!;
    expect(b).toBeLessThan(a);
    expect(evaluateTimeline(tl, 650).movingFaders).toContain(0);
  });
  it("rocker direction is shown", () => {
    const { tl } = lesson("master-scratch");
    expect(evaluateTimeline(tl, 800).rocker).toBe(1);
    expect(evaluateTimeline(tl, 1100).rocker).toBe(-1);
  });
  it("acknowledgement flash follows firmware §9.8", () => {
    expect([0, 50, 120, 200, 260].map(ackLevel)).toEqual([0, 1, 0, 1, 0]);
  });
  it("LED levels are always 0..1 (single-colour brightness)", () => {
    for (const l of HARDWARE_LESSONS) {
      if (!l.timeline) continue;
      for (let t = 0; t <= l.timeline.duration; t += 37) {
        const f = evaluateTimeline(l.timeline, t);
        for (const v of [...f.track, ...f.side]) expect(v >= 0 && v <= 1).toBe(true);
      }
    }
  });
});

describe("web guide preserved", () => {
  it("Web lessons are still exported unchanged", () => {
    expect(WEB_LESSONS.length).toBe(24);
    expect(WEB_LESSONS[0]!.id).toBe("play");
  });
});
