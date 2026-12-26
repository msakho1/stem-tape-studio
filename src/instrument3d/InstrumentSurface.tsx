import { useEffect, useState } from "react";
import type { DeviceSurfaceProps } from "@/device/DeviceSurface";
import type { SurfaceView } from "@/device/surfaceView";
import type { Sp1LedFrameHandle } from "@/leds/useSp1LedFrame";
import { Sp1Surface3D } from "./Sp1Surface3D";

export interface InstrumentSurfaceProps extends DeviceSurfaceProps {
  viewRef: React.MutableRefObject<SurfaceView | null>;
  sp1Leds: Sp1LedFrameHandle;
}

/**
 * The instrument's stage stays neutral until 3D is ready. A failed 3D view
 * gets a text-only notice, never the retired flat device surface.
 */
export function InstrumentSurface({ viewRef, sp1Leds, ...svg }: InstrumentSurfaceProps) {
  const [mounted, setMounted] = useState(false);
  const [phase, setPhase] = useState<"loading" | "ready" | "failed">("loading");
  const [inspect, setInspect] = useState(false);
  useEffect(() => setMounted(true), []);
  const ready = phase === "ready";

  return (
    <div>
      <div className="st-stage" data-surface={ready ? "3d" : phase} data-testid="instrument-stage">
        {phase === "failed" && <p className="st-model-unavailable" role="status">3D instrument unavailable in this browser.</p>}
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
        </div>
      )}
    </div>
  );
}
