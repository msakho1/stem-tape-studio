import { memo, useEffect, useMemo, useState } from "react";
import type { Control } from "@/device/geometry";
import svgMarkup from "@/assets/stem-tape-sp1-outline.svg?raw";

/**
 * The single authoritative SP-1 illustration used by every control accordion
 * and the Guide tab. The supplied SVG asset is injected verbatim — nothing is
 * redrawn here. Animation works only by toggling `data-active="true"` on the
 * asset's existing `[data-control]` groups.
 */

import { assetControlId, buildFrames, type MiniMotion } from "./guideFrames";

export { assetControlId, type MiniMotion };

const MARKUP = svgMarkup.replace(/<\?xml[^>]*\?>/, "");

export const Sp1GuideIllustration = memo(function Sp1GuideIllustration({
  highlight = [],
  motion = "press",
  held = [],
  className,
}: {
  highlight?: Control[];
  motion?: MiniMotion;
  held?: Control[];
  className?: string;
}) {
  const [frameIndex, setFrameIndex] = useState(0);

  // Keyed on content, not array identity: callers pass fresh literals every
  // render, and an identity-based memo would restart the timeline forever.
  const heldKey = held.map(assetControlId).sort().join(",");
  const targetKey = highlight
    .map(assetControlId)
    .filter((id) => !heldKey.split(",").includes(id))
    .join(",");
  const { frames, cycle } = useMemo(
    () =>
      buildFrames(
        targetKey ? targetKey.split(",") : [],
        heldKey ? heldKey.split(",") : [],
        motion,
      ),
    [targetKey, heldKey, motion],
  );

  useEffect(() => {
    setFrameIndex(0);
    let stopped = false;
    const timers: number[] = [];
    const run = () => {
      if (stopped) return;
      frames.forEach((f, i) => {
        timers.push(window.setTimeout(() => !stopped && setFrameIndex(i), f.at));
      });
      timers.push(window.setTimeout(run, cycle));
    };
    run();
    return () => {
      stopped = true;
      timers.forEach(clearTimeout);
    };
  }, [frames, cycle]);

  /**
   * Activation is expressed as a React-owned attribute on the host, never as a
   * post-render write into the injected SVG. The page re-renders this tree
   * several times a second while the engine runs; imperative `data-active`
   * attributes were being wiped by the very next render, which is what turned
   * every gesture into a sub-frame flash.
   */
  const activeList = (frames[frameIndex]?.active ?? []).join(" ");

  return (
    <div
      className={`sp1-illustration w-full ${className ?? ""}`}
      role="img"
      aria-label="SP-1 control illustration"
      data-active-controls={activeList}
      data-gesture={motion}
      dangerouslySetInnerHTML={{ __html: MARKUP }}
    />

  );
});

