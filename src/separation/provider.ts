import type { Backend } from "./estimate";

export interface ProviderMeasurement {
  backend: Backend;
  threads?: number;
  sampleSeconds: number;
  warmMs: number;
  coldMs: number;
}

/** Only actual, successful, warm pipeline measurements compete. */
export function fastestProvider(measurements: ProviderMeasurement[]): ProviderMeasurement | null {
  const valid = measurements.filter(m => Number.isFinite(m.warmMs) && m.warmMs > 0 && Number.isFinite(m.sampleSeconds) && m.sampleSeconds > 0);
  return valid.reduce<ProviderMeasurement | null>((best, m) => !best || m.warmMs / m.sampleSeconds < best.warmMs / best.sampleSeconds ? m : best, null);
}

export function wasmThreads(isolated: boolean, concurrency: number): number {
  return isolated ? Math.max(1, Math.min(4, Math.floor(concurrency || 1))) : 1;
}

export function hardwareAdapter(info: { isFallbackAdapter?: boolean; architecture?: string } | undefined): boolean {
  return !!info && !info.isFallbackAdapter && !/swiftshader/i.test(info.architecture ?? "");
}