import { MODEL_STEMS } from "./models";

/** Reject broken provider outputs, without imposing a song-length or silence limit. */
export function validStems(stems: Record<string, Float32Array[]>, frames: number): boolean {
  return MODEL_STEMS.every(name => {
    const channels = stems[name];
    return channels?.length === 2 && channels.every(c => c.length === frames && c.every(Number.isFinite));
  });
}