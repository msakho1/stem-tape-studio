# Client-side stem separation — feasibility and plan

Tags: **[V]** verified (in this repo with file:line, or stated in a cited source; benchmarks are what their authors reported, not reproduced by us) · **[E]** estimate or calculation · **[A]** assumption.

## 1. Verdict
- Four-stem separation fully inside the browser is technically feasible [V: several working open-source browser implementations exist].
- **What blocks release is the model weights' licence, not the technology.** The Demucs code is MIT, but its author says the pretrained weights are outside MIT and for scientific use only [V: facebookresearch/demucs issue #327]. Converting them to ONNX grants no new rights [V].
- The only clearly commercial-safe pretrained four-stem model found is **Open-Unmix UMX-HQ** (weights MIT [V: Zenodo 3370489]), which separates noticeably worse. UMX-L is non-commercial (CC BY-NC-SA) [V].

## 2. Recommended model and engine
| Path | Quality, MUSDB SDR (vocals/drums/bass/other) | Download | Licence |
|---|---|---|---|
| A. HTDemucs (single model), ONNX Runtime Web on WebGPU, STFT/iSTFT done outside the model in WASM/JS | about 9.0 dB average [V, paper] | 92–166 MB fp16 / 172–316 MB fp32 [V, depending on the export] | **Needs written permission from Meta, or weights we train or license ourselves** |
| B. UMX-HQ in custom WASM, ONNX on WebGPU tried later | 6.25 / 6.04 / 5.07 / 4.28 [V] | about 142 MB fp32 [E]; less if quantised [E] | MIT [V] |
| RoFormer / UVR / Spleeter | no comparable four-stem result found | 75–669 MB [V] | Ambiguous for each checkpoint [V]; rejected |

Recommendation: build the engine so the model can be swapped. Ship B if licence clearance for A is not obtained; adopt A (fp16, with an fp32 fallback) once licensing is cleared.

## 3. Findings
**Speed** (author-reported, not reproduced; not directly comparable):
- HTDemucs mixed precision on Intel Iris Xe: 2.4–2.8 s per 7.8 s segment [V].
- Radeon RX 7600: about 8× realtime while keeping the page responsive [V].
- Old CPU-only WASM: about 4–9 min for a 4–7 min song with 8 workers [V].

Projection for a 4-minute song [E]:

| Device | Time |
|---|---|
| Desktop with a dedicated GPU | 0.5–2 min |
| Integrated GPU or Apple M-series | 1.5–4 min |
| CPU fallback | 5–20 min |
| Recent phone | 3–10 min, unreliable |

**Browsers that can use the GPU path** (versions are when WebGPU shipped [V]):
- Chrome/Edge 113+ on desktop.
- Chrome 121+ on Android 12+, on supported GPUs.
- Safari 26 on macOS and iOS.
- Firefox 141 on Windows.

Everyone else falls back to the slower CPU path. Half-precision models need the `shader-f16` GPU feature, checked at run time [V].

**Memory:**
- Audio buffers for a 5-minute song (input plus four stems as floats) take about 529 MB [E, arithmetic], plus model and working memory, estimated at 0.5–1.5 GB [E].
- Mobile tab limits are unknown [V: no reliable figure exists].
- Mitigation: hold one segment at a time and write finished output incrementally to on-device storage (OPFS).

**Sample rate:** models run at 44.1 kHz [V]. The SP-1 pipeline already resamples to 48 kHz stereo (`src/sp1/song.ts:175-206`) [V], so the separated stems need no special handling.

**Chunking:**
- Demucs's own method: fixed 7.8 s segments, 25% overlap, triangular weights, normalised overlap-add [V: demucs/apply.py].
- Done exactly that way, there are no audible seams [A, to be confirmed by the test set]. Overlap costs about 1.33× the compute [E].
- Long songs: no limit in principle, since memory is bounded per segment [E].

**Keeping the page responsive:**
- All work runs in a dedicated Web Worker: decoding, STFT, inference and overlap-add.
- Results come back as transferred buffers. Progress is reported per segment, and the job can be cancelled.
- The repo already uses module workers this way (`src/audio/export/exportTake.ts:42`) [V].

**Multi-threaded CPU path:**
- It needs a stricter security setting on the pages that host it (the headers COOP `same-origin` + COEP `require-corp`). It is not present today [V: rg finds none].
- It is scoped only to the separator route, because site-wide it could break Stripe and other embeds [A].
- Without it: single-threaded SIMD, which is slower but works [V].

**Model hosting and cost:**
- Host on our existing Cloudflare R2 asset CDN, which charges no download traffic fees [V].
- 100k first downloads of a 180 MB model ≈ 18 TB of transfer: $0 in transfer fees and about $0.04 in read operations [E, from the published prices].
- Files have hash-addressed, immutable URLs and are checked by SHA-256 after download.
- Cached in the browser's on-device storage (Cache API or OPFS), after checking free space with `navigator.storage.estimate()` and requesting persistent storage with `persist()`. A "Delete downloaded model" control is included.

**Privacy:**
- The model file is the only network download. No audio is ever sent.
- The existing privacy promises and test still hold: `src/audio/__tests__/privacy.test.ts:81-88`, `src/sp1/prepare.ts:11` [V]. The test will be extended to cover the separator.

## 4. Codebase seams (verified)
- SP-1 preparation already accepts four named `AudioBuffer`s: `prepareCanonicalSong(inputs)` with slots `vocal|drums|bass|instrument` (`src/sp1/song.ts:212-215`, `src/routes/device.tsx:604-612`). Separated stems go straight in, so nothing needs re-importing.
- The browser instrument takes decoded audio directly through `engine.adoptBuffer(id, buffer, meta)` (`src/audio/engine.ts:752-766`). It has a confirmed role-mapping flow (`ProjectDrawer.tsx:119-137`) and a vocals→0 … instruments→3 track mapping (`ingest.ts:7-12`).
- Caveat [V]: `/` redirects to `/firmware` (`src/routes/index.tsx:31`), so the instrument's import panel is not currently reachable by visitors.
- Only the SP-1 uploader needs the drawer placed before its four-stem drop zone (`device.tsx:1341-1354`). The existing "HowToGetStems" guide points visitors to an external tool (`HowToGetStems.tsx:44`).
- No ML runtime, WASM or SharedArrayBuffer is in the repo today [V].

## 5. Architecture
```text
[Import song] -> decode (AudioContext)
   -> SeparationWorker
        model loader (cache, then R2; SHA-256 check)
        STFT -> ORT WebGPU | WASM -> iSTFT + waveform branch
        7.8 s segments, 25% overlap-add -> OPFS scratch
   -> 4 stereo AudioBuffers (vocal, drums, bass, instrument)
        |-> Preview / download WAV / ZIP of all four
        |-> prepareCanonicalSong()   (SP-1 pipeline, unchanged)
        |-> engine.adoptBuffer()     (instrument, unchanged)
```
New code goes in `src/separation/`, all of it new; no existing pipeline function changes:
- `worker.ts`, `dsp.ts` (STFT/iSTFT), `overlapAdd.ts`, `modelCache.ts`, `models.ts` (an approved-model manifest following the same rule as `release.ts`), `SeparationDrawer.tsx`.

## 6. Implementation plan (after approval)
1. **Licence gate (owner):** ask Meta for written permission to use the HTDemucs weights commercially, or accept UMX-HQ for launch. Record the decision in AGENTS.md and the attributions in the existing third-party notice.
2. **Prototype in isolation:** a separate test route (not linked or listed in the sitemap) running the worker, DSP and model. Unit tests for STFT round-trip, overlap-add continuity and tensor shapes. Measure on 3 desktop and 2 phone devices.
3. **Quality check:** compare SDR on a small reference set against the PyTorch output (parity within 0.2 dB [A]). Listen at segment boundaries.
4. **STEM SEPARATION drawer:** in the uploader, above the four-stem drop zone, in the existing visual style. It covers import, progress and cancel, preview of each stem, WAV/ZIP download, and "Send to SP-1 preparation".
5. **Instrument hand-off:** wire `adoptBuffer` through the same drawer once the instrument route is publicly reachable again.
6. **Device gating:** check WebGPU and storage, then show an honest time estimate or the CPU-fallback warning. Block songs that exceed the device's memory estimate.
7. **Privacy and regression:** extend the privacy test. Re-run the existing preparation, library and engine test suites unchanged.

## 7. Limitations
- Separation quality is below the best server-based tools, and B is clearly below A.
- Phones are slow and may close the tab under memory pressure.
- The first use costs a 90–170 MB download.
- The CPU fallback can take 10+ minutes for a song.
