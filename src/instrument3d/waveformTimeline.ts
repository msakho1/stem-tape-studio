/** Illustrative, deterministic signals. No audio data, clock or engine access. */
export const STEM_ORDER = ["vocals", "drums", "bass", "instruments"] as const;
export const TRANSITION_ORDER = [1, 2, 3, 0] as const;
const clamp = (v: number) => Math.max(0, Math.min(1, v));
const smooth = (v: number) => { const t = clamp(v); return t * t * (3 - 2 * t); };
export function transitionMix(progress: number, lane: number): number {
  const order = TRANSITION_ORDER.indexOf(lane as 0 | 1 | 2 | 3);
  return smooth((progress - 3.55) * 4 - order);
}
export function waveState(progress: number, reduced = false) {
  const p = reduced ? 1 : Math.max(0, Math.min(5, progress));
  const scratch = Math.max(0, 1 - Math.abs(p - 2) * 1.7);
  const loop = Math.max(0, 1 - Math.abs(p - 3) * 1.7);
  return {
    progress: p,
    opacity: reduced ? 0.42 : smooth(p * 2),
    split: smooth(p * 1.7) * (1 - smooth((p - 4.55) * 2.3)),
    browserSplit: smooth((p - 4.55) * 2.3),
    phase: p * 2.3 + scratch * Math.sin(p * Math.PI * 6) * 1.8,
    stretch: 1 + scratch * Math.sin(p * 7) * 0.55,
    loop,
    loopLength: 1 - smooth((p - 2.6) * 1.3) * 0.75,
    second: smooth((p - 3.35) * 3) * (1 - smooth((p - 4.65) * 3)),
  };
}
/** Transient-rich amplitude envelope: asymmetric attacks, harmonics and noise-like detail. */
export function signalAt(x: number, lane: number, song = 0): number {
  const t = x + song * 1.713;
  const noise = Math.sin(t * 113.7 + lane * 7.1) * Math.sin(t * 47.3 + lane * 2.8);
  const beat = ((t * (lane === 1 ? 3.8 : 1.4) % 1) + 1) % 1;
  const transient = Math.exp(-beat * (lane === 1 ? 18 : 5));
  const envelope = 0.16 + 0.5 * transient + 0.28 * Math.abs(Math.sin(t * 2.7 + lane));
  return envelope * (0.24 + 0.76 * Math.abs(Math.sin(t * (lane === 2 ? 13 : 31) + lane) * 0.65 + noise * 0.35));
}
export function waveformAmplitude(x: number, lane: number, song: number, state: ReturnType<typeof waveState>): number {
  const phase = x * state.stretch + state.phase;
  const period = state.loopLength * 2.2;
  const captured = ((phase % period) + period) % period;
  return signalAt(phase, lane, song) * (1 - state.loop) + signalAt(captured, lane, song) * state.loop;
}