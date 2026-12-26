import { FRAME_MAX, FRAME_MIN, type Vec3 } from "./modelMap";
import { clamp, smooth } from "./waveformTimeline";

/**
 * Chapter 01 opening: a DJ setup condensed into the SP-1. Pure and reversible:
 * every value is a function of the scroll fraction, with no clock or engine.
 * The setup is drawn at a reduced scale so it shares the SP-1's lights and desk.
 */
export const DJ_HALF_W = 109;
export const DJ_HALF_D = 34;
/** Flush top of the three bodies above the desk. */
export const DJ_TOP = 18;
/** Desk-level point under the centre of the SP-1: where everything is pulled. */
export const DJ_CENTRE: Vec3 = [(FRAME_MIN[0] + FRAME_MAX[0]) / 2, FRAME_MIN[1], (FRAME_MIN[2] + FRAME_MAX[2]) / 2];
const COVER = 1.04;
/** Setup width lands on the SP-1's long edge after the quarter-turn; depth on its short edge. */
export const DJ_SCALE: Vec3 = [
  ((FRAME_MAX[2] - FRAME_MIN[2]) * COVER) / (DJ_HALF_W * 2),
  (FRAME_MAX[1] - FRAME_MIN[1] + 0.8) / DJ_TOP,
  ((FRAME_MAX[0] - FRAME_MIN[0]) * COVER) / (DJ_HALF_D * 2),
];
export const DJ_LAG = 0.9;
export const DJ_SWIRL = 0.35;
export const DJ_LIFT = 5;
export const DJ_SINK_XZ = 0.14;
export const DJ_SINK_Y = 0.72;

export function introState(value: number, reduced = false) {
  const i = reduced ? 1 : clamp(Number.isFinite(value) ? value : 1);
  const pull = smooth((i - 0.2) / 0.5);
  return {
    intro: i,
    /** Vacuum: 0 a full setup, 1 everything inside the SP-1 silhouette. */
    pull,
    /** The condensed mass drains into the SP-1, which surfaces through it. */
    sink: smooth((i - 0.7) / 0.16),
    camera: smooth((i - 0.24) / 0.62),
    setup: i < 0.86,
    product: i >= 0.7,
    leds: smooth((i - 0.84) / 0.12),
    ripples: smooth((i - 0.9) / 0.1),
    shadow: 1 + 1.7 * (1 - pull),
    spin: i * Math.PI * 5,
    arm: i * 0.12,
    faders: [0.5 + 0.38 * Math.sin(i * 9), 0.5 + 0.38 * Math.sin(i * 7 + 2)] as const,
    cross: Math.sin(i * 8) * 0.85,
    pitch: 0.5 + 0.3 * Math.sin(i * 5),
  };
}
export type IntroState = ReturnType<typeof introState>;

/** How far a point has been drawn in: the centre goes first, the edges lag and then rush. */
export function pullWeight(x: number, z: number, pull: number): number {
  const d = Math.hypot((x - DJ_CENTRE[0]) / DJ_HALF_W, (z - DJ_CENTRE[2]) / DJ_HALF_D) / Math.SQRT2;
  return smooth(pull * (1 + DJ_LAG) - d * DJ_LAG);
}

/** World-space vacuum. Mirrored in the vertex shader of DjSetup; keep the two identical. */
export function djWarp(p: Vec3, pull: number, sink: number, dive = 0): Vec3 {
  let ox = p[0] - DJ_CENTRE[0];
  let oz = p[2] - DJ_CENTRE[2];
  const d = Math.hypot(ox / DJ_HALF_W, oz / DJ_HALF_D) / Math.SQRT2;
  const w = smooth(pull * (1 + DJ_LAG) - d * DJ_LAG);
  const a = w * Math.PI / 2 + Math.sin(w * Math.PI) * DJ_SWIRL * d;
  ox *= 1 + (DJ_SCALE[0] - 1) * w;
  oz *= 1 + (DJ_SCALE[2] - 1) * w;
  const ca = Math.cos(a), sa = Math.sin(a);
  let x = ca * ox - sa * oz;
  let z = sa * ox + ca * oz;
  let h = (p[1] - DJ_CENTRE[1]) * (1 + (DJ_SCALE[1] - 1) * w);
  h += Math.sin(w * Math.PI) * DJ_LIFT * d;
  h *= 1 - dive * w * w;
  x *= 1 - DJ_SINK_XZ * sink;
  z *= 1 - DJ_SINK_XZ * sink;
  h *= 1 - DJ_SINK_Y * sink;
  return [DJ_CENTRE[0] + x, DJ_CENTRE[1] + h, DJ_CENTRE[2] + z];
}
