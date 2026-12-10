/** Local-only performance evidence. No audio, file names, URLs or tensor contents. */
import type { Backend } from './estimate';

export interface SegmentTiming {
  index: number;
  preprocessingMs: number | null; // STFT + padding + packing, not FFT alone
  inferenceMs: number | null; // session.run wall time, includes transfers/lazy compilation
  reconstructionMs: number | null; // iSTFT + overlap-add; final segment also includes finalization
  totalMs: number | null;
  inputBytes: number;
  outputBytes: number;
}
export interface AttemptTiming {
  backend: Backend;
  sessionBackend: string | null;
  initializationMs: number | null;
  pipelineMs: number | null;
  beforeFirstSegmentMs: number | null;
  totalSegments: number;
  segments: SegmentTiming[];
  error: string | null;
}
export interface SeparationDiagnostics {
  schema: 1;
  status: 'running' | 'completed' | 'error' | 'cancelled';
  model: string;
  modelSha256: string;
  sampleRate: number;
  durationS: number;
  requestedBackend: Backend;
  profiling: boolean;
  environment: { userAgent: string; hardwareConcurrency: number; crossOriginIsolated: boolean };
  adapter: { source: string; vendor: string; architecture: string; device: string; description: string; isFallbackAdapter: boolean | null; features: string[] } | null;
  downloadMs: number | null;
  integrityMs: number | null;
  decodeMs: number | null;
  inputCopyMs: number | null;
  outputCopyMs: number | null;
  workerElapsedMs: number;
  attempts: AttemptTiming[];
  gpu: { kernels: number; kernelMs: number; byProgram: Record<string, { calls: number; ms: number }>; shaderModuleCalls: number; shaderModuleHostMs: number; pipelineCalls: number; pipelineHostMs: number; writes: number; writeHostMs: number; maps: number; mapWaitMs: number };
  limitations: string[];
}

export function createDiagnostics(model: string, modelSha256: string, sampleRate: number, frames: number, requestedBackend: Backend, profiling: boolean): SeparationDiagnostics {
  return {
    schema: 1, status: 'running', model, modelSha256, sampleRate, durationS: frames / sampleRate, requestedBackend, profiling,
    environment: { userAgent: '', hardwareConcurrency: 0, crossOriginIsolated: false }, adapter: null,
    downloadMs: null, integrityMs: null, decodeMs: null, inputCopyMs: null, outputCopyMs: null, workerElapsedMs: 0, attempts: [],
    gpu: { kernels: 0, kernelMs: 0, byProgram: {}, shaderModuleCalls: 0, shaderModuleHostMs: 0, pipelineCalls: 0, pipelineHostMs: 0, writes: 0, writeHostMs: 0, maps: 0, mapWaitMs: 0 },
    limitations: [
      'Selected session backend is not per-node provider placement. GPU kernel timestamps prove GPU work, not that every ONNX node runs on GPU.',
      'Preprocessing = STFT + padding + tensor packing. Reconstruction = iSTFT + overlap-add; the final boundary also includes output finalization. These are wall-time buckets, not isolated FFT timings.',
      'session.run includes CPU scheduling, CPU/GPU transfers and lazy shader compilation; it is not GPU-only compute time.',
      'Shader-module and pipeline API host durations do not isolate driver compilation. First vs warm inference exposes combined cold-start cost, not compilation alone.',
      'GPU timestamp profiling and API hooks are opt-in and add overhead. Missing timestamps are unknown, never zero GPU work.',
      'writeBuffer host time is enqueue time, not upload completion. mapAsync wait includes synchronization and profiling readback, not pure audio download time. Internal CPU/GPU boundary copies are not individually exposed by ORT.',
      'Compact SCNet weights are stored mostly int8; package documentation describes float32 compute and weight Cast/scale folding at initialization. Small download size does not imply native int8 GPU arithmetic.',
      'Existing displayed ETA starts at loading and uses a segment-start callback as if it were completion; estimates are unchanged in this diagnostic investigation.',
    ],
  };
}

/** Observe progress STARTS; only the next boundary certifies the prior segment finished. */
export class SegmentRecorder {
  private start = 0;
  private runEnd = 0;
  private current: SegmentTiming | null = null;
  constructor(readonly attempt: AttemptTiming) {}
  begin(index: number, total: number, now: number) {
    this.finish(now);
    this.attempt.totalSegments = total;
    this.start = now;
    this.runEnd = 0;
    this.current = { index, preprocessingMs: null, inferenceMs: null, reconstructionMs: null, totalMs: null, inputBytes: 0, outputBytes: 0 };
    this.attempt.segments.push(this.current);
  }
  inferenceStart(now: number, bytes: number) {
    if (!this.current) return;
    this.current.preprocessingMs ??= now - this.start;
    this.current.inputBytes += bytes;
  }
  inferenceEnd(start: number, now: number, bytes: number) {
    if (!this.current) return;
    this.current.inferenceMs = (this.current.inferenceMs ?? 0) + now - start;
    this.current.outputBytes += bytes;
    this.runEnd = now;
  }
  finish(now: number) {
    if (!this.current || this.current.inferenceMs === null) return;
    this.current.reconstructionMs = now - this.runEnd;
    this.current.totalMs = now - this.start;
    this.current = null;
  }
}

export function timingSummary(report: SeparationDiagnostics) {
  const attempt = report.attempts.at(-1);
  const completed = attempt?.segments.filter(s => s.totalMs !== null) ?? [];
  const runs = attempt?.segments.filter(s => s.inferenceMs !== null) ?? [];
  const warm = runs.slice(1);
  const average = (xs: number[]) => xs.length ? xs.reduce((a, b) => a + b, 0) / xs.length : null;
  const mean = average(completed.map(s => s.totalMs ?? 0));
  return {
    selectedBackend: attempt?.sessionBackend ?? null,
    gpuExecutionEvidence: report.gpu.kernels > 0 ? 'GPU kernel timestamps captured' : report.profiling ? 'No GPU kernel timestamps captured; GPU execution unconfirmed' : 'GPU profiling disabled; GPU execution unconfirmed',
    completedSegments: completed.length,
    firstInferenceMs: runs[0]?.inferenceMs ?? null,
    warmInferenceMs: average(warm.map(s => s.inferenceMs ?? 0)),
    meanSegmentMs: mean,
    measuredRemainingS: mean !== null && attempt ? Math.max(0, attempt.totalSegments - completed.length) * mean / 1000 : null,
    workerResamplingMs: report.sampleRate === 44100 ? 0 : null,
    workerResamplingEvidence: report.sampleRate === 44100 ? 'Worker input is 44100 Hz; package resampling branch is skipped. Decode may include browser resampling.' : 'Not separately instrumented',
  };
}

/** Diagnostic-only API timing, isolated to the job's worker realm. */
export function installGpuHooks(gpu: SeparationDiagnostics['gpu'], scope: Record<string, any>) {
  const wrap = (className: string, method: string, calls: 'shaderModuleCalls' | 'pipelineCalls' | 'writes' | 'maps', duration: 'shaderModuleHostMs' | 'pipelineHostMs' | 'writeHostMs' | 'mapWaitMs', async: boolean) => {
    const proto = scope[className]?.prototype;
    const original = proto?.[method];
    if (!original) return;
    try {
      proto[method] = function (...args: unknown[]) {
        const start = performance.now(); gpu[calls]++;
        if (async) return original.apply(this, args).finally(() => { gpu[duration] += performance.now() - start; });
        try { return original.apply(this, args); } finally { gpu[duration] += performance.now() - start; }
      };
    } catch { /* API hooks may be read-only; timestamps remain independent evidence */ }
  };
  wrap('GPUDevice', 'createShaderModule', 'shaderModuleCalls', 'shaderModuleHostMs', false);
  wrap('GPUDevice', 'createComputePipeline', 'pipelineCalls', 'pipelineHostMs', false);
  wrap('GPUDevice', 'createComputePipelineAsync', 'pipelineCalls', 'pipelineHostMs', true);
  wrap('GPUQueue', 'writeBuffer', 'writes', 'writeHostMs', false);
  wrap('GPUBuffer', 'mapAsync', 'maps', 'mapWaitMs', true);
}
