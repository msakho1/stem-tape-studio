# Stem separation speed validation

## Evidence and conditions

- Recording supplied by owner: DRIFT.wav, stereo, 44,100 Hz, 143.637188 seconds. Audio stays in the local benchmark browser and is never copied into the app repository or sent for inference.
- Models compared: audiojs compact SCNet (MIT weights confirmed by author) at segment step 0.5, and Open-Unmix HQ (MIT, Zenodo record 3370489), four float32 graphs exported with the installed neural-separate script.
- Runtime: installed @audio/neural-separate 0.7.1 and ONNX Runtime Web 1.31.1, headless Chromium 158 on the shared Linux sandbox, eight reported logical CPUs. No hardware GPU: Chromium exposes SwiftShader software WebGPU. Hardware-GPU performance remains unvalidated.
- Model exports checked against Open-Unmix 1.3.0 originals on dynamic frame counts 1, 8, 37 and 300. All 16 checks passed; maximum relative output error 2.94e-6, tolerance 1e-4. These checks validate export fidelity, not subjective separation quality.
- The initial full-recording SCNet run hit the 600-second wait cutoff without a completed report. It did not capture intermediate timings, and development reloads were enabled. This is inconclusive, NOT a certified 600-second inference lower bound. Subsequent benchmarks disable development reloads and save partial evidence at cutoff.

## Pending measurements

The matched, reload-safe comparison and final preview workflow checks are not yet recorded. Do not publish until owner listening and hardware validation are complete.

## Design boundaries

Only uploader HTML receives COOP/COEP headers. Uploader entry and exit links request full documents; Stripe/support pages remain unisolated. Browsers/previews that cannot isolate use one WASM thread. Provider trials use this same single model and actual audio excerpts, measure warm pipeline time, cap the GPU trial, retain the winning worker/session for the full recording, and release losing workers. No production model chooser and no backend inference.
