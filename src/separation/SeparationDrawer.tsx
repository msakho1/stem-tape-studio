/**
 * STEM SEPARATION drawer for the SP-1 uploader. Splits one full song into
 * vocals / drums / bass / instruments on this device and hands the decoded
 * buffers straight to the four-stem import, without download or re-import.
 */
import { useCallback, useEffect, useRef, useState } from "react";
import { ChevronDown, Download, Pause, Play, X } from "lucide-react";
import { zipSync } from "fflate";
import { DEFAULT_MODE, MODEL_STEMS, SEPARATION_MODELS, STEM_DISPLAY, STEM_TO_SLOT, type ModelStem, type SeparationMode } from "./models";
import { estimateSeconds, fmtMinutes, fmtRange, remainingSeconds, safeguard, type DeviceInfo } from "./estimate";
import { clearModels, decodeSong, detectDevice, explain, isModelCached, runSeparation, type Job, type Progress, type StemBuffers } from "./client";
import { encodeWav24, peaks } from "./wav";
import { timingSummary, type SeparationDiagnostics } from "./diagnostics";
import scnetLicense from "./licenses/SCNet-LICENSE.txt?raw";
import neuralNotice from "./licenses/neural-separate-NOTICE.txt?raw";
import ortLicense from "./licenses/onnxruntime-LICENSE.txt?raw";
import fflateLicense from "./licenses/fflate-LICENSE.txt?raw";

export type SlotBuffers = Record<(typeof STEM_TO_SLOT)[ModelStem], AudioBuffer>;

type Phase =
  | { k: "empty" }
  | { k: "decoding" }
  | { k: "ready" }
  | { k: "running"; p: Progress | null }
  | { k: "done"; backend: string; fellBack: boolean }
  | { k: "error"; msg: string };

const fmtMB = (b: number) => `${(b / 1e6).toFixed(1)} MB`;
const fmtDur = (s: number) => `${Math.floor(s / 60)}:${String(Math.floor(s % 60)).padStart(2, "0")}`;
const baseName = (n: string) => n.replace(/\.[^.]+$/, "");

function stemChannels(b: AudioBuffer): Float32Array[] {
  return Array.from({ length: b.numberOfChannels }, (_, i) => b.getChannelData(i));
}

function saveBlob(bytes: Uint8Array, name: string, type: string) {
  const url = URL.createObjectURL(new Blob([bytes as BlobPart], { type }));
  const a = document.createElement("a");
  a.href = url; a.download = name; document.body.appendChild(a); a.click(); a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 10_000);
}

function Waveform({ buf }: { buf: AudioBuffer }) {
  const ref = useRef<HTMLCanvasElement>(null);
  useEffect(() => {
    const c = ref.current;
    if (!c) return;
    const dpr = window.devicePixelRatio || 1;
    const w = c.clientWidth || 300, h = c.clientHeight || 36;
    c.width = Math.round(w * dpr); c.height = Math.round(h * dpr);
    const g = c.getContext("2d");
    if (!g) return;
    g.scale(dpr, dpr);
    const n = Math.max(40, Math.floor(w / 2));
    const pk = peaks(stemChannels(buf), n);
    g.fillStyle = getComputedStyle(c).color;
    for (let i = 0; i < n; i++) {
      const lo = pk[i * 2] ?? 0, hi = pk[i * 2 + 1] ?? 0;
      const y0 = h / 2 - hi * (h / 2), y1 = h / 2 - lo * (h / 2);
      g.fillRect(i * (w / n), y0, Math.max(1, w / n - 0.6), Math.max(1, y1 - y0));
    }
  }, [buf]);
  return <canvas ref={ref} className="h-9 w-full text-[var(--ink)]" aria-hidden />;
}

export function SeparationDrawer({ onPrepare, disabled }: { onPrepare: (stems: SlotBuffers, title: string) => void; disabled?: boolean }) {
  const [open, setOpen] = useState(false);
  const [mode, setMode] = useState<SeparationMode>(DEFAULT_MODE);
  const [device, setDevice] = useState<DeviceInfo | null>(null);
  const [cached, setCached] = useState<Record<SeparationMode, boolean>>({ fast: false, hq: false });
  const [file, setFile] = useState<File | null>(null);
  const [song, setSong] = useState<AudioBuffer | null>(null);
  const [phase, setPhase] = useState<Phase>({ k: "empty" });
  const [stems, setStems] = useState<StemBuffers | null>(null);
  const [playing, setPlaying] = useState<ModelStem | null>(null);
  const [sent, setSent] = useState(false);
  const [diagnostic, setDiagnostic] = useState<SeparationDiagnostics | null>(null);
  const [profiling, setProfiling] = useState(false);
  const decodeMs = useRef<number | null>(null);
  const [showLicences, setShowLicences] = useState(false);
  const jobRef = useRef<Job | null>(null);
  const acRef = useRef<AudioContext | null>(null);
  const srcRef = useRef<AudioBufferSourceNode | null>(null);
  const inputRef = useRef<HTMLInputElement>(null);

  const refreshCache = useCallback(async () => {
    setCached({ fast: await isModelCached(SEPARATION_MODELS.fast), hq: await isModelCached(SEPARATION_MODELS.hq) });
  }, []);

  useEffect(() => {
    if (!open || device) return;
    void detectDevice().then(setDevice);
    void refreshCache();
  }, [open, device, refreshCache]);

  const stopPlayback = useCallback(() => {
    try { srcRef.current?.stop(); } catch { /* already stopped */ }
    srcRef.current = null;
    setPlaying(null);
  }, []);

  // release everything on unmount
  useEffect(() => () => {
    jobRef.current?.cancel();
    try { srcRef.current?.stop(); } catch { /* noop */ }
    void acRef.current?.close();
  }, []);

  const accept = useCallback(async (f: File | undefined) => {
    if (!f) return;
    jobRef.current?.cancel();
    stopPlayback();
    setStems(null); setSong(null); setSent(false); setDiagnostic(null); decodeMs.current = null;
    setFile(f);
    setPhase({ k: "decoding" });
    try {
      const decodeStart = performance.now();
      const b = await decodeSong(f);
      decodeMs.current = performance.now() - decodeStart;
      setSong(b);
      setPhase({ k: "ready" });
    } catch {
      setFile(null);
      setPhase({ k: "error", msg: `This file could not be read as audio. Try WAV, MP3, FLAC or AIFF.` });
    }
  }, [stopPlayback]);

  const model = SEPARATION_MODELS[mode];
  const backend = device?.webgpu ? "webgpu" : "wasm";
  const guard = device ? safeguard(model, device, song?.duration ?? null) : { allowed: true, warning: null };
  const est = song && device ? estimateSeconds(model, backend, song.duration, device.mobile) : null;

  const start = useCallback(() => {
    if (!song || !device) return;
    stopPlayback();
    setStems(null); setSent(false); setDiagnostic(null);
    setPhase({ k: "running", p: null });
    if (typeof navigator !== "undefined" && navigator.storage?.persist) void navigator.storage.persist().catch(() => {});
    const job = runSeparation(song, model, device.webgpu ? "webgpu" : "wasm", (p) => setPhase({ k: "running", p }), { profiling, decodeMs: decodeMs.current, onReport: setDiagnostic });
    jobRef.current = job;
    job.promise.then(
      (r) => {
        if (jobRef.current !== job) return;
        jobRef.current = null;
        setStems(r.stems);
        setPhase({ k: "done", backend: r.backend, fellBack: r.fellBack });
        void refreshCache();
      },
      (e) => {
        if (jobRef.current !== job) return;
        jobRef.current = null;
        setPhase({ k: "error", msg: explain(e) });
        void refreshCache();
      },
    );
  }, [song, device, model, stopPlayback, refreshCache, profiling]);

  const cancel = useCallback(() => {
    const j = jobRef.current;
    jobRef.current = null;
    j?.cancel();
    setDiagnostic(d => d ? { ...d, status: "cancelled" } : null);
    setPhase(song ? { k: "ready" } : { k: "empty" });
  }, [song]);

  const play = useCallback((k: ModelStem) => {
    if (!stems) return;
    if (playing === k) { stopPlayback(); return; }
    stopPlayback();
    const ac = acRef.current ?? (acRef.current = new AudioContext());
    void ac.resume();
    const src = ac.createBufferSource();
    src.buffer = stems[k];
    src.connect(ac.destination);
    src.onended = () => { if (srcRef.current === src) { srcRef.current = null; setPlaying(null); } };
    src.start();
    srcRef.current = src;
    setPlaying(k);
  }, [stems, playing, stopPlayback]);

  const title = file ? baseName(file.name) : "song";
  const downloadOne = (k: ModelStem) => {
    if (!stems) return;
    const b = stems[k];
    saveBlob(encodeWav24(stemChannels(b), b.sampleRate), `${title} — ${STEM_DISPLAY[k].toLowerCase()}.wav`, "audio/wav");
  };
  const downloadAll = () => {
    if (!stems) return;
    const entries: Record<string, [Uint8Array, { level: 0 }]> = {};
    for (const k of MODEL_STEMS) {
      const b = stems[k];
      entries[`${title} — ${STEM_DISPLAY[k].toLowerCase()}.wav`] = [encodeWav24(stemChannels(b), b.sampleRate), { level: 0 }];
    }
    saveBlob(zipSync(entries), `${title} — stems.zip`, "application/zip");
  };
  const prepare = () => {
    if (!stems) return;
    stopPlayback();
    // the same AudioBuffer objects go to preparation: no copy, no re-decode
    onPrepare(
      { vocal: stems.vocals, drums: stems.drums, bass: stems.bass, instrument: stems.other },
      title.slice(0, 32),
    );
    setSent(true);
  };

  const running = phase.k === "running";
  const p = phase.k === "running" ? phase.p : null;
  let progressText = "Starting…";
  let fraction = 0;
  if (p?.phase === "download") {
    fraction = p.total ? p.loaded / p.total : 0;
    progressText = `Downloading ${model.label.toLowerCase()} model · ${fmtMB(p.loaded)} of ${fmtMB(p.total)} (first use only)`;
  } else if (p?.phase === "loading") {
    progressText = `Starting the model on the ${p.backend === "webgpu" ? "GPU" : "processor"}…`;
  } else if (p?.phase === "separating") {
    fraction = p.done / p.total;
    const rem = remainingSeconds(p.done, p.total, p.elapsedS);
    progressText = `Separating · segment ${p.done} of ${p.total}${rem !== null ? ` · about ${fmtMinutes(rem)} left` : ""}`;
  }

  return (
    <section className="up-card" data-testid="separation">
      <button
        type="button"
        className="up-card__head w-full text-left"
        aria-expanded={open}
        aria-controls="separation-body"
        data-testid="separation-toggle"
        onClick={() => setOpen((o) => !o)}
      >
        <span className="up-card__num">◐</span>
        <span className="up-card__title">stem separation</span>
        <span className="ml-auto flex items-center gap-2 font-mono text-[10px] uppercase tracking-[0.2em] text-[var(--ink-faint)]">
          only have the full song?
          <ChevronDown size={14} strokeWidth={1.5} className={open ? "rotate-180 transition-transform" : "transition-transform"} />
        </span>
      </button>

      {open && (
        <div id="separation-body" className="mt-2 grid gap-4">
          <p className="font-mono text-[12px] leading-relaxed text-[var(--ink)]">
            Split a full recording into vocals, drums, bass and instruments, then send the four stems straight to preparation below.
          </p>
          <p className="font-mono text-[12px] leading-relaxed text-[var(--signal)]" data-testid="separation-privacy">
            All audio is processed locally on your device. Your files never leave your browser. Free and unlimited.
          </p>

          <fieldset disabled={disabled || running} className="min-w-0 grid gap-4">
            <div
              className="up-drop"
              data-testid="separation-drop"
              onDragOver={(e) => e.preventDefault()}
              onDrop={(e) => { e.preventDefault(); e.stopPropagation(); if (!running && !disabled) void accept(e.dataTransfer.files[0]); }}
            >
              <span className="flex min-w-0 items-center gap-3">
                <Download size={16} strokeWidth={1.4} className="shrink-0" />
                <span className="truncate" data-testid="separation-file">
                  {file ? `${file.name}${song ? ` · ${fmtDur(song.duration)}` : " · reading…"}` : "drag & drop a full song here"}
                </span>
              </span>
              <button type="button" className="st-btn shrink-0" data-testid="separation-choose" onClick={() => inputRef.current?.click()}>
                {file ? "Choose another" : "Choose song"}
              </button>
              <input
                ref={inputRef}
                type="file"
                accept=".wav,.mp3,.flac,.aif,.aiff,.m4a,.aac,audio/*"
                className="sr-only"
                tabIndex={-1}
                aria-hidden
                data-testid="separation-input"
                onChange={(e) => { void accept(e.target.files?.[0]); e.target.value = ""; }}
              />
            </div>

            <div role="radiogroup" aria-label="Separation quality" className="grid gap-2 sm:grid-cols-2">
              {(["fast", "hq"] as SeparationMode[]).map((m) => {
                const md = SEPARATION_MODELS[m];
                const g = device ? safeguard(md, device, song?.duration ?? null) : { allowed: true, warning: null };
                const e = song && device ? estimateSeconds(md, backend, song.duration, device.mobile) : null;
                const sel = mode === m;
                return (
                  <button
                    key={m}
                    type="button"
                    role="radio"
                    aria-checked={sel}
                    disabled={!g.allowed}
                    data-testid={`separation-mode-${m}`}
                    onClick={() => setMode(m)}
                    className={`grid gap-1 border px-3 py-2 text-left font-mono text-[12px] ${sel ? "border-[var(--ink)]" : "border-[var(--bench-line)]"} disabled:opacity-50`}
                  >
                    <span className="flex items-center gap-2 uppercase tracking-[0.12em]">
                      <span className={sel ? "text-[var(--signal)]" : "text-[var(--ink-faint)]"}>{sel ? "●" : "○"}</span>
                      {md.label}
                    </span>
                    <span className="text-[var(--ink-dim)]">{md.note}</span>
                    <span className="text-[var(--ink-faint)]">
                      {cached[m] ? "model downloaded" : `${fmtMB(md.sizeBytes)} one-time download`}
                      {e ? ` · est. ${fmtRange(e)}` : ""}
                    </span>
                  </button>
                );
              })}
            </div>

            {song && device && est && (
              <p className="font-mono text-[12px] leading-relaxed text-[var(--ink)]" data-testid="separation-estimate">
                Estimated time for this {fmtDur(song.duration)} song in {model.label} mode: <strong>{fmtRange(est)}</strong>
                {" "}on the {backend === "webgpu" ? "GPU" : "processor"}. Fast desktops land near the low end. You can cancel at any time.
              </p>
            )}
            {guard.warning && (
              <p className="font-mono text-[12px] leading-relaxed text-[var(--ink-dim)]" data-testid="separation-warning">{guard.warning}</p>
            )}
          </fieldset>

          <div className="flex flex-wrap items-center gap-3">
            {!running ? (
              <button
                type="button"
                className="st-btn st-btn--primary"
                data-testid="separation-start"
                disabled={disabled || !song || !device || !guard.allowed}
                onClick={start}
              >
                {stems ? "Separate again" : "Separate stems"}
              </button>
            ) : (
              <button type="button" className="st-btn" data-testid="separation-cancel" onClick={cancel}>
                <X size={14} strokeWidth={1.5} /> Cancel
              </button>
            )}
            {(cached.fast || cached.hq) && !running && (
              <button
                type="button"
                className="st-btn st-btn--quiet"
                data-testid="separation-clear-models"
                onClick={() => void clearModels([SEPARATION_MODELS.fast, SEPARATION_MODELS.hq]).then(refreshCache)}
              >
                Remove downloaded models
              </button>
            )}
          </div>

          <label className="flex items-center gap-2 font-mono text-[11px] text-[var(--ink-dim)]">
            <input type="checkbox" data-testid="separation-profile" checked={profiling} disabled={running} onChange={e => setProfiling(e.target.checked)} />
            Detailed GPU profiling (next run; adds measurement overhead)
          </label>
          {diagnostic && (
            <details className="font-mono text-[11px] text-[var(--ink-dim)]" data-testid="separation-diagnostics">
              <summary>Performance diagnostics · {diagnostic.attempts.at(-1)?.sessionBackend ?? "initializing"}</summary>
              {diagnostic.attempts.some(a => a.error) && <p className="mt-2 text-[var(--signal)]">GPU attempt failed; see attempt errors and the active provider below.</p>}
              <p className="my-2">Local report only. No audio or file names. Unknown timings are null, not zero.</p>
              <button type="button" className="st-btn" data-testid="separation-diagnostic-download" onClick={() => saveBlob(new TextEncoder().encode(JSON.stringify({ ...diagnostic, summary: timingSummary(diagnostic) }, null, 2)), "stem-tape-separation-diagnostics.json", "application/json")}>
                Download diagnostic report
              </button>
              <pre className="mt-2 max-h-80 overflow-auto whitespace-pre-wrap break-all" data-testid="separation-diagnostic-json">{JSON.stringify({ ...diagnostic, summary: timingSummary(diagnostic) }, null, 2)}</pre>
            </details>
          )}

          {running && (
            <div className="grid gap-2" data-testid="separation-progress" aria-live="polite">
              <div className="h-[3px] w-full bg-[var(--bench-line)]">
                <div className="h-full bg-[var(--signal)] transition-[width]" style={{ width: `${Math.round(fraction * 100)}%` }} />
              </div>
              <p className="font-mono text-[12px] text-[var(--ink-dim)]">{progressText}</p>
            </div>
          )}

          {phase.k === "error" && (
            <p className="font-mono text-[12px] leading-relaxed text-[var(--signal)]" role="alert" data-testid="separation-error">{phase.msg}</p>
          )}

          {stems && (
            <div className="grid gap-2" data-testid="separation-results">
              {phase.k === "done" && phase.fellBack && (
                <p className="font-mono text-[12px] text-[var(--ink-dim)]">GPU acceleration was unavailable, so this ran on the processor.</p>
              )}
              {MODEL_STEMS.map((k, i) => (
                <div key={k} className="up-row" data-testid={`separated-${k}`}>
                  <span className="up-row__n">{String(i + 1).padStart(2, "0")}</span>
                  <span className="up-row__role">{STEM_DISPLAY[k]}</span>
                  <span className="up-row__meta min-w-0"><Waveform buf={stems[k]} /></span>
                  <button type="button" className="st-btn st-btn--quiet" aria-label={`${playing === k ? "Pause" : "Play"} ${STEM_DISPLAY[k]}`} onClick={() => play(k)}>
                    {playing === k ? <Pause size={14} strokeWidth={1.5} /> : <Play size={14} strokeWidth={1.5} />}
                  </button>
                  <button type="button" className="st-btn st-btn--quiet" aria-label={`Download ${STEM_DISPLAY[k]} WAV`} onClick={() => downloadOne(k)}>
                    WAV
                  </button>
                </div>
              ))}
              <div className="mt-2 flex flex-wrap gap-3">
                <button type="button" className="st-btn st-btn--primary" data-testid="separation-prepare" disabled={disabled} onClick={prepare}>
                  Prepare for SP-1
                </button>
                <button type="button" className="st-btn" data-testid="separation-zip" onClick={downloadAll}>
                  Download all (ZIP)
                </button>
              </div>
              {sent && (
                <p className="font-mono text-[12px] text-[var(--ink-dim)]" data-testid="separation-sent">
                  Sent to the four stem slots below. Preparation starts automatically.
                </p>
              )}
            </div>
          )}

          <div className="border-t border-[var(--bench-line)] pt-3 font-mono text-[10px] leading-relaxed text-[var(--ink-faint)]">
            Separation by SCNet and SCNet-large (Tong et al., ICASSP 2024), MIT License © 2024 starrytong · ONNX export and
            pipeline by audiojs (@audio/neural-separate, MIT) · ONNX Runtime Web (MIT, © Microsoft) · fflate (MIT).{" "}
            <button type="button" className="underline" aria-expanded={showLicences} onClick={() => setShowLicences((s) => !s)}>
              {showLicences ? "Hide licences" : "Licences"}
            </button>
            {showLicences && (
              <pre className="mt-2 max-h-64 overflow-auto whitespace-pre-wrap" data-testid="separation-licences">
                {`SCNet / SCNet-large\n\n${scnetLicense}\n\n@audio/neural-separate\n\n${neuralNotice}\n\nONNX Runtime\n\n${ortLicense}\n\nfflate\n\n${fflateLicense}`}
              </pre>
            )}
          </div>
        </div>
      )}
    </section>
  );
}
