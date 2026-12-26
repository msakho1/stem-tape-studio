import { useEffect, useRef } from "react";
import type { Control } from "@/device/geometry";
import type { SurfaceView } from "@/device/surfaceView";
import type { Sp1LedFrameHandle } from "@/leds/useSp1LedFrame";
import modelAsset from "@/assets/instrument3d/sp1-stemtape-v1.glb.asset.json";
import type { Sp1Renderer } from "./Sp1Renderer";

export interface Sp1Surface3DProps {
  viewRef: React.MutableRefObject<SurfaceView | null>;
  faderValues: readonly number[];
  pressed: readonly Control[];
  sp1Leds: Sp1LedFrameHandle;
  lights: "full" | "dim";
  showHitZones: boolean;
  inspect: boolean;
  visible: boolean;
  onReady: () => void;
  onFail: () => void;
  onControlPointerDown: (control: Control, e: React.PointerEvent) => void;
  onControlPointerMove: (control: Control, e: React.PointerEvent) => void;
  onControlPointerUp: (control: Control, e: React.PointerEvent) => void;
  onControlPointerCancel: (control: Control, e: React.PointerEvent) => void;
}

type Sp1Window = Window & { __sp1View?: { point(control: Control): { x: number; y: number } | null } };

/**
 * The playable 3D surface. Like the SVG surface it is deliberately dumb:
 * it turns a pointer into a Control id and forwards the event to the same
 * handlers, and it shows whatever state it is handed.
 */
export function Sp1Surface3D(props: Sp1Surface3DProps) {
  const hostRef = useRef<HTMLDivElement | null>(null);
  const rendererRef = useRef<Sp1Renderer | null>(null);
  /** Each pointer owns the control it went down on until it lifts. */
  const owned = useRef(new Map<number, Control>());
  const latest = useRef(props);
  latest.current = props;

  useEffect(() => {
    const host = hostRef.current;
    if (!host) return;
    let cancelled = false;
    let renderer: Sp1Renderer | null = null;
    const viewRef = latest.current.viewRef;
    const fail = () => {
      if (cancelled) return;
      cancelled = true;
      viewRef.current = null;
      latest.current.onFail();
    };
    void (async () => {
      try {
        const { Sp1Renderer } = await import("./Sp1Renderer");
        if (cancelled) return;
        renderer = new Sp1Renderer(host, {
          coarsePointer: window.matchMedia("(pointer: coarse)").matches,
          reducedMotion: window.matchMedia("(prefers-reduced-motion: reduce)").matches,
          onContextLost: fail,
        });
        await renderer.load(modelAsset.url);
        if (cancelled) return;
        const r = renderer;
        rendererRef.current = r;
        const p = latest.current;
        p.faderValues.forEach((v, i) => r.setFader(i, v));
        r.setPressed(p.pressed);
        r.setLights(p.lights);
        r.setShowHitZones(p.showHitZones);
        r.setLedSource(() => latest.current.sp1Leds.sample());
        viewRef.current = {
          toUserSpace: (x, y) => r.toUserSpace(x, y),
          setFader: (i, v) => r.setFader(i, v),
          setRocker: (d, dragging) => r.setRocker(d, dragging),
        };
        (window as Sp1Window).__sp1View = { point: (c) => r.screenPoint(c) };
        host.dataset["sceneReady"] = "true";
        p.onReady();
      } catch (err) {
        console.warn("[stem tape] 3D surface unavailable, using the 2D surface", err);
        fail();
      }
    })();
    return () => {
      cancelled = true;
      viewRef.current = null;
      rendererRef.current = null;
      delete (window as Sp1Window).__sp1View;
      renderer?.dispose();
    };
  }, []);

  const faderKey = props.faderValues.join(",");
  useEffect(() => {
    const r = rendererRef.current;
    if (!r) return;
    props.faderValues.forEach((v, i) => r.setFader(i, v));
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [faderKey]);
  useEffect(() => rendererRef.current?.setPressed(props.pressed), [props.pressed]);
  useEffect(() => rendererRef.current?.setLights(props.lights), [props.lights]);
  useEffect(() => rendererRef.current?.setShowHitZones(props.showHitZones), [props.showHitZones]);
  useEffect(() => rendererRef.current?.setInspect(props.inspect), [props.inspect]);
  // A new semantic LED frame (mode change) wakes an idle renderer.
  useEffect(() => rendererRef.current?.invalidate(), [props.sp1Leds.frame]);

  const down = (e: React.PointerEvent) => {
    const r = rendererRef.current;
    if (!r || props.inspect) return;
    if (e.pointerType === "mouse" && e.button !== 0) return;
    const control = r.pick(e.clientX, e.clientY);
    if (!control) return;
    owned.current.set(e.pointerId, control);
    props.onControlPointerDown(control, e);
  };
  const move = (e: React.PointerEvent) => {
    const control = owned.current.get(e.pointerId);
    if (control) {
      props.onControlPointerMove(control, e);
      return;
    }
    if (e.pointerType !== "mouse" || props.inspect) return;
    const r = rendererRef.current;
    const host = hostRef.current;
    if (r && host) host.style.cursor = r.pick(e.clientX, e.clientY) ? "pointer" : "";
  };
  const end = (e: React.PointerEvent, cancelled: boolean) => {
    const control = owned.current.get(e.pointerId);
    if (!control) return;
    owned.current.delete(e.pointerId);
    if (cancelled) props.onControlPointerCancel(control, e);
    else props.onControlPointerUp(control, e);
  };

  return (
    <div
      ref={hostRef}
      className="st-stage__gl"
      data-visible={props.visible}
      data-inspect={props.inspect}
      data-testid="sp1-3d"
      role="group"
      aria-label="Unofficial Stem Tape prototype control surface, 3D"
      onPointerDown={down}
      onPointerMove={move}
      onPointerUp={(e) => end(e, false)}
      onPointerCancel={(e) => end(e, true)}
      onContextMenu={(e) => e.preventDefault()}
    />
  );
}
