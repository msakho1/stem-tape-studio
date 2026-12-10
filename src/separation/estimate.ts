/** Pure helpers: time estimates and device safeguards. No browser access. */
import type { SeparationModel } from "./models";

export type Backend = "webgpu" | "wasm";

export interface DeviceInfo {
  webgpu: boolean;
  /** navigator.deviceMemory (GB, capped at 8 by browsers), if exposed */
  deviceMemoryGB: number | null;
  ios: boolean;
  mobile: boolean;
}

/**
 * Range of expected processing time, seconds. The low end is the package
 * author's figure on a fast desktop; typical machines are slower, so the high
 * end is 3x (5x on phones). Estimates, not measurements of this device.
 */
export function estimateSeconds(model: SeparationModel, backend: Backend, durationS: number, mobile: boolean) {
  const base = model.rtf[backend] * durationS;
  return { low: base, high: base * (mobile ? 5 : 3) };
}

export function fmtMinutes(s: number): string {
  if (s < 60) return `${Math.max(1, Math.round(s))} s`;
  const m = s / 60;
  return m < 10 ? `${Math.round(m * 2) / 2} min` : `${Math.round(m)} min`;
}

export function fmtRange(r: { low: number; high: number }): string {
  return `${fmtMinutes(r.low)}–${fmtMinutes(r.high)}`;
}

/** Remaining seconds from measured segment times. Null until one segment finished. */
export function remainingSeconds(doneSegments: number, totalSegments: number, elapsedS: number): number | null {
  if (doneSegments <= 0 || totalSegments <= 0) return null;
  const per = elapsedS / doneSegments;
  return Math.max(0, per * (totalSegments - doneSegments));
}

export interface Safeguard {
  allowed: boolean;
  warning: string | null;
}

/**
 * Device safeguards. Only blocks where memory makes failure near-certain;
 * everything else is a warning. No limits on count, length or frequency.
 */
export function safeguard(model: SeparationModel, dev: DeviceInfo, durationS: number | null): Safeguard {
  const backend: Backend = dev.webgpu ? "webgpu" : "wasm";
  const peak = model.peakGB[backend];
  if (model.mode === "hq" && dev.ios) {
    return { allowed: false, warning: "High quality needs more memory than iPhone and iPad browsers allow a page. Use Fast, or a computer." };
  }
  if (model.mode === "hq" && dev.deviceMemoryGB !== null && dev.deviceMemoryGB < 8) {
    return { allowed: false, warning: `High quality needs about ${peak} GB of memory; this device reports ${dev.deviceMemoryGB} GB. Use Fast.` };
  }
  const warnings: string[] = [];
  if (!dev.webgpu) warnings.push("This browser has no GPU acceleration, so separation runs on the processor and is slower.");
  if (dev.mobile) warnings.push("On phones, keep this tab open and in front; the browser may stop it if memory runs low.");
  if (durationS !== null && durationS > 600) warnings.push("Long recording: expect a long run, and close other tabs first.");
  return { allowed: true, warning: warnings.length ? warnings.join(" ") : null };
}
