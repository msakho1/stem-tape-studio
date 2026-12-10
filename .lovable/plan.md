# STEM SEPARATION drawer: SCNet / SCNet-large, fully on-device

Tags: **[V]** verified this turn (package source, model card, repo) · **[E]** estimate · **[A]** assumption to confirm during the build.

## 1. Verified inputs
- **Package:** `@audio/neural-separate@0.7.1` (MIT). Its dependencies are `@audio/neural-runtime@^0.2`, `fourier-transform` and `@audio/resample-sinc`. ONNX Runtime Web is an optional peer, so `onnxruntime-web` is added separately [V: `npm view`, package.json].
- **Weights licence:** the SCNet author confirms in starrytong/SCNet#35 that the released SCNet and SCNet-large weights are MIT, ONNX exports included [V: quoted in the audiojs/scnet-large model card]. That clears the licence gate from the feasibility plan.
- **One caveat to disclose:** the model card says the training data, MUSDB18-HQ, is "licensed for educational use; whether that reaches the weights no project has settled" [V].

Model files [V: model cards and separate.js:395-396]:

| Mode | Model | File | Size | SHA-256 | Package-reported SDR (vocals · drums · bass · other) |
|---|---|---|---|---|---|
| FAST | `scnet` | `scnet.int8.onnx` | 12.9 MB | `9822893149…c50845` | 9.88 · 9.44 · 8.35 · 6.14 |
| HIGH QUALITY | `scnet-large` | `scnet-large.int8.onnx` | 45.1 MB | `b2dc586a1e…cd72` | 10.96 · 10.26 · 8.20 · 6.92 |

**API** [V: index.d.ts]: `separate([L, R], { sampleRate, model, device, weights, wasmPaths, progress({chunk, totalChunks}) })` returns `{ stems: { vocals, drums, bass, other } }`.
- Inference runs at 44.1 kHz and the stems come back at the input's sample rate.
- **There is no cancel option, so cancelling stops the worker** (`worker.terminate()`).

**Speed and memory** (package README, headless Chromium on an M4 Max, upper bounds) [V]:
- Time per second of audio: `scnet` 1.7 on WASM / 0.91 on WebGPU; `scnet-large` 7.8 on WASM / 5.0 on WebGPU.
- Peak browser memory: `scnet` 3.0 GB on WASM / 2.1 GB on WebGPU; `scnet-large` 4.6 / 2.4 GB.

Estimated time for a 4-minute song [E, scaled from those figures]:

| Mode | WebGPU | WASM |
|---|---|---|
| FAST | about 4 min | about 7 min |
| HIGH QUALITY | about 20 min | about 31 min |

**HIGH QUALITY is slow; the interface will say so.**

## 2. Scope (new files only)
```text
src/separation/
  models.ts         approved-model manifest: id, label, file, size, SHA-256, R2 URL, licence
  capabilities.ts   WebGPU / shader / storage / deviceMemory detection, device gating
  separation.worker.ts   decode result in -> separate() -> transferable Float32Arrays out
  client.ts         worker lifecycle, progress/ETA, cancel = terminate + respawn, cleanup
  wav.ts            32-bit float or 24-bit WAV encoder (reuse src/workers/wavWorker if it fits)
  zip.ts            four-WAV ZIP (store-only, no compression; same approach as the firmware ZIP)
  SeparationDrawer.tsx   UI
  __tests__/        unit tests (below)
src/routes/device.tsx    one insertion: <SeparationDrawer onPrepare={...}/> directly above the
                         four-stem drop zone (device.tsx:1341-1354), handing off into the existing
                         decoded/files state of the manual flow
public/ or R2            onnxruntime-web .wasm files, served from our origin through `wasmPaths`
```
Untouched: firmware, USB/`L`/stream protocol, song library, `prepareCanonicalSong`, AudioEngine, manual import.

## 3. Model hosting and cache
- Download both `.onnx` files from the pinned Hugging Face revisions and check the SHA-256 against the package presets.
- Upload them with `lovable-assets` to our R2 CDN and pass `weights` and the model URL from the manifest. The SHA-256 is checked again after every download.
- Caching: the runtime's Cache API store `audio-neural` [V], plus `navigator.storage.persist()` and a pre-check with `estimate()`.
- A "Remove downloaded models" control clears the cache.
- **First-use download progress** comes from the runtime's `progress({loaded,total})` callback. If `separate()` does not expose it, the model is pre-fetched with the runtime's `fetchModel(url, {progress})` into the same cache first [A].

## 4. Drawer UX
Layout follows the existing disclosure pattern, typography, red/black palette and `st-section` editorial style.

1. **Import:** drag-and-drop or choose a file. Decoding uses the same AudioContext approach as the manual flow.
2. **Mode:** FAST or HIGH QUALITY, with model size, an estimated time for this device and song length, and a note for each.
3. **Model download bar** on first use, then "Separating — segment k of n", with time remaining from a rolling per-segment average.
4. **Cancel** works at any stage. It stops the worker, frees the buffers, resets to "ready" and keeps the imported file.
5. **Results:** four rows (vocals, drums, bass, instruments), each with a canvas waveform, play/pause and WAV download, plus "Download all (ZIP)".
6. **PREPARE FOR SP-1:**
   - Builds four `AudioBuffer`s and maps the stems: vocals→`vocal`, drums→`drums`, bass→`bass`, other→`instrument`.
   - Fills the same state the manual drop zone fills, with files named `<song> — vocals.wav` etc.
   - So timing analysis, preparation and upload run exactly as they do today.
7. Privacy line, verbatim: "All audio is processed locally on your device. Your files never leave your browser. Free and unlimited."
8. Attribution: "Stem separation by SCNet (Tong et al., ICASSP 2024), MIT © 2024 starrytong; ONNX export by audiojs (MIT); ONNX Runtime (MIT, Microsoft)". The full licence text is appended to the site's third-party notices.

## 5. Reliability and safeguards
- **No limits** on number, length or frequency of separations, and no accounts.
- **Device safeguards** [E thresholds, tuned in the browser check]:
  - No WebGPU: CPU mode, with a warning that it is slower.
  - HIGH QUALITY is disabled when `navigator.deviceMemory` is under 8 or on iOS Safari, explaining why (peak memory 2.4–4.6 GB [V]).
  - Songs whose estimated peak memory exceeds the device's estimate get a warning, not a block.
- **Errors** caught and turned into actionable messages:
  - model fetch failure or hash mismatch: retry;
  - storage quota: free space or continue without caching;
  - GPU device lost: retry on CPU;
  - worker crash or out of memory: suggest FAST or a shorter file;
  - decode failure: unsupported format.
- **Cleanup:** object URLs are revoked, audio playback nodes stopped, buffers dropped when a new file arrives or the drawer unmounts, and one job at a time.
- **Multi-threading:** none in this version. That needs the stricter security headers (COOP/COEP) on the page, which could break Stripe and other embeds [A]. So the CPU mode runs single-threaded SIMD, which works without them [V: ORT docs].

## 6. Validation (before calling it done)
**Unit tests (vitest):**
- WAV header and sample round-trip.
- ZIP entries equal the four WAVs byte for byte.
- Stem-name mapping to SP-1 slots.
- ETA arithmetic.
- Capability gating.
- The client terminates and respawns the worker on cancel.

**Privacy test:** extend `src/audio/__tests__/privacy.test.ts` with an assertion that the separation module's only fetches are model URLs from the manifest.

**Browser (Playwright, headless Chromium, 1280×1800), with a generated 20 s test mix whose four known sources are summed:**
- Run FAST on WASM: four stems come back.
- Each stem length equals the input length to the sample.
- Stems are time-aligned: cross-correlation peak at lag 0.
- The sum of the stems ≈ the mix within a set tolerance.
- SDR is above 0 dB against the known sources [E threshold].
- Playback starts.
- WAV and ZIP downloads have the expected entries and sizes.
- Cancel mid-run returns the drawer to a usable state, and a second run succeeds.
- PREPARE FOR SP-1 fills all four slots and the existing "prepare" stage starts.
- **Network log:** requests during separation include only model and runtime-wasm URLs, and no request body carries audio (`request.post_data` is empty on all of them).

HIGH QUALITY and WebGPU need a real GPU, so they will be smoke-tested only if headless WebGPU is available. Otherwise they stay open for your hands-on test.

## 7. Delivery
- Preview only.
- **No production publish until you confirm hands-on testing.**
- The closing report covers the test outputs, network-log evidence and outstanding limitations.
- AGENTS.md gets a rule: separation lives in `src/separation/` and only hands off through the manual-import state; models come only from `models.ts`.

## 8. Known limitations
- HIGH QUALITY takes about 20 min for a 4-minute song even on fast hardware [E].
- Phones may run out of memory.
- The first use downloads 13 MB (FAST) or 45 MB (HIGH QUALITY).
- The training-data licence caveat above stays.
- Separation quality was measured by the package author on MUSDB previews, not by us.
