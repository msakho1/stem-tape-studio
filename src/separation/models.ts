/**
 * Approved separation models. The only place a model URL may come from.
 * Files are the audiojs int8 ONNX exports of SCNet / SCNet-large (MIT weights,
 * starrytong/SCNet#35), re-hosted on our CDN and checked by SHA-256 on load.
 */
import scnetAsset from "@/assets/separation/scnet.int8.onnx.asset.json";
export interface ModelFile { stem: string; url: string; sizeBytes: number; sha256: string; }

export interface SeparationModel {
  files: ModelFile[];
  label: string;
  /** @audio/neural-separate preset name */
  preset: "scnet";
  url: string;
  sizeBytes: number;
  sha256: string;
  /**
   * Seconds of processing per second of audio, as reported by the package
   * author (onnxruntime-web 1.30, headless Chromium, M4 Max). Estimates only.
   */
  rtf: { webgpu: number; wasm: number };
  /** Peak browser memory reported by the package author, GB. */
  peakGB: { webgpu: number; wasm: number };
  note: string;
}

export const SEPARATION_MODEL: SeparationModel = {
  files: [{ stem: "all", url: scnetAsset.url, sizeBytes: scnetAsset.size, sha256: "98228931494151762a1c4ab1ec7899a894b1f81fd4a509921a9d2f9bacc50845" }],
  label: "Stem separation", preset: "scnet",
  url: scnetAsset.url, sizeBytes: scnetAsset.size,
  sha256: "98228931494151762a1c4ab1ec7899a894b1f81fd4a509921a9d2f9bacc50845",
  rtf: { webgpu: 0.91, wasm: 1.7 }, peakGB: { webgpu: 2.1, wasm: 3.0 },
  note: "SCNet",
};

/** Model output order → SP-1 slot. "other" is the instrument stem. */
export const STEM_TO_SLOT = {
  vocals: "vocal",
  drums: "drums",
  bass: "bass",
  other: "instrument",
} as const;

export type ModelStem = keyof typeof STEM_TO_SLOT;
export const MODEL_STEMS: ModelStem[] = ["vocals", "drums", "bass", "other"];
export const STEM_DISPLAY: Record<ModelStem, string> = {
  vocals: "Vocals",
  drums: "Drums",
  bass: "Bass",
  other: "Instruments",
};

/** Cache API store the runtime writes fetched models into. */
export const MODEL_CACHE = "audio-neural";
