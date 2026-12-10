/**
 * Permanent STEM TAPE product features. Independent of FIRMWARE_RELEASES notes:
 * a new release never edits this list.
 */
export const PRODUCT_FEATURES: readonly { title: string; body: string }[] = [
  { title: "Independent Stem Control", body: "Four-track stereo playback with independent volume, solo and reverse control." },
  {
    title: "Live Transitions & Mashups",
    body: "Automatic tempo matching and progressive stem transitions between songs. Perform with stems from two separate recordings simultaneously.",
  },
  {
    title: "Scratching & Tape Manipulation",
    body: "Master and independent stem scratching, varispeed, half-speed playback and bidirectional shuttle.",
  },
  { title: "Beat-Synchronized Looping", body: "Momentary and latched looping with adjustable lengths from an eighth note to one bar." },
  {
    title: "Live Effects",
    body: "Real-time filter, echo, distortion and stutter with adjustable intensity and master or independent stem routing.",
  },
  {
    title: "Multi-Song Library",
    body: "Approximately 3.8 GB of storage, up to 85 minutes of uncompressed four-stem stereo audio, optimized USB uploads at approximately 300 KB/s and browser-based song preparation and library management.",
  },
];
export const PRODUCT_FEATURES_CLOSING = "All running natively on the original SP-1 hardware. No hardware modifications required.";
