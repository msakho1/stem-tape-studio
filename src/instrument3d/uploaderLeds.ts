import { SP1_CONNECT_GREETING_LAP_MS, SP1_CONNECT_GREETING_MS } from "@/machine/surface";

/** Display-only inputs. No transport, storage or device command references. */
export interface UploaderVisualState {
  connected: boolean;
  busy: boolean;
  /** Confirmed transfer fraction; null when the uploader exposes no fraction. */
  fraction: number | null;
}

/** Same track greeting and 400ms-on/200ms-off pulse as Sp1ConnectLeds. */
export function uploaderLedLevels(state: UploaderVisualState, elapsed: number): number[] {
  if (!state.connected) return Array<number>(8).fill(0);
  const greeting = elapsed < SP1_CONNECT_GREETING_MS;
  const chase = Math.floor(elapsed / (SP1_CONNECT_GREETING_LAP_MS / 4)) % 4;
  const on = (elapsed - SP1_CONNECT_GREETING_MS) % 600 < 400;
  const tracks = Array.from({ length: 4 }, (_, i) => greeting ? Number(i === chase) : Number(on));
  // Side LEDs visualize the existing confirmed progress, not predicted firmware
  // LED behaviour. Library operations expose busy only, so never invent a %.
  const fraction = Math.max(0, Math.min(1, state.fraction ?? 0));
  const sides = Array.from({ length: 4 }, (_, i) =>
    state.busy && state.fraction !== null ? Math.max(0, Math.min(1, fraction * 4 - i)) : 0,
  );
  return [...tracks, ...sides];
}

/** LED redraws are bounded independently of USB ACK/progress frequency. */
export function uploaderVisualInterval(busy: boolean): number {
  return busy ? 200 : 100;
}