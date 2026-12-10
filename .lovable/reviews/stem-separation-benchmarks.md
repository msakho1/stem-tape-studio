# Open-Unmix HQ preview validation

## Approved scope

The owner selected Open-Unmix HQ as the sole model and waived further SCNet comparisons on December 10, 2026. SCNet and SCNet-large app-owned asset pointers and attribution are removed. The common neural-separate, neural-runtime, ONNX Runtime and fflate dependencies are still required by Open-Unmix and exports. The upstream third-party notice remains unchanged.

Nothing is published. MacBook speed and listening-quality validation, followed by explicit publishing approval, remain with the owner.

## Model evidence

Four MIT Open-Unmix HQ float32 graphs, 35,626,000 bytes each (142,504,000 total), from the package's export script. Prior export checks against Open-Unmix 1.3.0 originals passed all 16 dynamic-frame tests (maximum relative error 2.94e-6; tolerance 1e-4). Each graph is hash-verified before initialization. Export fidelity and finite outputs do not prove subjective separation quality.

## Earlier public-file running-app check (before externalization)

The actual uploader interface processed the owner's DRIFT.wav: stereo, 44,100 Hz, 6,334,400 frames, 143.637188 seconds. Headless Chromium 158 on the shared Linux sandbox, eight reported logical CPUs; no hardware WebGPU available. This is a cached-model run, not a first-download or MacBook benchmark.

```text
Decode: 4.984 s
SEPARATE STEMS → four results, including provider trials/initialization/output copies: 21.969 s
Combined decode + separation: 26.954 s
Selected full pipeline: WASM, four threads; 16.650 s; six segments
Provider trial, 3 s audio, warm pipeline: one thread 607.580 ms; four threads 393.245 ms
Full job initialization: 385.970 ms; cached-model retrieval: 196.470 ms
Worker crossOriginIsolated: true
Audio request bodies: []
Page errors: []
Failed requests: []
Tests: 11 files passed, 72 tests passed
Preview build: build OK
```

The latest externalized-runtime timing and workflow evidence is in `open-unmix-preview-validation.json` beside this report; it reflects the final run below, not the earlier public-file run. Earlier direct-worker baseline completed in 33.016 seconds including decode and model loading, but bypassed the interface and provider calibration; it is not interchangeable with the final uploader measurement. An intermediate uploader run took 55.089 seconds with blocked threaded-runtime requests; that startup failure was fixed, not hidden by changing ETA.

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

## Public WASM delivery correction

A deployment compatibility check rejected importing `.wasm` from application source, despite the working preview. The source import is removed. The matching ONNX Runtime 1.31.1 binary is served as `public/wasm/ort-wasm-simd-threaded-1.31.1.wasm`, requested only by the separation worker after the user starts separation. The public, installed and HTTP-served binaries all have SHA-256 `4b884c203b0fa48d057be3332c65513ff85aa3c5bddd6946acc0fab7ecda001d`, size 14,848,852 bytes. The HTTP response is 200 with `application/wasm`. A regression test checks byte identity and absence of the source import.

Public-URL end-to-end recheck passed: DRIFT.wav decode 4.984 s; separation including provider calibration 21.969 s; all WAV/ZIP, cancellation, waveform/playback, SP-1 handoff and isolation checks passed; audio uploads, failed requests and page errors all zero. Final regression run: 72 tests passed. Nothing published.

### Repository size limit resolution

The intact runtime is 14.85 MB, above the repository's 10 MB per-file limit. The binary was therefore externalized using Lovable Assets rather than split or re-encoded. Its versioned pointer is `public/wasm/ort-runtime-1.31.1.asset.json`; `threadedRuntime.ts` uses the same-origin asset URL recorded in this pointer, without importing a binary or public JSON module; a regression test checks the URL against the pointer. The served CDN binary is byte-identical to the installed runtime (the SHA-256 above), with HTTP 200 and `application/wasm`. The raw public binary is no longer in the repository. This supersedes the direct-static-file delivery described above.

The first externalized-runtime workflow recheck failed because OJ serves public JSON as JSON, not as an importable JavaScript module. The worker now uses the verified URL directly; the manifest test prevents URL drift. The failed run is not counted as a successful validation.

## Final externalized-runtime workflow validation

The corrected implementation completed the real uploader workflow using the immutable asset URL, with no binary or public-JSON module import. DRIFT.wav decode: 5.006 seconds; separation including provider calibration: 46.134 seconds; combined: 51.139 seconds. On this shared-sandbox run the measured three-second warm trial was 589.080 ms for one WASM thread and 1059.220 ms for four; the runner correctly selected one thread rather than assuming more threads were faster. Four-thread calibration also completed successfully, proving it is available. The selected full pipeline took 32.400 seconds over six segments; initialization was 1273.985 ms. Shared-machine timing varies; this is not a MacBook guarantee.

All four waveform/playback previews, cancellation then retry, four individual 24-bit stereo WAVs, byte-identical four-entry ZIP, automatic SP-1 preparation without hardware, and firmware/uploader/support isolation boundaries passed again. Audio uploads, failed requests and page errors were zero. Final tests: 11 files, 72 passed; preview build OK. No source WASM imports remain and nothing was published. Owner MacBook speed/listening and publishing approval remain pending.
