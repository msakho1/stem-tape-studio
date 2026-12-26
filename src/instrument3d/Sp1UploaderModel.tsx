import { useEffect, useRef, useState } from "react";
import modelAsset from "@/assets/instrument3d/sp1-stemtape-v1.glb.asset.json";
import sp1Outline from "@/assets/stem-tape-sp1-outline.svg";
import { Sp1ConnectLeds } from "@/device/Sp1ConnectLeds";
import type { Sp1Renderer } from "./Sp1Renderer";
import { uploaderLedLevels, uploaderVisualInterval, type UploaderVisualState } from "./uploaderLeds";

/** Uploader view only: rotation never dispatches instrument or USB controls. */
export function Sp1UploaderModel(state: UploaderVisualState) {
  const hostRef = useRef<HTMLDivElement | null>(null);
  const glRef = useRef<HTMLDivElement | null>(null);
  const rendererRef = useRef<Sp1Renderer | null>(null);
  const stateRef = useRef(state);
  stateRef.current = state;
  const connectedAt = useRef(0);
  const [visible, setVisible] = useState(false);
  const [live, setLive] = useState(false);
  const [failed, setFailed] = useState(false);

  useEffect(() => {
    connectedAt.current = performance.now();
  }, [state.connected]);

  useEffect(() => {
    const host = hostRef.current;
    if (!host) return;
    const io = new IntersectionObserver(([entry]) => setVisible(!!entry?.isIntersecting));
    io.observe(host);
    return () => io.disconnect();
  }, []);

  useEffect(() => {
    if (!visible || failed) return;
    const host = glRef.current;
    if (!host) return;
    let cancelled = false;
    let renderer: Sp1Renderer | null = null;
    let timer = 0;
    let lastLevels = "";
    const fail = () => { if (!cancelled) setFailed(true); };
    const tick = () => {
      if (cancelled || !renderer) return;
      if (!document.hidden) {
        const levels = uploaderLedLevels(stateRef.current, performance.now() - connectedAt.current);
        const key = levels.join(",");
        if (key !== lastLevels) {
          lastLevels = key;
          hostRef.current?.setAttribute("data-led-levels", key);
          // No continuously animated source: one frame on an LED change.
          renderer.setLedSource(() => ({ values: levels.map((v) => v * 127), animated: false }));
        }
      }
      timer = window.setTimeout(tick, uploaderVisualInterval(stateRef.current.busy));
    };
    const start = async () => {
      // Never initiate model downloads, parsing or shader creation mid-transfer.
      if (cancelled) return;
      if (stateRef.current.busy || document.hidden) {
        timer = window.setTimeout(() => void start(), 200);
        return;
      }
      try {
        const { Sp1Renderer } = await import("./Sp1Renderer");
        if (cancelled) return;
        if (stateRef.current.busy) {
          timer = window.setTimeout(() => void start(), 200);
          return;
        }
        renderer = new Sp1Renderer(host, {
          mode: "tutorial",
          coarsePointer: window.matchMedia("(pointer: coarse)").matches,
          reducedMotion: window.matchMedia("(prefers-reduced-motion: reduce)").matches,
          onContextLost: fail,
        });
        await renderer.load(modelAsset.url);
        if (cancelled) return;
        rendererRef.current = renderer;
        setLive(true);
        tick();
      } catch {
        fail();
      }
    };
    timer = window.setTimeout(() => void start(), 140);
    return () => {
      cancelled = true;
      window.clearTimeout(timer);
      rendererRef.current = null;
      renderer?.dispose();
      setLive(false);
    };
  }, [visible, failed]);

  return (
    <div ref={hostRef} data-testid="sp1-uploader-model" data-surface={live ? "3d" : "svg"} data-busy={state.busy}>
      <div className="st-tutorial">
        {!live && (
          <div className="st-tutorial__flat">
            <img src={sp1Outline} alt="Line illustration of the SP-1" className="w-full select-none" draggable={false} />
            <Sp1ConnectLeds connected={state.connected} />
          </div>
        )}
        <div ref={glRef} className="st-tutorial__gl" data-visible={live} role="img" aria-label="SP-1 uploader model. Drag to rotate." />
        {live && <button type="button" className="st-tutorial__reset" onClick={() => rendererRef.current?.resetView()}>reset view</button>}
      </div>
      {live && <a href="/licenses/sp1-model-MIT.txt" target="_blank" rel="noreferrer" className="st-stage__credit">3D model adapted from SP-1 Tape Looper · MIT</a>}
    </div>
  );
}