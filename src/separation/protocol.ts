import type { ModelStem } from "./models";
import type { Backend } from "./estimate";
import type { SeparationDiagnostics } from "./diagnostics";

export type ToWorker = {
  type: "run";
  url: string;
  sha256: string;
  sizeBytes: number;
  preset: "scnet" | "scnet-large";
  backend: Backend;
  sampleRate: number;
  channels: Float32Array[];
  profiling: boolean;
};

export type FromWorker =
  | { type: "diagnostics"; report: SeparationDiagnostics }
  | { type: "download"; loaded: number; total: number }
  | { type: "loading"; backend: Backend }
  | { type: "fallback"; from: Backend; to: Backend; reason: string }
  | { type: "segment"; done: number; total: number }
  | { type: "result"; sampleRate: number; backend: Backend; stems: Record<ModelStem, Float32Array[]> }
  | { type: "error"; code: SeparationErrorCode; message: string };

export type SeparationErrorCode = "download" | "integrity" | "load" | "memory" | "inference";
