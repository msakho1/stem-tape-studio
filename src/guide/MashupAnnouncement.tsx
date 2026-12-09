import { useEffect, useRef } from "react";

/**
 * Announcement for the upcoming live transitions / mashups firmware feature.
 * Canvas animation: two songs (4 stems each) converge into 4 output lanes.
 * Output lanes swap source stem by stem: drums, bass, instruments, vocals.
 */

const OUT_ORDER = ["drums", "bass", "instruments", "vocals"] as const;
// Swap order per output lane index (drums first … vocals last).
const SWAP_INDEX = [0, 1, 2, 3];

// Timeline of global progress P (number of stems swapped, 0..4), ping-pong with holds.
// [time s, P]
const KEYS: [number, number][] = [
  [0, 0], [2.5, 0], // song A alone
  [7.5, 2], [11.5, 2], // mashup hold: drums+bass from B
  [16.5, 4], [19, 4], // song B alone
  [24, 2], [28, 2], // mashup hold on the way back
  [33, 0],
];
const CYCLE = 33;

const ease = (x: number) => (x <= 0 ? 0 : x >= 1 ? 1 : x * x * (3 - 2 * x));

function progressAt(t: number) {
  const tt = t % CYCLE;
  for (let i = 1; i < KEYS.length; i++) {
    const [t1, p1] = KEYS[i]!;
    const [t0, p0] = KEYS[i - 1]!;
    if (tt <= t1) return p0 + (p1 - p0) * ease((tt - t0) / (t1 - t0));
  }
  return 0;
}

/** Organic waveform amplitude for a stem character. */
function wave(kind: number, song: number, x: number, t: number) {
  const s = song * 1.7 + 0.4;
  switch (kind) {
    case 0: { // drums: transient pulses
      const beat = (x * 0.045 - t * 1.6 + s) % 1;
      const ph = beat < 0 ? beat + 1 : beat;
      return Math.exp(-ph * 7) * (0.75 + 0.25 * Math.sin(x * 0.9 + t * 9)) * Math.sin(x * 1.3 + t * 20);
    }
    case 1: // bass: slow, round
      return 0.7 * Math.sin(x * 0.06 + t * 1.4 + s) * (0.8 + 0.2 * Math.sin(x * 0.013 - t * 0.6));
    case 2: // instruments: layered harmonics
      return 0.42 * Math.sin(x * 0.11 - t * 2.1 + s) + 0.28 * Math.sin(x * 0.27 + t * 1.3 + s * 2);
    default: { // vocals: phrased, breathing envelope
      const env = 0.5 + 0.5 * Math.sin(x * 0.018 - t * 0.9 + s);
      return env * env * 0.85 * Math.sin(x * 0.19 + t * 3.1 + Math.sin(x * 0.04 + s) * 2);
    }
  }
}

export function MashupAnnouncement() {
  const canvasRef = useRef<HTMLCanvasElement>(null);

  useEffect(() => {
    const canvas = canvasRef.current;
    if (!canvas) return;
    const ctx = canvas.getContext("2d");
    if (!ctx) return;
    const css = getComputedStyle(canvas);
    const colA = css.getPropertyValue("--signal").trim() || "#e5484d";
    const colB = css.getPropertyValue("--ink").trim() || "#000";
    const faint = css.getPropertyValue("--ink-faint").trim() || "#888";
    const reduced = window.matchMedia("(prefers-reduced-motion: reduce)").matches;

    let w = 0, h = 0, raf = 0, visible = true;
    const start = performance.now();

    const resize = () => {
      const r = canvas.getBoundingClientRect();
      const dpr = Math.min(window.devicePixelRatio || 1, 2);
      w = r.width; h = r.height;
      canvas.width = Math.round(w * dpr);
      canvas.height = Math.round(h * dpr);
      ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    };

    const drawWave = (kind: number, song: number, x0: number, x1: number, y: number, amp: number, t: number, color: string, alpha: number, lw: number) => {
      if (alpha <= 0.01) return;
      ctx.globalAlpha = alpha;
      ctx.strokeStyle = color;
      ctx.lineWidth = lw;
      ctx.beginPath();
      const step = 2;
      for (let x = x0; x <= x1; x += step) {
        // taper ends
        const edge = Math.min(1, (x - x0) / 18, (x1 - x) / 18);
        const v = wave(kind, song, x, t) * amp * Math.max(0, edge);
        if (x === x0) ctx.moveTo(x, y + v); else ctx.lineTo(x, y + v);
      }
      ctx.stroke();
    };

    const frame = (now: number) => {
      const t = reduced ? 9.5 : (now - start) / 1000;
      const P = progressAt(t);
      ctx.clearRect(0, 0, w, h);
      ctx.lineCap = "round";
      ctx.lineJoin = "round";

      const narrow = w < 520;
      const srcX1 = w * (narrow ? 0.3 : 0.3);
      const outX0 = w * (narrow ? 0.6 : 0.58);
      const padY = 14;
      const srcGap = (h - padY * 2) / 8;
      const outGap = (h - padY * 2) / 4;
      const srcAmp = Math.min(srcGap * 0.36, 10);
      const outAmp = Math.min(outGap * 0.34, 18);

      for (let i = 0; i < 4; i++) {
        const m = ease(P - SWAP_INDEX[i]!); // 0 = song A, 1 = song B
        const yA = padY + srcGap * (i + 0.5);
        const yB = padY + srcGap * (i + 4.5);
        const yO = padY + outGap * (i + 0.5);

        // source lanes
        drawWave(i, 0, 6, srcX1, yA, srcAmp, t, colA, 0.22 + 0.68 * (1 - m), 1.2);
        drawWave(i, 1, 6, srcX1, yB, srcAmp, t, colB, 0.22 + 0.68 * m, 1.2);

        // convergence paths: curved ribbons, weight follows contribution
        const routes: [number, string, number][] = [[yA, colA, 1 - m], [yB, colB, m]];
        for (const [ys, col, c] of routes) {
          ctx.globalAlpha = 0.08 + 0.55 * c;
          ctx.strokeStyle = col;
          ctx.lineWidth = 0.6 + 2.2 * c;
          ctx.beginPath();
          ctx.moveTo(srcX1 + 4, ys);
          const mid = (srcX1 + outX0) / 2;
          ctx.bezierCurveTo(mid, ys, mid, yO, outX0 - 4, yO);
          ctx.stroke();
          // signal particle travelling along the active path
          if (c > 0.05) {
            const u = ((t * 0.35 + i * 0.21 + (col === colA ? 0 : 0.5)) % 1);
            const a = 1 - u;
            const px = a * a * a * (srcX1 + 4) + 3 * a * a * u * mid + 3 * a * u * u * mid + u * u * u * (outX0 - 4);
            const py = a * a * a * ys + 3 * a * a * u * ys + 3 * a * u * u * yO + u * u * u * yO;
            ctx.globalAlpha = 0.85 * c;
            ctx.fillStyle = col;
            ctx.beginPath();
            ctx.arc(px, py, 1.8, 0, Math.PI * 2);
            ctx.fill();
          }
        }

        // output lane: crossfade of the two sources (one active stem per lane)
        drawWave(i, 0, outX0, w - 6, yO, outAmp * (1 - m * 0.6), t, colA, 1 - m, 1.8);
        drawWave(i, 1, outX0, w - 6, yO, outAmp * (0.4 + m * 0.6), t, colB, m, 1.8);

        ctx.globalAlpha = 0.9;
        ctx.fillStyle = faint;
        ctx.font = `9px ui-monospace, Menlo, monospace`;
        ctx.textAlign = "right";
        ctx.fillText(OUT_ORDER[i]!.toUpperCase(), w - 6, yO - outAmp - 4);
      }
      ctx.globalAlpha = 1;
      if (!reduced && visible) raf = requestAnimationFrame(frame);
    };

    resize();
    const ro = new ResizeObserver(() => { resize(); if (reduced) frame(performance.now()); });
    ro.observe(canvas);
    const io = new IntersectionObserver(([e]) => {
      const was = visible;
      visible = !!e?.isIntersecting;
      if (visible && !was && !reduced) raf = requestAnimationFrame(frame);
    });
    io.observe(canvas);
    raf = requestAnimationFrame(frame);
    return () => { cancelAnimationFrame(raf); ro.disconnect(); io.disconnect(); };
  }, []);

  return (
    <section className="st-section mb-8 w-full" aria-labelledby="mashup-title" data-testid="mashup-announcement">
      <p className="st-section__title" style={{ color: "var(--signal)" }}>next firmware update · in hardware validation</p>
      <h2 id="mashup-title" className="font-mono text-[18px] uppercase leading-tight tracking-tight text-[var(--ink)] md:text-[22px]">
        Coming Soon — Live Song Transitions &amp; Mashups
      </h2>
      <p className="mt-2 font-mono text-[13px] text-[var(--ink)]">Two songs. Four stems. Endless combinations.</p>

      <div className="mt-4 border border-[var(--bench-line)] bg-[var(--bench)]">
        <div className="flex justify-between px-2 pt-2 font-mono text-[9px] uppercase tracking-[0.16em] text-[var(--ink-faint)]">
          <span><span style={{ color: "var(--signal)" }}>■ song a</span>{"  "}<span className="text-[var(--ink)]">■ song b</span></span>
          <span>4 active stems</span>
        </div>
        <canvas
          ref={canvasRef}
          className="block h-[220px] w-full md:h-[260px]"
          role="img"
          aria-label="Animation: two songs of four stems each converge into four output lanes, swapping drums, bass, instruments and vocals one at a time, holding a mashup in between, then reversing."
        />
      </div>

      <div className="mt-4 grid max-w-[66ch] gap-3 font-mono text-[12.5px] leading-[1.85] text-[var(--ink-dim)]">
        <p className="m-0">
          Imagine transitioning from J Dilla into a Playboi Carti track seamlessly — not by fading between two songs, but by
          gradually merging their individual stems.
        </p>
        <p className="m-0">
          STEM TAPE automatically matches the tempo of both songs, allowing you to progressively replace the drums, bass,
          instruments and vocals. You can pause a transition at any point and perform with stems from both songs
          simultaneously, independently scratching, reversing, looping and applying effects in real time.
        </p>
        <p className="m-0">All running natively on the original SP-1 hardware.</p>
        <p className="m-0 text-[var(--ink)]">A pocket-sized DJ deck, reimagined.</p>
        <p className="m-0 text-[10px] uppercase tracking-[0.16em] text-[var(--ink-faint)]">Coming in soon the next firmware update.</p>
      </div>
    </section>
  );
}
