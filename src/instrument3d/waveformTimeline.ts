/** Illustrative, deterministic signals. No audio data, clock or engine access. */
export const STEM_ORDER = ["vocals", "drums", "bass", "instruments"] as const;
export const TRANSITION_ORDER = [1, 2, 3, 0] as const;
export const clamp = (v: number) => Math.max(0, Math.min(1, v));
export const smooth = (v: number) => { const t = clamp(v); return t * t * (3 - 2 * t); };
export function chapterState(progress: number, reduced = false) {
  const p = Math.max(0, Math.min(5, Number.isFinite(progress) ? progress : 0));
  const chapter = Math.min(5, Math.floor(p + 0.5));
  const t = reduced ? 0.65 : chapter === 0 ? p * 2 : chapter === 5 ? (p - 4.5) * 2 : p - chapter + 0.5;
  const edge = reduced ? 1 : chapter === 0 ? 1 - smooth((t - 0.88) / 0.12) : chapter === 5 ? smooth(t / 0.12) : smooth(t / 0.12) * (1 - smooth((t - 0.88) / 0.12));
  const split = smooth((t - 0.12) / 0.3);
  const faders = STEM_ORDER.map((_, lane) => 0.55 + Math.sin((t - 0.42) * Math.PI * 4 + lane * 1.4) * 0.35);
  // Integrals are continuous at all changes of direction; rocker follows the signed speed.
  const speed = t < 0.25 ? 1 : t < 0.5 ? -1 : t < 0.75 ? Math.cos((t - 0.5) * Math.PI * 16) * 2 : 0.5 + (t - 0.75) * 6;
  const phase = t < 0.25 ? t * 4 : t < 0.5 ? 1 - (t - 0.25) * 4 : t < 0.75 ? Math.sin((t - 0.5) * Math.PI * 16) / (Math.PI * 2) : (t - 0.75) * 2 + (t - 0.75) ** 2 * 12;
  const effect = t < 0.4 ? "capture" : t < 0.55 ? "filter" : t < 0.7 ? "echo" : t < 0.85 ? "distortion" : "stutter";
  return { chapter, t, edge, split, faders, speed, phase, effect, loopLength: 1 - smooth((t - 0.15) / 0.7) * 0.875,
    playback: t < 0.25 ? "FORWARD →" : t < 0.5 ? "← REVERSE" : t < 0.75 ? "SCRATCH ↔" : "VARISPEED →",
    browserSplit: smooth((t - 0.3) / 0.35), browserPlay: smooth((t - 0.7) / 0.25) };
}
export function transitionMix(progress: number, lane: number, reduced = false): number {
  const t = chapterState(progress, reduced).t;
  const order = TRANSITION_ORDER.indexOf(lane as 0 | 1 | 2 | 3);
  if (chapterState(progress, reduced).chapter === 4) {
    // Firmware announcement pacing: A, drums+bass from B, held mashup, then B.
    const swaps = t < 0.42 ? 2 * smooth((t - 0.12) / 0.3)
      : t < 0.62 ? 2 : 2 + 2 * smooth((t - 0.62) / 0.24);
    return smooth(swaps - order);
  }
  return smooth((t - 0.12) / 0.18 - order);
}
/** Transient-rich amplitude envelope: asymmetric attacks, harmonics and noise-like detail. */
export function signalAt(x: number, lane: number, song = 0): number {
  const t = x + song * 1.713;
  const noise = Math.sin(t * 113.7 + lane * 7.1) * Math.sin(t * 47.3 + lane * 2.8);
  const beat = ((t * (lane === 1 ? 3.8 : 1.4) % 1) + 1) % 1;
  const transient = Math.exp(-beat * (lane === 1 ? 18 : 5));
  return (0.16 + 0.5 * transient + 0.28 * Math.abs(Math.sin(t * 2.7 + lane))) * (0.24 + 0.76 * Math.abs(Math.sin(t * (lane === 2 ? 13 : 31) + lane) * 0.65 + noise * 0.35));
}
export function effectSignal(x: number, state: ReturnType<typeof chapterState>): number {
  const period = state.loopLength * 4;
  const captured = ((x + state.t * 8) % period + period) % period;
  const capture = smooth(state.t / 0.15);
  const raw = signalAt(x, 0) * (1 - capture) + signalAt(captured, 0) * capture;
  if (state.effect === "filter") return raw * (0.25 + 0.75 * (1 - smooth((state.t - 0.4) / 0.15))) * (0.7 + Math.sin(captured * 3) * 0.3);
  if (state.effect === "echo") return raw * 0.65 + signalAt(captured - 0.35, 0) * 0.35;
  if (state.effect === "distortion") return Math.min(0.62, raw * 2.8);
  if (state.effect === "stutter") return signalAt(Math.floor(captured * 8) / 8, 0) * (captured % 0.25 < 0.13 ? 1 : 0.08);
  return raw;
}
