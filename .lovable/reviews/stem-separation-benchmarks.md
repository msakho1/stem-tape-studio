# Open-Unmix HQ preview validation

## Approved scope

The owner selected Open-Unmix HQ as the sole model and waived further SCNet comparisons on December 10, 2026. SCNet and SCNet-large app-owned asset pointers and attribution are removed. The common neural-separate, neural-runtime, ONNX Runtime and fflate dependencies are still required by Open-Unmix and exports. The upstream third-party notice remains unchanged.

Nothing is published. MacBook speed and listening-quality validation, followed by explicit publishing approval, remain with the owner.

## Model evidence

Four MIT Open-Unmix HQ float32 graphs, 35,626,000 bytes each (142,504,000 total), from the package's export script. Prior export checks against Open-Unmix 1.3.0 originals passed all 16 dynamic-frame tests (maximum relative error 2.94e-6; tolerance 1e-4). Each graph is hash-verified before initialization. Export fidelity and finite outputs do not prove subjective separation quality.

## Final running-app check

The actual uploader interface processed the owner's DRIFT.wav: stereo, 44,100 Hz, 6,334,400 frames, 143.637188 seconds. Headless Chromium 158 on the shared Linux sandbox, eight reported logical CPUs; no hardware WebGPU available. This is a cached-model run, not a first-download or MacBook benchmark.

```text
Decode: 4.988 s
SEPARATE STEMS → four results, including provider trials/initialization/output copies: 23.980 s
Combined decode + separation: 28.968 s
Selected full pipeline: WASM, four threads; 18.023 s; six segments
Provider trial, 3 s audio, warm pipeline: one thread 596.935 ms; four threads 406.420 ms
Full job initialization: 390.065 ms; cached-model retrieval: 146.950 ms
Worker crossOriginIsolated: true
Audio request bodies: []
Page errors: []
Failed requests: []
Tests: 11 files passed, 71 tests passed
Preview build: build OK
```

Raw timing and workflow evidence is in `open-unmix-preview-validation.json` beside this report. Earlier direct-worker baseline completed in 33.016 seconds including decode and model loading, but bypassed the interface and provider calibration; it is not interchangeable with the final uploader measurement. An intermediate uploader run took 55.089 seconds with blocked threaded-runtime requests; that startup failure was fixed, not hidden by changing ETA.

## Workflow checks passed

- Cancellation returned to ready and a subsequent full job completed without connecting an SP-1.
- Four nonempty waveform canvases; desktop and 420-pixel phone screenshots inspected.
- Vocals playback toggled play/pause without a page error. No subjective listening judgment is claimed.
- All four individual WAV downloads: 24-bit PCM, stereo, 44,100 Hz, 6,334,400 frames, 38,006,444 bytes each.
- ZIP: 152,026,266 bytes, four entries, CRC valid; every archived WAV byte-identical to its individual download.
- Direct handoff populated all four SP-1 slots; automatic preparation completed with `Audio processed` and every slot `ready`, without hardware connected.
- Firmware → isolated uploader → nonisolated Stripe support navigation passed. No payments were initiated.

## Startup corrections

The main module worker originally lacked the COEP response header required by the isolated uploader. A local module-Blob bootstrap inherits the document's isolation and releases its URL on termination. Emscripten pthreads similarly needed the installed, unbundled glue module: its Blob URL and matching WASM URL now let actual four-thread calibration succeed. Neither change applies isolation to Stripe or unrelated documents. The winning worker's initialized sessions are reused for the full song; losing workers are terminated.

## Remaining owner validation

Listen to the four stems and test speed on the MacBook in preview. Hardware WebGPU provider performance, Safari downloads, and cold first-use download time remain unvalidated here. The three-minute/under-60-second objective is a target, not a universal guarantee.
