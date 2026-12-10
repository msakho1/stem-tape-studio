import { Link } from "@tanstack/react-router";
import { useEffect, useRef, useState } from "react";

const STEMS = ["VOCALS", "DRUMS", "BASS", "INSTRUMENTS"] as const;
const DESCRIPTION = "Separate any song into vocals, drums, bass and instruments directly in your browser. Preview and download individual stems or seamlessly prepare them for your SP-1.";
const PRIVACY = "Completely free. Unlimited separation. No subscriptions. No hardware required. Your audio never leaves your browser.";

function waveform(x0: number, x1: number, y: number, phase: number, kind: number) {
  let path = "";
  for (let x = x0; x < x1; x += 3.5) {
    const n = x - x0;
    const envelope = 0.3 + 0.7 * Math.abs(Math.sin(n * 0.024 + kind * 1.2 - phase * 0.3));
    const detail = Math.abs(Math.sin(n * (0.21 + kind * 0.03) + phase * 0.5));
    const height = 2 + envelope * detail * (kind === 4 ? 32 : 17);
    path += `M${x.toFixed(1)},${(y - height).toFixed(1)}v${(height * 2).toFixed(1)}`;
  }
  return path;
}

function SeparationVisualization() {
  const [playing, setPlaying] = useState(false);
  const paths = useRef<(SVGPathElement | null)[]>([]);
  const phase = useRef(0);

  useEffect(() => {
    const preference = window.matchMedia("(prefers-reduced-motion: reduce)");
    const sync = () => setPlaying(!preference.matches);
    sync();
    preference.addEventListener("change", sync);
    return () => preference.removeEventListener("change", sync);
  }, []);

  useEffect(() => {
    if (!playing) return;
    let frameId = 0;
    let previous: number | undefined;
    const frame = (now: number) => {
      if (previous !== undefined) phase.current += Math.min(now - previous, 80) / 1000;
      previous = now;
      paths.current.forEach((path, i) => {
        path?.setAttribute("d", i === 0
          ? waveform(12, 206, 138, phase.current, 4)
          : waveform(432, 630, 49 + (i - 1) * 57, phase.current, i - 1));
      });
      frameId = requestAnimationFrame(frame);
    };
    frameId = requestAnimationFrame(frame);
    return () => cancelAnimationFrame(frameId);
  }, [playing]);

  return (
    <div className="mt-6 bg-[var(--bench)] px-3 pb-3 pt-4 md:px-5">
      <svg viewBox="0 0 640 260" className="block w-full text-[var(--ink)]" role="img" aria-label="One recording separates into four independent waveforms: vocals, drums, bass and instruments." data-testid="separation-announcement-waveform">
        <g fill="currentColor" fontFamily="ui-monospace, Menlo, monospace" fontSize="14" letterSpacing="1.5">
          <text x="12" y="77">ONE RECORDING</text>
          {STEMS.map((stem, i) => <text key={stem} x="432" y={25 + i * 57}>{stem}</text>)}
        </g>
        <path ref={(el) => { paths.current[0] = el; }} d={waveform(12, 206, 138, 0, 4)} fill="none" stroke="currentColor" strokeWidth="1.5" />
        {STEMS.map((stem, i) => (
          <g key={stem}>
            <path d={`M216,138 C310,138 320,${49 + i * 57} 418,${49 + i * 57}`} fill="none" stroke="var(--signal)" strokeWidth="1.2" opacity="0.5" />
            <path ref={(el) => { paths.current[i + 1] = el; }} d={waveform(432, 630, 49 + i * 57, 0, i)} fill="none" stroke={i % 2 === 0 ? "var(--signal)" : "currentColor"} strokeWidth="1.5" />
          </g>
        ))}
      </svg>
      <div className="flex justify-end">
        <button type="button" className="st-btn st-btn--quiet" onClick={() => setPlaying((value) => !value)}>
          {playing ? "Pause animation" : "Play animation"}
        </button>
      </div>
    </div>
  );
}

export function StemSeparationAnnouncement({ compact = false, onOpen }: { compact?: boolean; onOpen?: () => void }) {
  return (
    <section className={compact ? "border-t-2 border-[var(--signal)] py-5" : "st-section mb-8 w-full border-t-2 border-[var(--signal)] pt-6"} aria-label="Browser-based stem separation announcement" data-testid="stem-separation-announcement">
      <p className="font-mono text-[11px] uppercase leading-relaxed tracking-[0.14em] text-[var(--signal)]">NEW — BROWSER-BASED STEM SEPARATION</p>
      <h2 className={`mt-3 font-mono leading-tight tracking-tight text-[var(--ink)] ${compact ? "text-[21px]" : "text-[28px] md:text-[38px]"}`}>One song. Four stems. No limits.</h2>
      {!compact && <SeparationVisualization />}
      <div className={`mt-4 grid gap-3 font-mono leading-[1.8] text-[var(--ink-dim)] ${compact ? "text-[11px]" : "max-w-[72ch] text-[12.5px]"}`}>
        <p>{DESCRIPTION}</p>
        <p className="text-[var(--ink)]">{PRIVACY}</p>
      </div>
      <div className="mt-5">
        {onOpen
          ? <button type="button" className="st-btn st-btn--primary" onClick={onOpen}>SEPARATE STEMS</button>
          : <Link to="/device" hash="stem-separation" reloadDocument className="st-btn st-btn--primary">SEPARATE STEMS</Link>}
      </div>
    </section>
  );
}