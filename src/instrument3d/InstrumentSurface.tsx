import { useEffect, useState } from "react";
import { DeviceSurface, type DeviceSurfaceProps } from "@/device/DeviceSurface";
import type { SurfaceView } from "@/device/surfaceView";
import type { Sp1LedFrameHandle } from "@/leds/useSp1LedFrame";
import { Sp1Surface3D } from "./Sp1Surface3D";

export interface InstrumentSurfaceProps extends DeviceSurfaceProps {
  viewRef: React.MutableRefObject<SurfaceView | null>;
  sp1Leds: Sp1LedFrameHandle;
}

/**
 * The instrument's stage. The SVG surface is what the server renders and what
 * stays on screen if 3D cannot start (no WebGL, lost context, failed load);
 * the 3D surface takes over once its first frame has drawn.
 */
export function InstrumentSurface({ viewRef, sp1Leds, ...svg }: InstrumentSurfaceProps) {
  const [mounted, setMounted] = useState(false);
  const [phase, setPhase] = useState<"loading" | "ready" | "failed">("loading");
  const [inspect, setInspect] = useState(false);
  useEffect(() => setMounted(true), []);
  const ready = phase === "ready";

  return (
    <div>
      <div className="st-stage" data-surface={ready ? "3d" : "svg"} data-testid="instrument-stage">
        {!ready && <DeviceSurface {...svg} />}
        {mounted && phase !== "failed" && (
          <Sp1Surface3D
            viewRef={viewRef}
            faderValues={svg.faderValues}
            pressed={svg.pressed}
            sp1Leds={sp1Leds}
            lights={svg.lights ?? "full"}
            showHitZones={svg.showHitZones}
            inspect={inspect}
            visible={ready}
            onReady={() => setPhase("ready")}
            onFail={() => {
              setInspect(false);
              setPhase("failed");
            }}
            onControlPointerDown={svg.onControlPointerDown}
            onControlPointerMove={svg.onControlPointerMove}
            onControlPointerUp={svg.onControlPointerUp}
            onControlPointerCancel={svg.onControlPointerCancel}
          />
        )}
      </div>
      {ready && (
        <div className="st-stage__bar">
          <button
            type="button"
            className="st-toggle"
            data-on={inspect}
            aria-pressed={inspect}
            onClick={() => setInspect((v) => !v)}
          >
            {inspect ? "back to playing" : "rotate"}
          </button>
          <a href="/licenses/sp1-model-MIT.txt" target="_blank" rel="noreferrer" className="st-stage__credit">
            3D model adapted from SP-1 Tape Looper · MIT
          </a>
        </div>
      )}
    </div>
  );
}
