import { useEffect, useRef, useState } from "react";
import { Link } from "@tanstack/react-router";
import { SiteHeader } from "@/components/SiteHeader";
import modelAsset from "@/assets/instrument3d/sp1-stemtape-v1.glb.asset.json";
import type { Sp1Renderer } from "./Sp1Renderer";
import { SHOWCASE_CHAPTERS, clampProgress, showcaseSample } from "./showcaseTimeline";

// Finish the last stem replacement, without entering the hidden browser chapter.
const STORY_END = SHOWCASE_CHAPTERS.length - 1 + 0.4;

/** One persistent, non-interactive canvas. Native scroll is the only timeline. */
export function ProductShowcase() {
  const storyRef = useRef<HTMLDivElement>(null);
  const stageRef = useRef<HTMLDivElement>(null);
  const glRef = useRef<HTMLDivElement>(null);
  const progressRef = useRef(0);
  const introRef = useRef(1);
  const rendererRef = useRef<Sp1Renderer | null>(null);
  const [live, setLive] = useState(false);
  const [failed, setFailed] = useState(false);

  useEffect(() => {
    const story = storyRef.current;
    const stage = stageRef.current;
    const host = glRef.current;
    if (!story || !stage || !host) return;
    let cancelled = false;
    let raf = 0;
    let visible = true;
    let renderer: Sp1Renderer | null = null;
    // The homepage always follows native scroll, including with Reduce motion on.
    const draw = () => {
      raf = 0;
      if (cancelled || document.hidden) return;
      const rect = story.getBoundingClientRect();
      const span = Math.max(1, story.offsetHeight - stage.offsetHeight);
      // Chapter 01 owns extra scroll for its opening; the story proper starts after it.
      const chapters = Array.from(story.querySelectorAll<HTMLElement>(".st-story__chapter"));
      const extra = Math.max(0, (chapters[0]?.offsetHeight ?? 0) - (chapters[1]?.offsetHeight ?? 0));
      const scrolled = -rect.top;
      const intro = extra <= 0 ? 1 : Math.max(0, Math.min(1, scrolled / extra));
      const progress = Math.min(STORY_END, clampProgress((scrolled - extra) / Math.max(1, span - extra) * STORY_END));
      progressRef.current = progress;
      introRef.current = intro;
      stage.style.setProperty("--story-progress", String(Math.max(0, Math.min(1, scrolled / span))));
      story.dataset["progress"] = progress.toFixed(4);
      story.dataset["copyChapter"] = String(Math.min(SHOWCASE_CHAPTERS.length - 1, Math.round(progress)));
      story.dataset["intro"] = intro.toFixed(4);
      for (const [i, chapter] of chapters.entries()) {
        const distance = Math.min(progress, SHOWCASE_CHAPTERS.length - 1) - i;
        chapter.style.setProperty("--copy-opacity", String(Math.max(0, 1 - Math.abs(distance) * 1.8)));
        chapter.style.setProperty("--copy-shift", `${-distance * 24}px`);
      }
      const sample = showcaseSample(progress, false, intro);
      if (renderer && visible) {
        renderer.setRunning(true);
        renderer.setShowcaseIntro(intro);
        renderer.setShowcasePose(sample.direction, sample.target, sample.zoom);
        renderer.setDemonstrationFrame(sample.frame);
        renderer.setRocker(sample.rocker, true);
        renderer.setShowcaseWaveforms(progress, false);
      }
    };
    const schedule = () => { if (!raf && !cancelled) raf = requestAnimationFrame(draw); };
    const io = new IntersectionObserver(([entry]) => {
      visible = !!entry?.isIntersecting;
      renderer?.setRunning(visible && !document.hidden);
      if (visible) schedule();
    });
    io.observe(stage);
    const visibility = () => {
      renderer?.setRunning(visible && !document.hidden);
      if (!document.hidden) schedule();
    };
    window.addEventListener("scroll", schedule, { passive: true });
    window.addEventListener("resize", schedule);
    document.addEventListener("visibilitychange", visibility);
    schedule();
    void (async () => {
      try {
        const { Sp1Renderer } = await import("./Sp1Renderer");
        if (cancelled) return;
        renderer = new Sp1Renderer(host, {
          mode: "showcase", coarsePointer: window.matchMedia("(pointer: coarse)").matches,
          reducedMotion: true, // Snap controls to scroll samples; do not add time-based springs.
          onContextLost: () => { if (!cancelled) { setFailed(true); setLive(false); renderer?.dispose(); rendererRef.current = null; renderer = null; } },
        });
        const sample = showcaseSample(progressRef.current, false, introRef.current);
        renderer.setShowcaseIntro(introRef.current);
        renderer.setShowcasePose(sample.direction, sample.target, sample.zoom);
        renderer.setShowcaseWaveforms(progressRef.current, false);
        await renderer.load(modelAsset.url);
        if (cancelled) return;
        rendererRef.current = renderer;
        setLive(true);
        schedule();
      } catch (error) {
        renderer?.dispose();
        renderer = null;
        if (!cancelled) { setFailed(true); console.warn("STEM TAPE showcase: 3D unavailable", error); }
      }
    })();
    return () => {
      cancelled = true;
      cancelAnimationFrame(raf);
      io.disconnect();
      window.removeEventListener("scroll", schedule);
      window.removeEventListener("resize", schedule);
      document.removeEventListener("visibilitychange", visibility);
      renderer?.dispose();
      rendererRef.current = null;
    };
  }, []);

  return (
    <div className="st-product">
      <SiteHeader active="home" />
      <main>
        <div ref={storyRef} className="st-story" data-testid="product-story" data-progress="0" data-copy-chapter="0">
          <div ref={stageRef} className="st-story__stage" data-testid="product-stage" data-scene-ready={live || failed ? "true" : undefined}>
            <div className="st-story__visual" role="img" aria-label="SP-1 product reveal. Scroll to explore the instrument.">
              {failed && <p className="st-model-unavailable" role="status">3D view unavailable in this browser.</p>}
              <div ref={glRef} className="st-story__gl" data-live={live} data-testid="showcase-model" />
            </div>
            <div className="st-story__rail" aria-hidden="true"><span>SP-1 / STEM TAPE</span><span>SCROLL TO EXPLORE ↓</span></div>
            <div className="st-story__progress" aria-hidden="true" />
          </div>
          {SHOWCASE_CHAPTERS.map((chapter, i) => (
            <section key={chapter.title} className={i === 0 && !failed ? "st-story__chapter st-story__chapter--intro" : "st-story__chapter"} aria-labelledby={`chapter-${i}`} data-testid={`showcase-chapter-${i}`}>
              <div className="st-story__copy">
                <p className="st-story__eyebrow"><span>{String(i + 1).padStart(2, "0")} / {String(SHOWCASE_CHAPTERS.length).padStart(2, "0")}</span></p>
                {i === 0 ? <h1 id={`chapter-${i}`}><span className="st-story__name">{chapter.title}</span><span className="st-story__subtitle">A DJ deck in<br />your pocket.</span></h1> : <h2 id={`chapter-${i}`}>{chapter.title}</h2>}
                {chapter.body.split("\n\n").map((paragraph) => <p key={paragraph} className="st-story__body">{paragraph}</p>)}
              </div>
            </section>
          ))}
        </div>
        <section className="st-product__finish" aria-labelledby="showcase-finish">
          <p className="st-story__eyebrow">HARDWARE. SOFTWARE. YOUR MUSIC.</p>
          <h2 id="showcase-finish">Your next move.</h2>
          <div className="st-product__actions">
            <Link to="/firmware" className="st-product__cta st-product__cta--outline">EXPLORE THE FIRMWARE <span aria-hidden="true">↗</span></Link>
          </div>
          <p className="st-product__note">ST84 runs natively on SP-1 hardware. The web instrument and stem separation run in your browser.</p>
        </section>
      </main>
    </div>
  );
}