/**
 * What useDeviceSurface needs from whichever surface is on screen. The SVG
 * surface is the default (the hook talks to its elements directly); a mounted
 * 3D surface registers one of these and takes over the same three jobs.
 */
export interface SurfaceView {
  /** Screen point → the SVG surface's user space (see instrument3d/modelMap). */
  toUserSpace(clientX: number, clientY: number): { x: number; y: number } | null;
  /** Move a fader cap immediately, without a React render. */
  setFader(index: number, value: number): void;
  /** Rocker follows a scratch drag (-1..1), or returns to rest. */
  setRocker(displacement: number, dragging: boolean): void;
}
