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
      return Math.exp(-ph * 7) * (0.7 + 0.3 * Math.sin(x * 0.08 + t * 0.8));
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
    // Reduced-motion visitors still get the animation (owner request), at half speed.
    const speed = window.matchMedia("(prefers-reduced-motion: reduce)").matches ? 0.5 : 1;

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

    /** Bar-style waveform envelope (0..1) for stem `kind` of `song` at bar index n. */
    const level = (kind: number, song: number, n: number, t: number) => {
      const v = Math.abs(wave(kind, song, n * 6 + t * (kind === 0 ? 8 : 32), t * (kind === 0 ? 0.2 : 0.48)));
      const grain = 0.55 + 0.45 * Math.abs(Math.sin(n * 2.37 + song * 5.1 + kind * 1.3));
      return Math.min(1, 0.18 + v * 0.95 * grain);
    };

    const drawBars = (kind: number, song: number, x0: number, x1: number, y: number, half: number, t: number, color: string, alpha: number, bar: number, pitch: number) => {
      if (alpha <= 0.01) return;
      ctx.globalAlpha = alpha;
      ctx.fillStyle = color;
      const n = Math.floor((x1 - x0) / pitch);
      for (let k = 0; k <= n; k++) {
        const hh = Math.max(1, level(kind, song, k, t) * half);
        ctx.fillRect(x0 + k * pitch, y - hh, bar, hh * 2);
      }
    };

    const frame = (now: number) => {
      const t = ((now - start) / 1000) * speed;
      const P = progressAt(t);
      ctx.clearRect(0, 0, w, h);

      const narrow = w < 520;
      const font = narrow ? 9 : 11;
      const labelH = font + 12;
      const srcX0 = 10;
      const srcX1 = w * 0.34;
      const outX0 = w * 0.6;
      const outX1 = w - 10;
      const pitch = narrow ? 3.5 : 5;
      const bar = narrow ? 1.6 : 2.4;

      // left: two groups (label + 4 lanes, gap between groups); right: label + 4 lanes, centered
      const groupGap = labelH;
      const laneH = (h - labelH * 2 - groupGap - 10) / 8;
      const yA0 = labelH + 4;
      const yB0 = yA0 + laneH * 4 + groupGap + labelH;
      const outLane = laneH * 1.55;
      const outTop = (h - outLane * 4) / 2 + labelH / 2;

      ctx.font = `${font}px ui-monospace, Menlo, monospace`;
      ctx.textAlign = "left";
      ctx.textBaseline = "alphabetic";
      ctx.globalAlpha = 1;
      ctx.fillStyle = colB; ctx.fillText("SONG A", srcX0, yA0 - 6);
      ctx.fillStyle = colA; ctx.fillText("SONG B", srcX0, yB0 - 6);
      ctx.fillStyle = faint;
      ctx.fillText(P >= 3.95 ? "SEAMLESS TRANSITION" : "LIVE MASHUP", outX0 + 8, outTop - 10);

      for (let i = 0; i < 4; i++) {
        const m = ease(P - SWAP_INDEX[i]!); // 0 = song A, 1 = song B
        const yA = yA0 + laneH * (i + 0.5);
        const yB = yB0 + laneH * (i + 0.5);
        const yO = outTop + outLane * (i + 0.5);
        const srcHalf = laneH * 0.36;

        drawBars(i, 0, srcX0, srcX1 - 8, yA, srcHalf, t, colB, 0.35 + 0.6 * (1 - m), bar, pitch);
        drawBars(i, 1, srcX0, srcX1 - 8, yB, srcHalf, t, colA, 0.35 + 0.6 * m, bar, pitch);

        // routing curves: always drawn faintly, active route emphasised
        const mid = (srcX1 + outX0) / 2;
        const routes: [number, string, number][] = [[yA, colB, 1 - m], [yB, colA, m]];
        for (const [ys, col, c] of routes) {
          ctx.globalAlpha = 0.14 + 0.6 * c;
          ctx.strokeStyle = col;
          ctx.lineWidth = 0.8 + 0.9 * c;
          ctx.beginPath();
          ctx.moveTo(srcX1 - 4, ys);
          ctx.bezierCurveTo(mid, ys, mid, yO, outX0, yO);
          ctx.stroke();
        }

        // output: one active stem per lane, crossfading between sources
        const outHalf = outLane * 0.36;
        drawBars(i, 0, outX0 + 8, outX1, yO, outHalf, t, colB, 1 - m, bar, pitch);
        drawBars(i, 1, outX0 + 8, outX1, yO, outHalf, t, colA, m, bar, pitch);

        if (!narrow) {
          ctx.globalAlpha = 0.8;
          ctx.fillStyle = faint;
          ctx.font = `9px ui-monospace, Menlo, monospace`;
          ctx.textAlign = "right";
          ctx.fillText(OUT_ORDER[i]!.toUpperCase(), outX1, yO - outHalf - 4);
          ctx.font = `${font}px ui-monospace, Menlo, monospace`;
          ctx.textAlign = "left";
        }
      }
      ctx.globalAlpha = 1;
      if (visible) raf = requestAnimationFrame(frame);
    };

    resize();
    const ro = new ResizeObserver(() => { resize(); });
    ro.observe(canvas);
    const io = new IntersectionObserver(([e]) => {
      const was = visible;
      visible = !!e?.isIntersecting;
      if (visible && !was) raf = requestAnimationFrame(frame);
    });
    io.observe(canvas);
    raf = requestAnimationFrame(frame);
    return () => { cancelAnimationFrame(raf); ro.disconnect(); io.disconnect(); };
  }, []);

  return (
    <section className="st-section mb-8 w-full" aria-labelledby="mashup-title" data-testid="mashup-announcement">
      <p className="st-section__title" style={{ color: "var(--signal)" }}>next firmware update</p>
      <h2 id="mashup-title" className="font-mono text-[18px] uppercase leading-tight tracking-tight text-[var(--ink)] md:text-[22px]">
        Coming Soon — Live Song Transitions &amp; Mashups
      </h2>
      <p className="mt-2 font-mono text-[13px] text-[var(--ink)]">Two songs. Four stems. Endless combinations.</p>

      <div className="mt-4 border border-[var(--bench-line)] bg-[var(--bench)]">
        <canvas
          ref={canvasRef}
          className="block h-[300px] w-full md:h-[380px]"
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
