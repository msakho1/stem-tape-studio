import { memo, useEffect, useMemo, useRef, useState } from "react";
import type { Control } from "@/device/geometry";
import type { MiniMotion } from "@/device/guideFrames";
import { Sp1GuideIllustration } from "@/device/Sp1GuideIllustration";
import { Sp1HardwareIllustration } from "@/device/Sp1HardwareIllustration";
import { evaluateTimeline, hwGuideTimelineMs, type HwTimeline } from "@/guide/hardwareTimeline";
import { Sp1TutorialModel } from "./Sp1TutorialModel";
import { hardwareLessonTimeline, webLessonTimeline } from "./tutorialFrames";

const now = () => (typeof performance !== "undefined" ? performance.now() : 0);

/** Web lessons: the 3D model performs the lesson's gesture on a loop. */
export const GuideIllustration3D = memo(function GuideIllustration3D({
  highlight = [],
  motion = "press",
  held = [],
}: {
  highlight?: Control[];
  motion?: MiniMotion;
  held?: Control[];
}) {
  // Keyed on content: callers pass fresh array literals on every render.
  const key = `${highlight.join(",")}|${held.join(",")}|${motion}`;
  const timeline = useMemo(
    () => webLessonTimeline(highlight, held, motion),
    // eslint-disable-next-line react-hooks/exhaustive-deps
    [key],
  );
  const start = useRef(0);
  useEffect(() => {
    start.current = now();
  }, [timeline]);
  return (
    <Sp1TutorialModel
      label="SP-1 control demonstration"
      focus={timeline.focus}
      frameAt={(t) => timeline.frameAt(t - start.current)}
      fallback={<Sp1GuideIllustration highlight={highlight} motion={motion} held={held} />}
    />
  );
});

/** Hardware guide: the firmware timeline, slowed by the guide's playback rate. */
export const HardwareIllustration3D = memo(function HardwareIllustration3D({
  timeline,
  label,
}: {
  timeline: HwTimeline;
  label: string;
}) {
  const demo = useMemo(() => hardwareLessonTimeline(timeline), [timeline]);
  const start = useRef(0);
  const [caption, setCaption] = useState("");
  /** Timeline time for a wall-clock instant; holds on the last frame through the rest. */
  const at = (t: number) => Math.min(hwGuideTimelineMs(t - start.current) % demo.cycle, timeline.duration);
  const atRef = useRef(at);
  atRef.current = at;

  useEffect(() => {
    start.current = now();
    const tick = () => setCaption(evaluateTimeline(timeline, atRef.current(now())).caption);
    tick();
    const id = window.setInterval(tick, 120);
    return () => window.clearInterval(id);
  }, [timeline]);

  return (
    <figure className="m-0">
      <Sp1TutorialModel
        label={label}
        focus={demo.focus}
        frameAt={(t) => demo.frameAt(at(t))}
        fallback={<Sp1HardwareIllustration timeline={timeline} label={label} showCaption={false} />}
      />
      <figcaption className="mt-2 min-h-[2.4em] text-center font-mono text-[10px] uppercase tracking-[0.14em] text-[var(--ink-dim)]">
        {caption || "\u00a0"}
        {timeline.timingNote && (
          <span className="mt-1 block normal-case tracking-normal text-[var(--ink-faint)]">({timeline.timingNote})</span>
        )}
      </figcaption>
    </figure>
  );
});
