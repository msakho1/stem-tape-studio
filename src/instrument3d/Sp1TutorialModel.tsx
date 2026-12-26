import { useEffect, useRef, useState, type ReactNode } from "react";
import modelAsset from "@/assets/instrument3d/sp1-stemtape-v1.glb.asset.json";
import { viewDirFor, type TutorialFrame, type ViewFocus } from "./modelMap";
import type { Sp1Renderer } from "./Sp1Renderer";

/**
 * Browsers allow only a handful of live 3D canvases. Cards take a slot while
 * they are on screen and hand it back when they leave; a card without a slot
 * shows its still or its flat illustration until one frees up.
 */
let liveCount = 0;
const waiting: (() => void)[] = [];
function maxLive(): number {
  return window.matchMedia("(pointer: coarse)").matches ? 4 : 9;
}
function acquire(grant: () => void): () => void {
  let granted = false;
  const take = () => {
    granted = true;
    liveCount++;
    grant();
  };
  if (liveCount < maxLive()) take();
  else waiting.push(take);
  return () => {
    if (granted) {
      liveCount--;
      waiting.shift()?.();
    } else {
      const i = waiting.indexOf(take);
      if (i >= 0) waiting.splice(i, 1);
    }
  };
}

export interface Sp1TutorialModelProps {
  label: string;
  focus: ViewFocus;
  /** The frame to show at performance.now() = `now`. */
  frameAt: (now: number) => TutorialFrame;
  /** Flat illustration shown until the 3D model is live, and if it cannot start. */
  fallback: ReactNode;
}

/**
 * A rotatable SP-1 that demonstrates a gesture. It is display only: it never
 * forwards a pointer to the instrument, so it cannot press a real control,
 * reach the audio engine or change the instrument's state.
 */
export function Sp1TutorialModel({ label, focus, frameAt, fallback }: Sp1TutorialModelProps) {
  const hostRef = useRef<HTMLDivElement | null>(null);
  const glRef = useRef<HTMLDivElement | null>(null);
  const rendererRef = useRef<Sp1Renderer | null>(null);
  const frameRef = useRef(frameAt);
  frameRef.current = frameAt;
  const dir = viewDirFor(focus);
  const dirRef = useRef(dir);
  dirRef.current = dir;
  const dirKey = dir.join(",");

  const [visible, setVisible] = useState(false);
  const [live, setLive] = useState(false);
  const [failed, setFailed] = useState(false);
  const [still, setStill] = useState<string | null>(null);

  useEffect(() => {
    const el = hostRef.current;
    if (!el || typeof IntersectionObserver === "undefined") {
      setVisible(true);
      return;
    }
    const io = new IntersectionObserver(([e]) => setVisible(!!e?.isIntersecting), { rootMargin: "80px" });
    io.observe(el);
    return () => io.disconnect();
  }, []);

  // Live only while on screen: created on entry, released on exit.
  useEffect(() => {
    if (!visible || failed) return;
    const host = glRef.current;
    if (!host) return;
    let cancelled = false;
    let renderer: Sp1Renderer | null = null;
    let release: (() => void) | null = null;
    const fail = () => {
      if (!cancelled) setFailed(true);
    };
    // A card flicked past while scrolling never starts a renderer.
    const timer = window.setTimeout(() => {
      release = acquire(() => {
        void (async () => {
          try {
            const { Sp1Renderer } = await import("./Sp1Renderer");
            if (cancelled) return;
            renderer = new Sp1Renderer(host, {
              mode: "tutorial",
              coarsePointer: window.matchMedia("(pointer: coarse)").matches,
              reducedMotion: false,
              onContextLost: fail,
            });
            renderer.setViewDirection(dirRef.current);
            await renderer.load(modelAsset.url);
            if (cancelled) return;
            renderer.setFrameSource((now) => frameRef.current(now));
            rendererRef.current = renderer;
            setLive(true);
          } catch (err) {
            console.warn("[stem tape] 3D tutorial unavailable, using the flat illustration", err);
            fail();
          }
        })();
      });
    }, 140);
    return () => {
      cancelled = true;
      window.clearTimeout(timer);
      if (renderer) {
        if (rendererRef.current === renderer) {
          const shot = renderer.snapshot();
          if (shot) setStill(shot);
        }
        renderer.dispose();
      }
      rendererRef.current = null;
      release?.();
      setLive(false);
    };
  }, [visible, failed]);

  useEffect(() => {
    rendererRef.current?.setViewDirection(dirRef.current);
  }, [dirKey]);

  return (
    <div ref={hostRef} className="st-tutorial" data-live={live} data-testid="sp1-tutorial">
      {!live && (still ? <img src={still} alt="" className="st-tutorial__still" /> : <div className="st-tutorial__flat">{fallback}</div>)}
      <div ref={glRef} className="st-tutorial__gl" data-visible={live} role="img" aria-label={`${label}. Drag to rotate.`} />
      {live && (
        <button type="button" className="st-tutorial__reset" onClick={() => rendererRef.current?.resetView()}>
          reset view
        </button>
      )}
    </div>
  );
}
