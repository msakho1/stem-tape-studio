import type { ModelFile, ModelStem } from "./models";
import type { Backend } from "./estimate";
import type { SeparationDiagnostics } from "./diagnostics";

export type ToWorker = {
  type: "run" | "probe";
  files: ModelFile[];
  preset: "scnet" | "umxhq";
  backend: Backend;
  threads: number;
  sampleRate: number;
  channels: Float32Array[];
  profiling: boolean;
};

export type FromWorker =
  | { type: "probe-result"; measurement: import("./provider").ProviderMeasurement; threads: number }
  | { type: "diagnostics"; report: SeparationDiagnostics }
  | { type: "download"; loaded: number; total: number }
  | { type: "loading"; backend: Backend }
  | { type: "fallback"; from: Backend; to: Backend; reason: string }
  | { type: "segment"; done: number; total: number }
  | { type: "result"; sampleRate: number; backend: Backend; stems: Record<ModelStem, Float32Array[]> }
  | { type: "error"; code: SeparationErrorCode; message: string };

export type SeparationErrorCode = "download" | "integrity" | "load" | "memory" | "inference";
