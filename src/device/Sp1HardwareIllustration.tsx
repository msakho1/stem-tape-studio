import { memo, useEffect, useRef, useState } from "react";
import svgMarkup from "@/assets/stem-tape-sp1-outline.svg?raw";
import { evaluateTimeline, hwGuideTimelineMs, type HwTimeline } from "@/guide/hardwareTimeline";

/**
 * Timeline-driven variant of the shared SP-1 illustration. It injects the same
 * authoritative SVG asset, reuses the coral `data-active-controls` highlight
 * overlay for pressed controls, moves fader caps / the rocker through CSS
 * variables, and draws the eight single-colour LEDs on an aligned overlay.
 * Sp1GuideIllustration (Web lessons) is untouched.
 */
const MARKUP = svgMarkup.replace(/<\?xml[^>]*\?>/, "");
const FADER_X = [208, 338, 468, 598];
const FADER_TOP = 438;
const FADER_TRAVEL = 150;
const TRACK_LED = FADER_X.map((x) => ({ x, y: 673 }));
/** S1 nearest PLAY (top of the strip) … S4 nearest FUNCTION. */
const SIDE_LED = [420, 500, 580, 660].map((y) => ({ x: 742, y }));
const REST_MS = 900;

export const Sp1HardwareIllustration = memo(function Sp1HardwareIllustration({
  timeline,
  label,
  showCaption = true,
}: {
  timeline: HwTimeline;
  label: string;
  /** False when a parent draws the caption (3D tutorial fallback). */
  showCaption?: boolean;
}) {
  const host = useRef<HTMLDivElement>(null);
  const [t, setT] = useState(0);
  const [visible, setVisible] = useState(false);

  useEffect(() => {
    const el = host.current;
    if (!el || typeof IntersectionObserver === "undefined") {
      setVisible(true);
      return;
    }
    const io = new IntersectionObserver(([e]) => setVisible(!!e?.isIntersecting), { rootMargin: "120px" });
    io.observe(el);
    return () => io.disconnect();
  }, []);

  useEffect(() => {
    if (!visible) return;
    const cycle = timeline.duration + REST_MS;
    const start = performance.now();
    let raf = 0;
    let last = -1;
    const tick = (now: number) => {
      const el = hwGuideTimelineMs(now - start) % cycle;
      // ~30 fps is plenty for brightness and travel.
      if (now - last > 32) {
        last = now;
        setT(Math.min(el, timeline.duration));
      }
      raf = requestAnimationFrame(tick);
    };
    raf = requestAnimationFrame(tick);
    return () => cancelAnimationFrame(raf);
  }, [visible, timeline]);

  const f = evaluateTimeline(timeline, t);
  const active = [
    ...f.pressed,
    ...(f.rocker !== 0 ? ["rocker"] : []),
    ...f.movingFaders.map((i) => `fader-${i + 1}`),
  ].join(" ");
  const style: Record<string, string> = { "--hw-rk": `${f.rocker * -9}px` };
  f.faders.forEach((p, i) => (style[`--hw-f${i + 1}`] = `${(1 - p) * FADER_TRAVEL}px`));

  return (
    <figure className="m-0">
      <div ref={host} className="relative mx-auto w-full max-w-[260px]">
        <div
          className="sp1-illustration w-full"
          role="img"
          aria-label={label}
          data-gesture="timeline"
          data-active-controls={active}
          style={style as React.CSSProperties}
          dangerouslySetInnerHTML={{ __html: MARKUP }}
        />
        <svg viewBox="0 0 900 1120" className="pointer-events-none absolute inset-0 h-full w-full" aria-hidden>
          {[...TRACK_LED.map((p, i) => ({ ...p, v: f.track[i]!, id: `t${i}` })), ...SIDE_LED.map((p, i) => ({ ...p, v: f.side[i]!, id: `s${i}` }))].map(
            (p) => (
              <g key={p.id} data-hw-led={p.id} data-level={p.v.toFixed(2)}>
                <circle cx={p.x} cy={p.y} r={11} fill="#d2d2cc" stroke="#8d8d87" strokeWidth={1.5} />
                <circle cx={p.x} cy={p.y} r={24} fill="#ffb21f" opacity={p.v * 0.45} />
                <circle cx={p.x} cy={p.y} r={10} fill="#ffcf5a" opacity={p.v} />
              </g>
            ),
          )}
          {f.ghost && (
            <line
              x1={FADER_X[f.ghost.i]! - 34}
              x2={FADER_X[f.ghost.i]! + 34}
              y1={FADER_TOP + (1 - f.ghost.pos) * FADER_TRAVEL}
              y2={FADER_TOP + (1 - f.ghost.pos) * FADER_TRAVEL}
              stroke="#ef7479"
              strokeWidth={4}
              strokeDasharray="8 6"
            />
          )}
        </svg>
      </div>
      {showCaption && (
        <figcaption className="mt-2 min-h-[2.4em] text-center font-mono text-[10px] uppercase tracking-[0.14em] text-[var(--ink-dim)]">
          {f.caption || "\u00a0"}
          {timeline.timingNote && (
            <span className="mt-1 block normal-case tracking-normal text-[var(--ink-faint)]">({timeline.timingNote})</span>
          )}
        </figcaption>
      )}
    </figure>
  );
});
