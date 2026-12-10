import { describe, expect, it } from 'vitest';
import { createDiagnostics, SegmentRecorder, timingSummary, type AttemptTiming } from '../diagnostics';

const attempt = (): AttemptTiming => ({ backend: 'webgpu', sessionBackend: 'webgpu', initializationMs: 60000, pipelineMs: null, beforeFirstSegmentMs: null, totalSegments: 0, segments: [], error: null });

describe('separation performance evidence', () => {
  it('accumulates all four graph runs within a segment without counting them as preprocessing', () => {
    const a = attempt(), recorder = new SegmentRecorder(a);
    recorder.begin(1, 1, 0);
    for (let i = 0; i < 4; i++) {
      recorder.inferenceStart(10 + i * 100, 100);
      recorder.inferenceEnd(10 + i * 100, 110 + i * 100, 200);
    }
    recorder.finish(450);
    expect(a.segments[0]).toMatchObject({ preprocessingMs: 10, inferenceMs: 400, reconstructionMs: 40, totalMs: 450, inputBytes: 400, outputBytes: 800 });
  });
  it('does not count a started or merely inferred segment as completed', () => {
    const a = attempt(), recorder = new SegmentRecorder(a);
    recorder.begin(1, 3, 60000);
    expect(a.segments[0]?.totalMs).toBeNull();
    recorder.inferenceStart(60020, 100);
    recorder.inferenceEnd(60020, 61020, 400);
    expect(a.segments[0]?.totalMs).toBeNull();
    recorder.begin(2, 3, 61100);
    expect(a.segments[0]).toMatchObject({ preprocessingMs: 20, inferenceMs: 1000, reconstructionMs: 80, totalMs: 1100, inputBytes: 100, outputBytes: 400 });
  });
  it('excludes model initialization from measured remaining time', () => {
    const r = createDiagnostics('umxhq', 'hash', 44100, 44100, 'webgpu', false);
    const a = attempt(); r.attempts.push(a);
    const recorder = new SegmentRecorder(a);
    recorder.begin(1, 3, 60000);
    recorder.inferenceStart(60020, 100);
    recorder.inferenceEnd(60020, 61020, 400);
    recorder.begin(2, 3, 61100);
    expect(timingSummary(r).measuredRemainingS).toBe(2.2);
    expect(timingSummary(r).completedSegments).toBe(1);
  });
  it('separates first-run and warm inference and finalizes the last segment', () => {
    const r = createDiagnostics('umxhq', 'hash', 44100, 44100, 'webgpu', false);
    const a = attempt(); r.attempts.push(a);
    const recorder = new SegmentRecorder(a);
    recorder.begin(1, 2, 0); recorder.inferenceStart(10, 1); recorder.inferenceEnd(10, 2010, 4);
    recorder.begin(2, 2, 2020); recorder.inferenceStart(2030, 1); recorder.inferenceEnd(2030, 2530, 4); recorder.finish(2540);
    expect(timingSummary(r)).toMatchObject({ firstInferenceMs: 2000, warmInferenceMs: 500, completedSegments: 2, measuredRemainingS: 0 });
  });
  it('does not equate a WebGPU session label with verified GPU execution', () => {
    const r = createDiagnostics('umxhq', 'hash', 44100, 44100, 'webgpu', true);
    r.attempts.push(attempt());
    expect(timingSummary(r).gpuExecutionEvidence).toContain('unconfirmed');
    r.gpu.kernels = 1;
    expect(timingSummary(r).gpuExecutionEvidence).toBe('GPU kernel timestamps captured');
  });
  it('reports skipped worker resampling only at the model rate', () => {
    expect(timingSummary(createDiagnostics('umxhq', 'hash', 44100, 44100, 'wasm', false)).workerResamplingMs).toBe(0);
    expect(timingSummary(createDiagnostics('umxhq', 'hash', 48000, 48000, 'wasm', false)).workerResamplingMs).toBeNull();
  });
  it('preserves failed GPU attempts when a WASM attempt starts', () => {
    const r = createDiagnostics('umxhq', 'hash', 44100, 44100, 'webgpu', true);
    r.attempts.push({ ...attempt(), error: 'GPU failed' }, { ...attempt(), backend: 'wasm', sessionBackend: 'wasm' });
    expect(r.attempts[0]?.error).toBe('GPU failed');
    expect(timingSummary(r).selectedBackend).toBe('wasm');
    expect(timingSummary(r).firstInferenceMs).toBeNull();
  });
});
