import type { TutorialFrame, Vec3 } from "./modelMap";
import { chapterState } from "./waveformTimeline";
import { introState } from "./djIntroTimeline";

export const SHOWCASE_CHAPTERS = [
  { title: "STEM TAPE", label: "A DJ deck in your pocket", body: "An entire world of mixing, scratching, looping, live effects and musical experimentation inside the original Teenage Engineering Stem Player." },
  { title: "Four stems. Endless possibilities.", label: "SP-1 · STEM TAPE firmware", body: "Every song becomes four independent stereo tracks. Isolate, mix and rearrange the individual elements of a recording in real time." },
  { title: "Manipulate time.", label: "SP-1 · STEM TAPE firmware", body: "Scratch an individual vocal while the drums keep playing. Reverse the bass while everything else moves forward. Bend pitch, play at half speed and return to the original tempo. All without interrupting the performance." },
  { title: "Turn a moment into a composition.", label: "SP-1 · STEM TAPE firmware", body: "Capture a beat-synchronized loop and reshape it as you play. Change its length, shift its pitch and introduce filter, echo, distortion and stutter. Apply effects to the entire song or an individual stem. Make something completely different out of the music you already love." },
  { title: "Seamless Mashup and transition", label: "SP-1 · ST84 firmware", body: "Imagine the drums from a J Dilla track playing alongside the vocals from an entirely different song. Automatically matched in tempo.\n\nTransition between recordings one stem at a time, or stay somewhere in between. Scratch, reverse, loop and apply effects to your mashup in real time." },
] as const;

interface Pose { direction: Vec3; target: Vec3; zoom: number; faders: Vec3 | readonly number[]; leds: readonly number[] }
const POSES: readonly Pose[] = [
  { direction: [0.72, 1, -0.48], target: [0, 0, 0], zoom: 1, faders: [0.65, 0.65, 0.65, 0.65], leds: [1, 1, 1, 1, 1, 0, 0, 0] },
  { direction: [0.06, 1, -0.15], target: [-3, 0, 0], zoom: 1.1, faders: [0.2, 0.9, 0.45, 0.72], leds: [1, 1, 1, 1, 0.2, 0, 0, 0] },
  { direction: [-0.85, 0.85, -0.5], target: [-17, 1, -18], zoom: 1.72, faders: [0.5, 0.8, 0.6, 0.3], leds: [0.3, 0.3, 0.3, 0.3, 1, 0.25, 0, 0] },
  { direction: [0.42, 1, 0.48], target: [-3, 0, 16], zoom: 1.5, faders: [0.7, 0.4, 0.8, 0.55], leds: [1, 0.2, 1, 0.2, 0, 1, 1, 0] },
  { direction: [0.72, 1, -0.2], target: [0, 0, 0], zoom: 1.08, faders: [0.25, 0.75, 0.3, 0.85], leds: [0.3, 1, 0.3, 1, 1, 1, 1, 1] },
  { direction: [0.12, 1, -0.32], target: [0, 0, 0], zoom: 1, faders: [0.65, 0.65, 0.65, 0.65], leds: [1, 1, 1, 1, 0, 0, 0, 0] },
];
export const clampProgress = (n: number) => Math.max(0, Math.min(5, Number.isFinite(n) ? n : 0));
const mix = (a: number, b: number, t: number) => a + (b - a) * t;
const vector = (a: Vec3, b: Vec3, t: number): Vec3 => [mix(a[0], b[0], t), mix(a[1], b[1], t), mix(a[2], b[2], t)];

/** Pure reversible scroll samples. No elapsed clock, instrument state or engine. */
export function showcaseSample(progress: number, reducedMotion = false, intro = 1) {
  const p = clampProgress(progress);
  const i = Math.floor(p);
  const a = POSES[reducedMotion ? 5 : i] ?? POSES[0]!;
  const b = POSES[reducedMotion ? 5 : Math.min(5, i + 1)] ?? a;
  const u = reducedMotion ? 0 : p - i;
  const t = u * u * (3 - 2 * u);
  const rocker = reducedMotion ? 0 : Math.sin(Math.PI * 4 * (p - 1.5)) * Math.max(0, 1 - Math.abs(p - 2) * 2);
  const held = !reducedMotion && p > 2.6 && p < 3.5;
  const frame: TutorialFrame = {
    pressed: held ? ["function", "track-button-1", "track-button-3"] : [],
    highlight: held ? ["function", "track-button-1", "track-button-3"] : [],
    faders: a.faders.map((v, k) => mix(v, b.faders[k] ?? v, t)),
    leds: a.leds.map((v, k) => mix(v, b.leds[k] ?? v, t)),
  };
  // Chapter 01 opening: the LEDs come on as the SP-1 resolves out of the DJ setup.
  const lit = introState(intro, reducedMotion).leds;
  if (lit < 1) frame.leds = frame.leds.map((v) => v * lit);
  const waves = chapterState(p, reducedMotion);
  const envelope = Math.sin(Math.PI * waves.t) ** 2;
  if (!reducedMotion && waves.chapter === 1) frame.faders = frame.faders.map((v, lane) => mix(v, waves.faders[lane] ?? v, envelope));
  if (!reducedMotion && waves.chapter === 5) {
    frame.leds = frame.leds.map((value, index) => index === 4 ? waves.browserPlay : value);
    frame.pressed = waves.t > 0.7 && waves.t < 0.8 ? ["play"] : [];
    frame.highlight = waves.browserPlay > 0 ? ["play"] : [];
  }
  const syncedRocker = !reducedMotion && waves.chapter === 2 ? Math.max(-1, Math.min(1, waves.speed / 2)) * envelope : rocker;
  return { direction: vector(a.direction, b.direction, t), target: vector(a.target, b.target, t), zoom: mix(a.zoom, b.zoom, t), rocker: syncedRocker, frame };
}