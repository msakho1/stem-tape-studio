/**
 * Turns the existing lesson data into frames for the 3D tutorial model.
 * Pure: the Web lessons keep their gesture cadence (guideFrames), the hardware
 * lessons keep their firmware timelines (hardwareTimeline). Nothing here
 * touches the instrument's reducer, gesture engine or audio.
 */
import type { Control } from "@/device/geometry";
import { buildFrames, type MiniMotion } from "@/device/guideFrames";
import { evaluateTimeline, type HwButton, type HwTimeline, type LedSpec } from "@/guide/hardwareTimeline";
import type { TutorialFrame, ViewFocus } from "./modelMap";

export interface TutorialTimeline {
  /** Loop length in the timeline's own milliseconds. */
  cycle: number;
  focus: ViewFocus;
  frameAt(t: number): TutorialFrame;
}

const NO_LEDS: readonly number[] = [0, 0, 0, 0, 0, 0, 0, 0];
const FADER_REST = 0.8;
const isFader = (c: Control) => c.startsWith("fader-");
const isRocker = (c: Control) => c === "rocker-fwd" || c === "rocker-rwd";

/** A Web lesson: qualifiers engage first, then the target taps, holds or travels. */
export function webLessonTimeline(
  highlight: readonly Control[],
  held: readonly Control[],
  motion: MiniMotion,
): TutorialTimeline {
  const target = highlight.filter((c) => !held.includes(c));
  const { frames, cycle } = buildFrames([...target], [...held], motion);
  const focus: ViewFocus = {
    controls: [
      ...target.map((control) => ({ control, weight: 1 })),
      ...held.map((control) => ({ control, weight: 0.4 })),
    ],
  };

  const frameAt = (t: number): TutorialFrame => {
    const time = ((t % cycle) + cycle) % cycle;
    let i = 0;
    for (let k = 0; k < frames.length; k++) if ((frames[k]?.at ?? Infinity) <= time) i = k;
    const from = frames[i]?.at ?? 0;
    const to = frames[i + 1]?.at ?? cycle;
    const phase = to > from ? (time - from) / (to - from) : 0;
    let active = (frames[i]?.active ?? []) as Control[];
    // One rocker cannot lean both ways: show forward, then reverse.
    if (active.includes("rocker-fwd") && active.includes("rocker-rwd")) {
      const drop: Control = phase < 0.5 ? "rocker-rwd" : "rocker-fwd";
      active = active.filter((c) => c !== drop);
    }
    const faders = [FADER_REST, FADER_REST, FADER_REST, FADER_REST];
    for (const c of active) {
      if (!isFader(c) || to - from < 1000) continue;
      const n = Number(c.slice("fader-".length)) - 1;
      faders[n] = 0.45 + 0.35 * Math.cos(2 * Math.PI * phase);
    }
    return { pressed: active.filter((c) => !isFader(c)), highlight: active, faders, leds: NO_LEDS, ghost: null };
  };
  return { cycle, focus, frameAt };
}

const HW_CONTROL: Record<HwButton, Control> = {
  play: "play",
  function: "function",
  "volume-minus": "volume-minus",
  "volume-plus": "volume-plus",
  "track-1": "track-button-1",
  "track-2": "track-button-2",
  "track-3": "track-button-3",
  "track-4": "track-button-4",
};

/** Rest between loops of a hardware demonstration, in timeline milliseconds. */
export const HW_REST_MS = 900;

const lit = (row: LedSpec[] | undefined) => !!row?.some((s) => s !== 0);

/** A hardware lesson: the firmware timeline, evaluated as authored. */
export function hardwareLessonTimeline(tl: HwTimeline): TutorialTimeline {
  const weights = new Map<Control, number>();
  let sideLeds = lit(tl.initialLeds?.side);
  for (const s of tl.steps) {
    for (const b of s.press ?? []) weights.set(HW_CONTROL[b], 1);
    if (s.rocker === 1) weights.set("rocker-fwd", 1);
    if (s.rocker === -1) weights.set("rocker-rwd", 1);
    if (lit(s.leds?.side)) sideLeds = true;
  }
  const rockerOnly = [...weights.keys()].some(isRocker);
  const focus: ViewFocus = {
    controls: [...weights].map(([control, weight]) => ({ control, weight })),
    // The rocker is on the opposite edge; when it is the gesture it wins.
    sideLeds: sideLeds && !rockerOnly,
  };
  const frameAt = (t: number): TutorialFrame => {
    const f = evaluateTimeline(tl, Math.min(Math.max(t, 0), tl.duration));
    const pressed: Control[] = f.pressed.map((b) => HW_CONTROL[b]);
    if (f.rocker === 1) pressed.push("rocker-fwd");
    if (f.rocker === -1) pressed.push("rocker-rwd");
    return {
      pressed,
      highlight: [...pressed, ...f.movingFaders.map((i) => `fader-${i + 1}` as Control)],
      faders: f.faders,
      leds: [...f.track, ...f.side],
      ghost: f.ghost,
    };
  };
  return { cycle: tl.duration + HW_REST_MS, focus, frameAt };
}
