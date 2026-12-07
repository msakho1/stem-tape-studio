/**
 * Hardware gesture timeline model for the SP-1 firmware guide.
 *
 * A lesson's animation is an ordered list of steps. Each step presses or
 * releases buttons, moves the rocker or a fader, and/or replaces an LED row.
 * Control state PERSISTS between steps (a button pressed at step 2 stays down
 * until a later step releases it), so multi-step gestures such as
 * "hold PLAY, then press FUNCTION, then release both" are expressed exactly.
 *
 * LEDs are single-colour on the hardware: every LED value here is brightness
 * only, 0..1 (firmware 0..255 / 255).
 */

export type HwButton =
  | "play"
  | "function"
  | "volume-minus"
  | "volume-plus"
  | "track-1"
  | "track-2"
  | "track-3"
  | "track-4";

export type HwFaderIndex = 0 | 1 | 2 | 3;
export type RockerDir = -1 | 0 | 1;

/** Brightness at time `t` ms after the step that set it. */
export type LedSpec =
  | number
  | { k: "meter"; seed: number; floor?: number; scale?: number }
  | { k: "beat"; bpm: number; level?: number; invert?: boolean }
  | { k: "chase"; idx: number; bpm: number }
  | { k: "ack" }
  | { k: "blink"; on: number; off: number; level?: number }
  | { k: "stutter"; periodMs: number; level?: number }
  /** Piecewise-linear [ms, level] points; holds the last level afterwards. */
  | { k: "seq"; pts: [number, number][] }
  /**
   * Step levels [ms, level]: each level is held until the next point (no fade).
   * Used for the st78 song-navigation confirmations, which are steps, not fades.
   */
  | { k: "steps"; pts: [number, number][] };

export interface LedRows {
  track?: LedSpec[];
  side?: LedSpec[];
}

export interface HwStep {
  at: number;
  press?: HwButton[];
  release?: HwButton[];
  rocker?: RockerDir;
  /** Move a fader to `to` (0 = bottom, 1 = top) linearly over `ms`. */
  fader?: { i: HwFaderIndex; to: number; ms?: number }[];
  leds?: LedRows;
  /** Ghost marker showing a held stem volume (soft takeover); null clears it. */
  ghost?: { i: HwFaderIndex; pos: number } | null;
  caption?: string;
}

export interface HwTimeline {
  duration: number;
  initialFaders?: [number, number, number, number];
  initialLeds?: LedRows;
  steps: HwStep[];
  /** Set when the demo is deliberately slowed or compressed; shown to the user. */
  timingNote?: string;
}

export interface HwFrame {
  pressed: HwButton[];
  rocker: RockerDir;
  faders: number[];
  movingFaders: number[];
  track: number[];
  side: number[];
  ghost: { i: HwFaderIndex; pos: number } | null;
  caption: string;
}

/**
 * Playback rate for every hardware-guide animation.
 *
 * Lesson timelines are authored in the firmware's own milliseconds, so they
 * cannot be edited to slow the demo down without lying about the device.
 * Instead the illustration advances its clock slower than wall time: one
 * millisecond of timeline costs 1 / HW_GUIDE_PLAYBACK_RATE milliseconds of
 * watching. Steps, fader travel, LED meters, beats and captions all slow
 * together, so a gesture still looks the way the firmware performs it, just
 * readable.
 */
export const HW_GUIDE_PLAYBACK_RATE = 0.4;

/** Timeline milliseconds reached after `elapsedMs` of wall-clock watching. */
export function hwGuideTimelineMs(elapsedMs: number): number {
  return elapsedMs * HW_GUIDE_PLAYBACK_RATE;
}

const clamp01 = (v: number) => (v < 0 ? 0 : v > 1 ? 1 : v);

/** Firmware acknowledgement flash (ref §9.8): dark 0–40, on 40–110, dark 110–170, on 170–240, dark. */
export function ackLevel(t: number): number {
  return (t >= 40 && t < 110) || (t >= 170 && t < 240) ? 1 : 0;
}

export function evalLed(spec: LedSpec | undefined, t: number): number {
  if (spec === undefined) return 0;
  if (typeof spec === "number") return clamp01(spec);
  switch (spec.k) {
    case "meter": {
      const s = spec.seed;
      const raw = Math.abs(Math.sin(t / (150 + s * 37) + s) * Math.sin(t / (90 + s * 11) + s * 2.1));
      const floor = spec.floor ?? 0.18;
      return clamp01((floor + (1 - floor) * raw) * (spec.scale ?? 1));
    }
    case "beat": {
      const period = 60000 / spec.bpm;
      const phase = (t % period) / period;
      const level = spec.level ?? 1;
      if (spec.invert) return phase < 0.14 ? 0 : level;
      return phase < 0.2 ? level : 0;
    }
    case "chase": {
      const period = 60000 / spec.bpm;
      return Math.floor(t / period) % 4 === spec.idx ? 1 : 0;
    }
    case "ack":
      return ackLevel(t);
    case "blink":
      return t % (spec.on + spec.off) < spec.on ? (spec.level ?? 1) : 0;
    case "stutter":
      return t % spec.periodMs < spec.periodMs / 2 ? (spec.level ?? 1) : 0.25;
    case "steps": {
      let v = 0;
      for (const [at, level] of spec.pts) {
        if (t >= at) v = level;
        else break;
      }
      return clamp01(v);
    }
    case "seq": {
      const p = spec.pts;
      if (p.length === 0) return 0;
      if (t <= p[0]![0]) return clamp01(p[0]![1]);
      for (let i = 1; i < p.length; i++) {
        const [t1, v1] = p[i]!;
        const [t0, v0] = p[i - 1]!;
        if (t <= t1) return clamp01(t1 === t0 ? v1 : v0 + ((v1 - v0) * (t - t0)) / (t1 - t0));
      }
      return clamp01(p[p.length - 1]![1]);
    }
  }
}

/** Deterministic frame at time t (ms, 0..duration). Pure. */
export function evaluateTimeline(tl: HwTimeline, t: number): HwFrame {
  const pressed = new Set<HwButton>();
  let rocker: RockerDir = 0;
  const faders = [...(tl.initialFaders ?? [0.75, 0.75, 0.75, 0.75])];
  const moving = new Set<number>();
  let trackRow = tl.initialLeds?.track ?? [];
  let sideRow = tl.initialLeds?.side ?? [];
  let trackAt = 0;
  let sideAt = 0;
  let ghost: HwFrame["ghost"] = null;
  let caption = "";

  for (const s of tl.steps) {
    if (s.at > t) break;
    s.release?.forEach((b) => pressed.delete(b));
    s.press?.forEach((b) => pressed.add(b));
    if (s.rocker !== undefined) rocker = s.rocker;
    for (const f of s.fader ?? []) {
      const ms = f.ms ?? 0;
      const from = faders[f.i]!;
      const dt = t - s.at;
      if (ms > 0 && dt < ms) {
        faders[f.i] = from + ((f.to - from) * dt) / ms;
        moving.add(f.i);
      } else {
        faders[f.i] = f.to;
        moving.delete(f.i);
      }
    }
    if (s.leds?.track) {
      trackRow = s.leds.track;
      trackAt = s.at;
    }
    if (s.leds?.side) {
      sideRow = s.leds.side;
      sideAt = s.at;
    }
    if (s.ghost !== undefined) ghost = s.ghost;
    if (s.caption !== undefined) caption = s.caption;
  }

  return {
    pressed: [...pressed],
    rocker,
    faders,
    movingFaders: [...moving],
    track: [0, 1, 2, 3].map((i) => evalLed(trackRow[i], t - trackAt)),
    side: [0, 1, 2, 3].map((i) => evalLed(sideRow[i], t - sideAt)),
    ghost,
    caption,
  };
}

/** A control's press interval, for timing validation. */
export interface PressSpan {
  control: HwButton | "rocker-up" | "rocker-down";
  down: number;
  up: number;
}

/** Every press/release span in timeline order (unreleased presses end at duration). */
export function pressSpans(tl: HwTimeline): PressSpan[] {
  const open = new Map<PressSpan["control"], number>();
  const out: PressSpan[] = [];
  let rocker: RockerDir = 0;
  const close = (c: PressSpan["control"], at: number) => {
    const d = open.get(c);
    if (d !== undefined) {
      out.push({ control: c, down: d, up: at });
      open.delete(c);
    }
  };
  for (const s of tl.steps) {
    s.release?.forEach((b) => close(b, s.at));
    s.press?.forEach((b) => {
      if (!open.has(b)) open.set(b, s.at);
    });
    if (s.rocker !== undefined && s.rocker !== rocker) {
      if (rocker === 1) close("rocker-up", s.at);
      if (rocker === -1) close("rocker-down", s.at);
      if (s.rocker === 1) open.set("rocker-up", s.at);
      if (s.rocker === -1) open.set("rocker-down", s.at);
      rocker = s.rocker;
    }
  }
  for (const [c, d] of open) out.push({ control: c, down: d, up: tl.duration });
  return out.sort((a, b) => a.down - b.down);
}

/* ---- shared LED presets (BPM 120 → 500 ms beat) ---- */
export const DEMO_BPM = 120;
export const METERS: LedSpec[] = [0, 1, 2, 3].map((seed) => ({ k: "meter", seed }));
export const BEAT: LedSpec = { k: "beat", bpm: DEMO_BPM };
export const CHASE: LedSpec[] = [0, 1, 2, 3].map((idx) => ({ k: "chase", idx, bpm: DEMO_BPM }));
/** Side row while playing with no loop: S4 beat pulse only. */
export const PLAYING_SIDE: LedSpec[] = [0, 0, 0, BEAT];
/** Illustrative battery gauge (1–4 LEDs from S1). Never a percentage. */
export const GAUGE: LedSpec[] = [1, 1, 0, 0];
export const ACK_ALL: LedRows = { track: [{ k: "ack" }, { k: "ack" }, { k: "ack" }, { k: "ack" }], side: [{ k: "ack" }, { k: "ack" }, { k: "ack" }, { k: "ack" }] };
/** 110/255 — "held still" level used by scratch lights. */
export const STILL = 110 / 255;
/** 150/255 — reverse steady level. */
export const REVERSE_LEVEL = 150 / 255;
export const DARK4: LedSpec[] = [0, 0, 0, 0];

/** Documented firmware history, not download approval or hardware validation. */
export const HARDWARE_FIRMWARE_TIMELINE = [
  { buildTag: "st79", note: "Faster song uploads (streamed transfer). Fast-forward and rewind hold a steady speed when storage cannot keep up." },
] as const;
