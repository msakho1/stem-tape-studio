/**
 * STEM TAPE's own mapping between the SP-1 model's parts and the web
 * instrument's controls and LEDs. Pure data and maths: no three.js, no React.
 *
 * Units are millimetres in the model's glTF space: +x is the PLAY/FUNCTION
 * rail, +y is out of the top face, -z is the VOL edge (screen-up).
 * The part geometry comes from the model; every control assignment here is
 * STEM TAPE's and follows src/device/geometry.ts.
 */
import {
  FADER_CY_BOTTOM,
  FADER_TRAVEL,
  FADER_X,
  type Control,
} from "@/device/geometry";
import type { PHYSICAL_LED_MAP } from "@/leds/sp1LedEngine";

export type PhysicalLed = (typeof PHYSICAL_LED_MAP)[number]["id"];
export type Vec3 = readonly [number, number, number];

/** Model node that moves for each control. Both rocker halves share one body. */
export const CONTROL_NODE: Record<Control, string> = {
  play: "Button.Play",
  function: "Button.Function",
  "volume-minus": "Button.VolumeMinus",
  "volume-plus": "Button.VolumePlus",
  "rocker-fwd": "Rocker",
  "rocker-rwd": "Rocker",
  "track-button-1": "Button.Track1",
  "track-button-2": "Button.Track2",
  "track-button-3": "Button.Track3",
  "track-button-4": "Button.Track4",
  "fader-1": "Fader1",
  "fader-2": "Fader2",
  "fader-3": "Fader3",
  "fader-4": "Fader4",
};

/** Physical LED slot → model node. side-led-1 is the one nearest PLAY. */
export const LED_NODE: Record<string, string> = {
  "track-led-1": "LED.Track1",
  "track-led-2": "LED.Track2",
  "track-led-3": "LED.Track3",
  "track-led-4": "LED.Track4",
  "side-led-1": "LED.Side1",
  "side-led-2": "LED.Side2",
  "side-led-3": "LED.Side3",
  "side-led-4": "LED.Side4",
};

/** Outward normal of the face each LED sits on (for its glow). */
export const LED_NORMAL: Record<string, Vec3> = {
  "track-led-1": [0, 1, 0],
  "track-led-2": [0, 1, 0],
  "track-led-3": [0, 1, 0],
  "track-led-4": [0, 1, 0],
  "side-led-1": [1, 0, 0],
  "side-led-2": [1, 0, 0],
  "side-led-3": [1, 0, 0],
  "side-led-4": [1, 0, 0],
};

/**
 * Button travel. Direction is into the body; distance is the model's own
 * figure times PRESS_GAIN so a sub-millimetre click still reads on screen.
 */
export const PRESS_GAIN = 1.5;
export const PRESS: Partial<Record<Control, { dir: Vec3; travelMm: number }>> = {
  play: { dir: [-1, 0, 0], travelMm: 0.5 },
  function: { dir: [-1, 0, 0], travelMm: 0.5 },
  "volume-minus": { dir: [0, 0, 1], travelMm: 0.3 },
  "volume-plus": { dir: [0, 0, 1], travelMm: 0.3 },
  "track-button-1": { dir: [0, -1, 0], travelMm: 0.35 },
  "track-button-2": { dir: [0, -1, 0], travelMm: 0.35 },
  "track-button-3": { dir: [0, -1, 0], travelMm: 0.35 },
  "track-button-4": { dir: [0, -1, 0], travelMm: 0.35 },
};

/** Rocker swing about the vertical axis; negative angle is forward (-z). */
export const ROCKER_MAX_RAD = 0.045;
export const ROCKER_DRAG_GAIN = 1.6;

/** Fader travel along the slot (model's authoring axis; glTF z is its negative). */
export const FADER_MIN_MM = -5.225;
export const FADER_MAX_MM = 5.025;
export const FADER_X_MM = [-17.85, -8.65, 0.55, 9.75] as const;
const FADER_PITCH_MM = 9.2;
const FADER_PITCH_UNITS = FADER_X[1] - FADER_X[0];

/** Height of the plane the finger slides on (fader cap tops). */
export const TOUCH_PLANE_Y_MM = 5.2;

const clamp01 = (n: number) => (n < 0 ? 0 : n > 1 ? 1 : n);

/** Fader value 0..1 → glTF z of the fader node, in mm. Value 1 is nearest VOL. */
export function faderValueToZmm(value: number): number {
  return -(FADER_MIN_MM + clamp01(value) * (FADER_MAX_MM - FADER_MIN_MM));
}

/** Unclamped inverse, so a finger past the end of the slot keeps its offset. */
export function zmmToFaderValue(zmm: number): number {
  return (-zmm - FADER_MIN_MM) / (FADER_MAX_MM - FADER_MIN_MM);
}

/**
 * A point on the touch plane → the SVG surface's user space, so the existing
 * pointer maths (fader grab offsets, rocker scratch travel) is reused as is.
 */
export function planeToUserSpace(xmm: number, zmm: number): { x: number; y: number } {
  return {
    x: FADER_X[0] + ((xmm - FADER_X_MM[0]) / FADER_PITCH_MM) * FADER_PITCH_UNITS,
    y: FADER_CY_BOTTOM - zmmToFaderValue(zmm) * FADER_TRAVEL,
  };
}

export interface HitBox {
  control: Control;
  min: Vec3;
  max: Vec3;
}

const Y0 = -5.5;
const Y1 = 7;
const COL = 4.4; // half of a 8.8 mm column inside the 9.2 mm pitch

/**
 * Invisible touch volumes. Edge-mounted controls extend outward past the body
 * so a fingertip never has to land on a 2 mm rail. None overlap.
 */
export const HIT_BOXES: readonly HitBox[] = [
  { control: "volume-minus", min: [-21.8, Y0, -42], max: [-13.9, Y1, -27.5] },
  { control: "volume-plus", min: [-13.8, Y0, -42], max: [-5.9, Y1, -27.5] },
  { control: "rocker-fwd", min: [-34, Y0, -27.5], max: [-19.6, Y1, -20.5] },
  { control: "rocker-rwd", min: [-34, Y0, -20.5], max: [-19.6, Y1, -13.5] },
  { control: "play", min: [19.6, Y0, -27.2], max: [33, Y1, -13.4] },
  { control: "function", min: [19.6, Y0, 13.6], max: [33, Y1, 27.4] },
  ...FADER_X_MM.map(
    (cx, i): HitBox => ({
      control: `fader-${i + 1}` as Control,
      min: [cx - COL, Y0, -10.2],
      max: [cx + COL, Y1, 10.2],
    }),
  ),
  ...FADER_X_MM.map(
    (cx, i): HitBox => ({
      control: `track-button-${i + 1}` as Control,
      min: [cx - COL, Y0, 15.4],
      max: [cx + COL, Y1, 26.2],
    }),
  ),
];

/** The box the camera frames: the body plus its protruding controls. */
export const FRAME_MIN: Vec3 = [-25.6, -4.6, -33.4];
export const FRAME_MAX: Vec3 = [26.2, 6.2, 32.6];

/** LED brightness 0..127 → 0..1 light output (perceptual, like the SVG cores). */
export function ledLevel(brightness: number, lights: "full" | "dim"): number {
  const b = clamp01(brightness / 127);
  return lights === "dim" ? b * 0.28 : b;
}

/** Damped spring step for a control's 0..1 press amount. */
export function springStep(
  s: { x: number; v: number },
  target: number,
  dt: number,
  omega = 85,
  zeta = 0.62,
): boolean {
  // Fixed small substeps: a slow frame must never make the spring overshoot away.
  const span = Math.min(Math.max(dt, 0), 1 / 20);
  const n = Math.max(1, Math.ceil(span * 480));
  const h = span / n;
  for (let i = 0; i < n; i++) {
    const a = omega * omega * (target - s.x) - 2 * zeta * omega * s.v;
    s.v += a * h;
    s.x += s.v * h;
  }
  if (Math.abs(target - s.x) < 0.002 && Math.abs(s.v) < 0.05) {
    s.x = target;
    s.v = 0;
    return false;
  }
  return true;
}

// ------------------------------------------------------------ tutorials ----

/** One moment of a gesture demonstration, as the model should show it. */
export interface TutorialFrame {
  /** Buttons and rocker halves held down. */
  pressed: readonly Control[];
  /** Controls to tint so a sub-millimetre press reads at card size. */
  highlight: readonly Control[];
  /** Fader positions 0..1. */
  faders: readonly number[];
  /** Eight LED levels 0..1 in PHYSICAL_LED_MAP order (track 1-4, side 1-4). */
  leds: readonly number[];
  /** Marker for a held stem volume (soft takeover). */
  ghost?: { i: number; pos: number } | null;
}

export interface ViewFocus {
  controls: readonly { control: Control; weight: number }[];
  /** The demonstration is read from the side LEDs on the PLAY rail. */
  sideLeds?: boolean;
}

/** The instrument's playing angle: camera direction from the body centre. */
export const PLAY_VIEW: Vec3 = [0.06, 1, -0.2];

/**
 * Default camera direction for a tutorial: lean toward whichever edge carries
 * the controls being taught. PLAY/FUNCTION and the side LEDs are on +x, the
 * rocker on -x, VOL on -z; track buttons and faders are on the top face.
 */
export function viewDirFor(focus: ViewFocus): Vec3 {
  let x = PLAY_VIEW[0];
  let z = PLAY_VIEW[2];
  for (const { control, weight } of focus.controls) {
    if (control === "play" || control === "function") x += 0.5 * weight;
    else if (control === "rocker-fwd" || control === "rocker-rwd") x -= 0.6 * weight;
    else if (control === "volume-minus" || control === "volume-plus") z -= 0.5 * weight;
  }
  if (focus.sideLeds) x += 0.3;
  return [Math.max(-0.62, Math.min(0.62, x)), 1, Math.max(-0.7, Math.min(-0.2, z))];
}
