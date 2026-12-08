import type { UploadOutcome } from "@/sp1/library/flows";

/** Typical fast-stream throughput measured on a physical SP-1 (~289.9 kB/s). */
export const DEFAULT_STREAM_BPS = 290_000;
/** Nominal legacy single-song U path throughput. */
export const DEFAULT_LEGACY_BPS = 122_000;

export type TransferMode = "none" | "stream" | "legacy";
export interface MeasuredRates { stream: number; legacy: number }

const KEY = "stemtape.transferRates.v1";

/** Estimate rate for the path the batch will use; legacy and stream measurements never mix. */
export function estimateRate(mode: TransferMode, rates: MeasuredRates): number {
  if (mode === "legacy") return rates.legacy > 0 ? rates.legacy : DEFAULT_LEGACY_BPS;
  return rates.stream > 0 ? rates.stream : DEFAULT_STREAM_BPS;
}

/** Fold one completed upload into the measurement for its own path; mixed paths are ignored. */
export function withOutcome(rates: MeasuredRates, out: Pick<UploadOutcome, "companion" | "stats" | "xstats">): MeasuredRates {
  const path = out.companion.transferPath;
  if (path === "st79") {
    const r = out.xstats?.totalBytesPerSecond || out.companion.wallBytesPerSecond;
    return r > 0 ? { ...rates, stream: r } : rates;
  }
  if (path === "u") {
    const r = out.stats?.bytesPerSecond || out.companion.wallBytesPerSecond;
    return r > 0 ? { ...rates, legacy: r } : rates;
  }
  return rates;
}

export function loadRates(): MeasuredRates {
  try {
    const v = JSON.parse(globalThis.localStorage?.getItem(KEY) ?? "null");
    return { stream: Number(v?.stream) || 0, legacy: Number(v?.legacy) || 0 };
  } catch { return { stream: 0, legacy: 0 }; }
}
export function saveRates(r: MeasuredRates): void {
  try { globalThis.localStorage?.setItem(KEY, JSON.stringify(r)); } catch { /* estimate only */ }
}
