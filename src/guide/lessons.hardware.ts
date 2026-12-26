/**
 * STEM TAPE hardware (SP-1 firmware) instruction set.
 *
 * Authoritative source: stem-tape-hardware-control-reference.md (build st77) and the st78 song-library documentation for song navigation.
 * Every lesson cites the reference section it was taken from. This dataset is
 * separate from the Web guide (src/guide/lessons.web.ts) and must never borrow
 * Web-only gestures (mute, shuttle speeds, FX banks, tap tempo, song switching).
 */
import {
  ACK_ALL,
  BEAT,
  CHASE,
  DARK4,
  DEMO_BPM,
  GAUGE,
  HW_GUIDE_PLAYBACK_RATE,
  METERS,
  PLAYING_SIDE,
  REVERSE_LEVEL,
  STILL,
  type HwButton,
  type HwTimeline,
  type LedSpec,
} from "@/guide/hardwareTimeline";

export type HwSectionId =
  | "getting-started"
  | "mixing"
  | "tape"
  | "looping"
  | "effects"
  | "scratching"
  | "songs"
  | "device"
  | "transitions";

export const HW_SECTIONS: { id: HwSectionId; n: string; title: string }[] = [
  { id: "getting-started", n: "01", title: "Getting started" },
  { id: "mixing", n: "02", title: "Mixing" },
  { id: "tape", n: "03", title: "Tape manipulation" },
  { id: "looping", n: "04", title: "Looping" },
  { id: "effects", n: "05", title: "Effects" },
  { id: "scratching", n: "06", title: "Scratching & scrubbing" },
  { id: "songs", n: "07", title: "Song management" },
  { id: "device", n: "08", title: "Device management" },
  { id: "transitions", n: "09", title: "Live song transitions & mashups" },
];

export type HwStatus = "validated" | "implemented";

export interface HardwareLesson {
  id: string;
  section: HwSectionId;
  title: string;
  copy: string[];
  gesture: string;
  startState: string;
  /** Controls the gesture uses (for summaries and tests). */
  controls: (HwButton | "rocker" | `fader-${1 | 2 | 3 | 4}`)[];
  timeline?: HwTimeline;
  limitations?: string[];
  /** Section(s) of the hardware control reference. */
  firmwareRef: string;
  firmwareVersion: string;
  status: HwStatus;
}

export const HW_FIRMWARE_BUILD = "st78";
/** Live song transitions shipped in ST84; source: the ST84 release instructions. */
export const HW_TRANSITIONS_BUILD = "st84";

/* ---------- st78 song-navigation LED confirmations (Track row only) ---------- */
/** Exact firmware frames, levels 0…255, from the st78 song-library documentation §8.2. */
export const SONG_LED_FRAMES = {
  next: { ms: 45, frames: [[255, 0, 0, 0], [0, 255, 0, 0], [0, 0, 255, 0], [0, 0, 0, 255]] },
  previous: { ms: 45, frames: [[0, 0, 0, 255], [0, 0, 255, 0], [0, 255, 0, 0], [255, 0, 0, 0]] },
  restart: { ms: 50, frames: [[255, 255, 255, 255], [255, 255, 255, 0], [255, 255, 0, 0], [255, 0, 0, 0]] },
  empty: { ms: 80, frames: [[255, 0, 0, 255], [0, 0, 0, 0], [255, 0, 0, 255]] },
  failed: { ms: 50, frames: [[255, 255, 255, 255], [0, 0, 0, 0], [255, 255, 255, 255], [0, 0, 0, 0], [255, 255, 255, 255]] },
} as const;
export type SongLedEvent = keyof typeof SONG_LED_FRAMES;
/** Extra timeline stretch before the guide's shared playback clock is applied. */
export const SONG_LED_SLOW = 4;
export function songLedDurationMs(e: SongLedEvent, slow = SONG_LED_SLOW): number {
  const f = SONG_LED_FRAMES[e];
  return f.frames.length * f.ms * slow;
}
/** Track-row LedSpecs for one confirmation; each LED ends dark (the row then returns to its prior state). */
export function songLedTrack(e: SongLedEvent, slow = SONG_LED_SLOW): LedSpec[] {
  const f = SONG_LED_FRAMES[e];
  return [0, 1, 2, 3].map((i) => ({
    k: "steps" as const,
    pts: [...f.frames.map((fr, n): [number, number] => [n * f.ms * slow, (fr[i] ?? 0) / 255]), [f.frames.length * f.ms * slow, 0]],
  }));
}
export function songLedTimingNote(events: readonly SongLedEvent[]): string {
  const durations = events.map((event) => `${songLedDurationMs(event, 1) / 1000} s`).join(" and ");
  const plural = events.length > 1;
  return `LED confirmation${plural ? "s" : ""} slowed ${SONG_LED_SLOW / HW_GUIDE_PLAYBACK_RATE}× — on the SP-1 ${plural ? "they take" : "it takes"} ${durations}`;
}

const PLAYING = { track: METERS, side: PLAYING_SIDE };
const STOPPED = { track: DARK4, side: GAUGE };
const FX_TRACK: LedSpec[] = METERS;
const fxLight = (seed: number): LedSpec => ({ k: "meter", seed: seed + 7, floor: 56 / 255 });
const BEAT_MS = 60000 / DEMO_BPM;

/* ------------------------------------------------------------------ */

const L: HardwareLesson[] = [
  /* ---------------- 01 Getting started ---------------- */
  {
    id: "power-on",
    section: "getting-started",
    title: "Power on",
    gesture: "Hold FUNCTION alone · 3 s",
    startState: "Off",
    controls: ["function"],
    copy: [
      "Hold FUNCTION by itself for 3 seconds. Touch nothing else — any other control restarts the count.",
      "The device turns on while you are still holding. All eight lights flash, the side row fades, then the battery gauge appears.",
    ],
    limitations: ["The same press cannot turn the device off again: release FUNCTION once before the 5 s power-off becomes possible."],
    firmwareRef: "§2.1, §14.2",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "validated",
    timeline: {
      duration: 6200,
      initialLeds: { track: DARK4, side: DARK4 },
      steps: [
        { at: 0, caption: "off" },
        { at: 300, press: ["function"], leds: { side: [1, 0, 0, 0] }, caption: "hold FUNCTION — S1 confirms a clean hold" },
        {
          at: 3300,
          leds: {
            track: [0, 1, 2, 3].map(() => ({ k: "seq", pts: [[0, 1], [100, 1], [101, 0]] })),
            side: [0, 1, 2, 3].map(() => ({ k: "seq", pts: [[0, 1], [100, 1], [400, 0]] })),
          },
          caption: "3.0 s — boot sequence",
        },
        { at: 4450, leds: { side: GAUGE }, caption: "battery gauge" },
        { at: 4700, release: ["function"], caption: "release — the device is on" },
      ],
    },
  },
  {
    id: "power-off",
    section: "getting-started",
    title: "Power off",
    gesture: "Hold FUNCTION alone · 5 s",
    startState: "On (FUNCTION released at least once since power-on)",
    controls: ["function"],
    copy: [
      "Hold FUNCTION by itself for 5 seconds. After a moment the side row fills one light at a time as a countdown.",
      "At 5 seconds every light flashes, the side row fades out and the SP-1 turns off when you let go. No loop, effect or scratch can block this.",
    ],
    limitations: ["Pressing any other button, the rocker or moving a fader restarts the count."],
    firmwareRef: "§2.2, §14.2",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "validated",
    timeline: {
      duration: 7000,
      initialLeds: STOPPED,
      steps: [
        { at: 0, caption: "on, stopped" },
        { at: 300, press: ["function"], caption: "hold FUNCTION" },
        { at: 700, leds: { side: [1, 0, 0, 0] }, caption: "countdown" },
        { at: 1550, leds: { side: [1, 1, 0, 0] } },
        { at: 2800, leds: { side: [1, 1, 1, 0] } },
        { at: 4050, leds: { side: [1, 1, 1, 1] } },
        {
          at: 5300,
          leds: {
            track: [0, 1, 2, 3].map(() => ({ k: "seq", pts: [[0, 1], [100, 1], [101, 0]] })),
            side: [0, 1, 2, 3].map(() => ({ k: "seq", pts: [[0, 1], [100, 1], [400, 0]] })),
          },
          caption: "5.0 s — shutdown sequence",
        },
        { at: 5900, release: ["function"], caption: "release — off" },
      ],
    },
  },
  {
    id: "playback",
    section: "getting-started",
    title: "Playback",
    gesture: "Tap PLAY",
    startState: "Song loaded",
    controls: ["play"],
    copy: [
      "Tap PLAY to start. The tape spins up over 350 ms with the pitch rising, like a turntable.",
      "Tap again to stop. It winds down over 600 ms with the pitch falling. At the end of the song playback stops; the next PLAY starts from the beginning.",
    ],
    limitations: ["PLAY acts on release. Holding it past 450 ms while playing starts a loop instead of stopping."],
    firmwareRef: "§3.1, §6.4",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "validated",
    timeline: {
      duration: 5400,
      initialLeds: STOPPED,
      steps: [
        { at: 0, caption: "stopped" },
        { at: 400, press: ["play"], caption: "tap PLAY" },
        { at: 600, release: ["play"], leds: PLAYING, caption: "spin-up 350 ms — meters and beat" },
        { at: 3000, press: ["play"], caption: "tap PLAY" },
        { at: 3200, release: ["play"], caption: "spin-down 600 ms" },
        { at: 3800, leds: STOPPED, caption: "stopped" },
      ],
    },
  },
  {
    id: "leds",
    section: "getting-started",
    title: "Understanding the LEDs",
    gesture: "Eight single-colour lights",
    startState: "Any",
    controls: [],
    copy: [
      "Track row (above Track 1–4): while playing, each light is that stem's audio level — a silent stem is dark. While looping it becomes a chase.",
      "Side row (S1 nearest PLAY, S4 nearest FUNCTION): S4 pulses on every beat while playing. S1 marks a loop. When stopped the side row is the battery gauge: 1–4 lights, the top one blinks while charging, all four solid when full.",
      "Every light is the same colour. Only brightness changes.",
    ],
    limitations: ["Battery thresholds are not calibrated yet, so the gauge is a rough guide and no percentage is given."],
    firmwareRef: "§14.1, §14.3, §14.5",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "validated",
    timeline: {
      duration: 7000,
      initialLeds: PLAYING,
      steps: [
        { at: 0, caption: "playing — track meters, S4 beat" },
        { at: 3200, leds: STOPPED, caption: "stopped — battery gauge" },
        { at: 5000, leds: { side: [1, 1, { k: "blink", on: 500, off: 500 }, 0] }, caption: "charging — top light blinks" },
      ],
    },
  },

  /* ---------------- 02 Mixing ---------------- */
  {
    id: "stem-volume",
    section: "mixing",
    title: "Stem volume",
    gesture: "Move a fader",
    startState: "FUNCTION up",
    controls: ["fader-1", "fader-2", "fader-3", "fader-4"],
    copy: [
      "Each fader sets one stem's volume: Fader 1 Vocals, Fader 2 Drums, Fader 3 Bass, Fader 4 Instrumental.",
      "Top is full volume; there is no boost above it.",
    ],
    limitations: ["With FUNCTION held the faders scratch instead of changing volume (06)."],
    firmwareRef: "§4.2",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "validated",
    timeline: {
      duration: 6400,
      initialFaders: [0.85, 0.85, 0.85, 0.85],
      initialLeds: PLAYING,
      steps: [
        { at: 300, fader: [{ i: 0, to: 0.2, ms: 700 }], caption: "Fader 1 · Vocals" },
        { at: 1000, fader: [{ i: 0, to: 0.85, ms: 500 }] },
        { at: 1700, fader: [{ i: 1, to: 0.2, ms: 700 }], caption: "Fader 2 · Drums" },
        { at: 2400, fader: [{ i: 1, to: 0.85, ms: 500 }] },
        { at: 3100, fader: [{ i: 2, to: 0.2, ms: 700 }], caption: "Fader 3 · Bass" },
        { at: 3800, fader: [{ i: 2, to: 0.85, ms: 500 }] },
        { at: 4500, fader: [{ i: 3, to: 0.2, ms: 700 }], caption: "Fader 4 · Instrumental" },
        { at: 5200, fader: [{ i: 3, to: 0.85, ms: 500 }] },
      ],
    },
  },
  {
    id: "master-volume",
    section: "mixing",
    title: "Master volume",
    gesture: "VOL+ / VOL−",
    startState: "No loop modifier or effect held",
    controls: ["volume-plus", "volume-minus"],
    copy: [
      "Press VOL+ or VOL− to change the overall volume one step at a time (16 steps, about 3 dB each). Hold to repeat.",
    ],
    limitations: [
      "Pressing both together opens FX mode.",
      "With a loop running and PLAY or FUNCTION held, Volume changes the loop length instead.",
    ],
    firmwareRef: "§4.1",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "validated",
    timeline: {
      duration: 4600,
      initialLeds: PLAYING,
      steps: [
        { at: 400, press: ["volume-plus"], caption: "VOL+ · one step" },
        { at: 550, release: ["volume-plus"] },
        { at: 1100, press: ["volume-plus"] },
        { at: 1250, release: ["volume-plus"] },
        { at: 2200, press: ["volume-minus"], caption: "VOL− · one step" },
        { at: 2350, release: ["volume-minus"] },
        { at: 2900, press: ["volume-minus"] },
        { at: 3050, release: ["volume-minus"] },
      ],
    },
  },
  {
    id: "solo",
    section: "mixing",
    title: "Momentary solo",
    gesture: "Hold Track button(s)",
    startState: "FX mode closed, FUNCTION up",
    controls: ["track-1", "track-2", "track-3", "track-4"],
    copy: [
      "Hold one or more Track buttons to hear only those stems. Let go and the full mix returns.",
      "The held buttons' lights go full; the others go dark.",
    ],
    limitations: ["Solo is momentary only. There is no tap-to-mute and no latched solo in this firmware."],
    firmwareRef: "§5",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "validated",
    timeline: {
      duration: 5400,
      initialLeds: PLAYING,
      steps: [
        { at: 500, press: ["track-2"], leds: { track: [0, 1, 0, 0] }, caption: "hold Track 2 — drums only" },
        { at: 2000, release: ["track-2"], leds: { track: METERS }, caption: "release — full mix" },
        { at: 2700, press: ["track-1", "track-3"], leds: { track: [1, 0, 1, 0] }, caption: "hold Track 1 + 3 — vocals and bass" },
        { at: 4300, release: ["track-1", "track-3"], leds: { track: METERS }, caption: "release — full mix" },
      ],
    },
  },

  /* ---------------- 03 Tape manipulation ---------------- */
  {
    id: "pitch",
    section: "tape",
    title: "Pitch and speed",
    gesture: "Rocker click / double-click",
    startState: "FUNCTION up",
    controls: ["rocker"],
    copy: [
      "Click the rocker up or down once to move pitch by half a semitone. The change lands 350 ms after the click.",
      "Double-click in the same direction within 350 ms to move a full semitone.",
      "Pitch and speed move together, like tape. Range −12 to +2.5 semitones.",
    ],
    limitations: ["Holding the rocker does nothing extra — only clicks count.", "FUNCTION + rocker is scratch, not pitch."],
    firmwareRef: "§6.1",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "validated",
    timeline: {
      duration: 6000,
      initialLeds: PLAYING,
      steps: [
        { at: 400, rocker: 1, caption: "single click up" },
        { at: 490, rocker: 0 },
        { at: 750, caption: "+½ semitone (after 350 ms)" },
        { at: 2000, rocker: 1, caption: "double-click up" },
        { at: 2090, rocker: 0 },
        { at: 2220, rocker: 1 },
        { at: 2310, rocker: 0, caption: "+1 semitone" },
        { at: 3800, rocker: -1, caption: "single click down" },
        { at: 3890, rocker: 0 },
        { at: 4150, caption: "−½ semitone" },
      ],
    },
  },
  {
    id: "half-speed",
    section: "tape",
    title: "Half speed",
    gesture: "Hold FUNCTION, tap PLAY",
    startState: "Any",
    controls: ["function", "play"],
    copy: [
      "Hold FUNCTION first, then tap PLAY once. The tape drops to half speed — one octave down.",
      "Repeat to return to normal speed.",
    ],
    limitations: [
      "Order matters: PLAY held first, then FUNCTION, latches a loop instead.",
      "The change lands 450 ms after the tap, so it can be told apart from a double-tap.",
    ],
    firmwareRef: "§6.2",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "implemented",
    timeline: {
      duration: 5600,
      initialLeds: PLAYING,
      steps: [
        { at: 400, press: ["function"], caption: "hold FUNCTION" },
        { at: 700, press: ["play"], caption: "tap PLAY once" },
        { at: 900, release: ["play"] },
        { at: 1150, caption: "half speed" },
        { at: 1700, release: ["function"] },
        { at: 3000, press: ["function"], caption: "again — back to normal" },
        { at: 3300, press: ["play"] },
        { at: 3500, release: ["play"] },
        { at: 4300, release: ["function"] },
      ],
    },
  },
  {
    id: "snap-home",
    section: "tape",
    title: "Reset pitch and speed",
    gesture: "Hold FUNCTION, double-tap PLAY",
    startState: "Any",
    controls: ["function", "play"],
    copy: ["Hold FUNCTION and double-tap PLAY within 450 ms. Pitch returns to 0 and half speed turns off, right on the second tap."],
    firmwareRef: "§6.3",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "implemented",
    timeline: {
      duration: 3600,
      initialLeds: PLAYING,
      steps: [
        { at: 400, press: ["function"], caption: "hold FUNCTION" },
        { at: 700, press: ["play"], caption: "double-tap PLAY" },
        { at: 850, release: ["play"] },
        { at: 1000, press: ["play"], caption: "pitch 0 · normal speed" },
        { at: 1150, release: ["play"] },
        { at: 1700, release: ["function"] },
      ],
    },
  },
  {
    id: "reverse",
    section: "tape",
    title: "Independent reverse",
    gesture: "Hold FUNCTION, double-tap Track",
    startState: "Not in a momentary loop",
    controls: ["function", "track-1", "track-2", "track-3", "track-4"],
    copy: [
      "Keep FUNCTION held and double-tap a Track button. The second release must come within 450 ms of the first.",
      "That stem plays backward from where it is while the others keep going forward. Its light stays on and blinks off on each beat.",
      "Repeat the gesture to turn it off — the stem rejoins in sync.",
    ],
    limitations: [
      "Only one stem can be reversed at a time; reversing another returns the first to forward.",
      "Not reachable inside a momentary loop (FUNCTION latches the loop first).",
      "A reversed stem cannot be stem-scratched.",
    ],
    firmwareRef: "§7",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "validated",
    timeline: {
      duration: 7600,
      initialLeds: PLAYING,
      steps: [
        { at: 400, press: ["function"], caption: "hold FUNCTION" },
        { at: 700, press: ["track-2"], caption: "double-tap Track 2" },
        { at: 850, release: ["track-2"] },
        { at: 1000, press: ["track-2"] },
        {
          at: 1150,
          release: ["track-2"],
          leds: { track: [METERS[0]!, { k: "beat", bpm: DEMO_BPM, invert: true, level: REVERSE_LEVEL }, METERS[2]!, METERS[3]!] },
          caption: "drums play backward",
        },
        { at: 1700, release: ["function"] },
        { at: 4400, press: ["function"], caption: "repeat to rejoin" },
        { at: 4700, press: ["track-2"] },
        { at: 4850, release: ["track-2"] },
        { at: 5000, press: ["track-2"] },
        { at: 5150, release: ["track-2"], leds: { track: METERS }, caption: "drums back in sync" },
        { at: 5700, release: ["function"] },
      ],
    },
  },

  /* ---------------- 04 Looping ---------------- */
  {
    id: "loop-momentary",
    section: "looping",
    title: "Momentary loop",
    gesture: "Hold PLAY ≥ 450 ms",
    startState: "Playing, song has a tempo",
    controls: ["play"],
    copy: [
      "While playing, hold PLAY. At 450 ms the loop engages. It starts from the moment PLAY went down — the playhead does not jump.",
      "Release PLAY to leave the loop. The current pass plays out and the song carries on.",
      "The Track lights chase the loop and S1 pulses with the beat.",
    ],
    limitations: ["Needs a valid song tempo; otherwise nothing happens."],
    firmwareRef: "§8.1, §8.6",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "validated",
    timeline: {
      duration: 5000,
      initialLeds: PLAYING,
      steps: [
        { at: 500, press: ["play"], caption: "hold PLAY" },
        { at: 950, leds: { track: CHASE, side: [BEAT, 0, 0, BEAT] }, caption: "450 ms — looping (no jump)" },
        { at: 3500, release: ["play"], leds: PLAYING, caption: "release — the song continues" },
      ],
    },
  },
  {
    id: "loop-latch",
    section: "looping",
    title: "Latch a loop",
    gesture: "Hold PLAY, then press FUNCTION",
    startState: "Momentary loop running",
    controls: ["play", "function"],
    copy: [
      "While holding PLAY with a loop running, press FUNCTION. Release both — the loop keeps going. S1 turns solid.",
    ],
    limitations: ["FUNCTION first, then PLAY, is half speed — not a latch."],
    firmwareRef: "§8.2, §8.6",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "validated",
    timeline: {
      duration: 5600,
      initialLeds: PLAYING,
      steps: [
        { at: 500, press: ["play"], caption: "1 · hold PLAY" },
        { at: 950, leds: { track: CHASE, side: [BEAT, 0, 0, BEAT] }, caption: "2 · loop engages" },
        { at: 1700, press: ["function"], leds: { side: [1, 0, 0, BEAT] }, caption: "3 · press FUNCTION — latched" },
        { at: 2400, release: ["play"], caption: "4 · release PLAY" },
        { at: 2800, release: ["function"], caption: "5 · release FUNCTION — loop continues" },
      ],
    },
  },
  {
    id: "loop-release",
    section: "looping",
    title: "Release a latched loop",
    gesture: "Tap PLAY",
    startState: "Loop latched",
    controls: ["play"],
    copy: ["Tap PLAY. Looping stops on the press and playback carries on from where it is — no pause, no jump."],
    firmwareRef: "§8.3",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "validated",
    timeline: {
      duration: 4200,
      initialLeds: { track: CHASE, side: [1, 0, 0, BEAT] },
      steps: [
        { at: 0, caption: "loop latched" },
        { at: 1500, press: ["play"], leds: PLAYING, caption: "tap PLAY — the song continues" },
        { at: 1650, release: ["play"] },
      ],
    },
  },
  {
    id: "loop-length",
    section: "looping",
    title: "Change loop length",
    gesture: "PLAY or FUNCTION held + VOL− / VOL+",
    startState: "Loop running",
    controls: ["function", "play", "volume-minus", "volume-plus"],
    copy: [
      "While a loop runs, hold PLAY (momentary) or FUNCTION (latched) and press VOL− to shorten or VOL+ to lengthen.",
      "Lengths: 1/8, 1/4, 1/2 and 1 bar. The loop's start stays fixed; only its end moves.",
    ],
    limitations: ["Stops at 1/8 and 1 bar; it does not wrap around. Master volume does not move for these presses."],
    firmwareRef: "§8.4",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "validated",
    timeline: {
      duration: 4600,
      initialLeds: { track: CHASE, side: [1, 0, 0, BEAT] },
      steps: [
        { at: 0, caption: "latched loop · 1 bar" },
        { at: 500, press: ["function"], caption: "hold FUNCTION" },
        { at: 800, press: ["volume-minus"], caption: "VOL− → 1/2 bar" },
        { at: 950, release: ["volume-minus"] },
        { at: 1500, press: ["volume-minus"], caption: "VOL− → 1/4 bar" },
        { at: 1650, release: ["volume-minus"] },
        { at: 2200, press: ["volume-plus"], caption: "VOL+ → 1/2 bar" },
        { at: 2350, release: ["volume-plus"] },
        { at: 2800, release: ["function"] },
      ],
    },
  },

  /* ---------------- 05 Effects ---------------- */
  {
    id: "fx-mode",
    section: "effects",
    title: "Enter and exit FX mode",
    gesture: "VOL+ and VOL− together",
    startState: "Any",
    controls: ["volume-minus", "volume-plus"],
    copy: [
      "Briefly press VOL+ and VOL− together. The second must land within 120 ms of the first, and both must be released within 600 ms.",
      "All eight lights flash twice to confirm. Do it again to leave FX mode.",
    ],
    limitations: ["Holding both for 2 seconds or more does nothing in this firmware."],
    firmwareRef: "§9.1, §9.8",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "validated",
    timeline: {
      duration: 5200,
      initialLeds: PLAYING,
      steps: [
        { at: 500, press: ["volume-minus", "volume-plus"], caption: "press both" },
        { at: 800, release: ["volume-minus", "volume-plus"], leds: ACK_ALL, caption: "FX mode open" },
        { at: 1080, leds: { track: FX_TRACK, side: PLAYING_SIDE } },
        { at: 3000, press: ["volume-minus", "volume-plus"], caption: "press both again" },
        { at: 3300, release: ["volume-minus", "volume-plus"], leds: ACK_ALL, caption: "FX mode closed" },
        { at: 3580, leds: PLAYING },
      ],
    },
  },
  {
    id: "fx-momentary",
    section: "effects",
    title: "Momentary effects",
    gesture: "FX mode · hold Track",
    startState: "FX mode open",
    controls: ["track-1", "track-2", "track-3", "track-4"],
    copy: [
      "Hold a Track button to engage its effect; release to stop it. Hold several to stack them.",
      "While engaged, that Track light follows what the effect is doing.",
    ],
    limitations: ["In FX mode the Track buttons are effect buttons and never solo."],
    firmwareRef: "§9.3, §9.7",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "validated",
    timeline: {
      duration: 5200,
      initialLeds: PLAYING,
      steps: [
        { at: 0, caption: "FX mode open" },
        { at: 600, press: ["track-1"], leds: { track: [fxLight(0), METERS[1]!, METERS[2]!, METERS[3]!] }, caption: "hold Track 1 · Filter" },
        { at: 2100, release: ["track-1"], leds: { track: METERS } },
        { at: 2700, press: ["track-1", "track-4"], leds: { track: [fxLight(0), METERS[1]!, METERS[2]!, { k: "stutter", periodMs: 125 }] }, caption: "hold Track 1 + 4 · Filter + Stutter" },
        { at: 4300, release: ["track-1", "track-4"], leds: { track: METERS } },
      ],
    },
  },
  {
    id: "fx-latch",
    section: "effects",
    title: "Latch an effect",
    gesture: "FX mode · hold FUNCTION, tap Track once",
    startState: "FX mode open",
    controls: ["function", "track-1", "track-2", "track-3", "track-4"],
    copy: [
      "Hold FUNCTION, tap the effect's Track button once, then release FUNCTION. The effect stays on.",
      "Repeat to turn it off. Latched effects keep playing after you leave FX mode.",
    ],
    limitations: ["A second tap within 450 ms is reverse, not a latch. Holding the button 600 ms selects a target instead."],
    firmwareRef: "§9.4",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "validated",
    timeline: {
      duration: 4600,
      initialLeds: PLAYING,
      steps: [
        { at: 0, caption: "FX mode open" },
        { at: 400, press: ["function"], caption: "hold FUNCTION" },
        { at: 700, press: ["track-2"], caption: "tap Track 2 once · Echo" },
        { at: 850, release: ["track-2"] },
        { at: 1100, release: ["function"], leds: { track: [METERS[0]!, fxLight(1), METERS[2]!, METERS[3]!] }, caption: "release FUNCTION — Echo latched" },
      ],
    },
  },
  {
    id: "fx-intensity",
    section: "effects",
    title: "Adjust effect intensity",
    gesture: "FX mode · hold Track + VOL± ",
    startState: "FX mode open, FUNCTION up",
    controls: ["track-1", "volume-plus", "volume-minus"],
    copy: [
      "Hold the effect's Track button and press VOL+ or VOL−. Hold the Volume button to keep adjusting.",
      "The side row becomes a four-light level bar while you adjust, and stays for 700 ms after.",
    ],
    limitations: ["With a loop owning the Volume buttons, they change the loop length instead."],
    firmwareRef: "§9.5",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "validated",
    timeline: {
      duration: 5600,
      initialLeds: PLAYING,
      steps: [
        { at: 0, caption: "FX mode open" },
        { at: 400, press: ["track-1"], leds: { track: [fxLight(0), METERS[1]!, METERS[2]!, METERS[3]!] }, caption: "hold Track 1 · Filter" },
        { at: 900, press: ["volume-plus"], leds: { side: [1, 1, 0.2, 0] }, caption: "VOL+ · one step" },
        { at: 1050, release: ["volume-plus"] },
        {
          at: 1600,
          press: ["volume-plus"],
          leds: { side: [1, 1, { k: "seq", pts: [[0, 0.4], [600, 1]] }, { k: "seq", pts: [[0, 0], [600, 0], [1300, 1]] }] },
          caption: "hold VOL+ · continuous",
        },
        { at: 2900, release: ["volume-plus"] },
        { at: 3600, leds: { side: PLAYING_SIDE }, caption: "level bar clears after 700 ms" },
        { at: 4000, release: ["track-1"], leds: { track: METERS } },
      ],
    },
  },
  {
    id: "fx-target",
    section: "effects",
    title: "Apply effects to one stem",
    gesture: "FX mode · hold FUNCTION + hold Track 600 ms",
    startState: "FX mode open",
    controls: ["function", "track-1", "track-2", "track-3", "track-4"],
    copy: [
      "Hold FUNCTION and hold a Track button for 600 ms. The whole effect rack moves to that stem; its light flashes twice.",
      "Do the same on the current stem to send the rack back to the full mix — all eight lights flash twice.",
    ],
    firmwareRef: "§9.6, §9.8",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "validated",
    timeline: {
      duration: 5800,
      initialLeds: PLAYING,
      steps: [
        { at: 0, caption: "FX mode open · target: master" },
        { at: 400, press: ["function"], caption: "hold FUNCTION" },
        { at: 700, press: ["track-3"], caption: "hold Track 3" },
        { at: 1300, leds: { track: [0, 0, { k: "ack" }, 0], side: DARK4 }, caption: "600 ms — target: Bass" },
        { at: 1580, leds: PLAYING },
        { at: 1900, release: ["track-3"] },
        { at: 2200, release: ["function"] },
        { at: 3000, press: ["function"], caption: "same gesture on Bass" },
        { at: 3300, press: ["track-3"] },
        { at: 3900, leds: ACK_ALL, caption: "target: master" },
        { at: 4180, leds: PLAYING },
        { at: 4400, release: ["track-3"] },
        { at: 4700, release: ["function"] },
      ],
    },
  },
  {
    id: "fx-cycle",
    section: "effects",
    title: "Cycle through FX targets",
    gesture: "FX mode · hold FUNCTION + VOL±",
    startState: "FX mode open, no loop owning Volume",
    controls: ["function", "volume-plus", "volume-minus"],
    copy: ["Hold FUNCTION and press VOL+ or VOL− to step: Master → Vocals → Drums → Bass → Instrumental → Master.", "This applies only while FX mode is open; with FX mode closed and no loop, FUNCTION + VOL± changes the song."],
    limitations: ["Unavailable while a loop owns the Volume buttons — use the 600 ms Track hold instead."],
    firmwareRef: "§9.6",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "validated",
    timeline: {
      duration: 5000,
      initialLeds: PLAYING,
      steps: [
        { at: 0, caption: "target: master" },
        { at: 400, press: ["function"] },
        { at: 700, press: ["volume-plus"], leds: { track: [{ k: "ack" }, 0, 0, 0], side: DARK4 }, caption: "VOL+ → Vocals" },
        { at: 850, release: ["volume-plus"] },
        { at: 980, leds: PLAYING },
        { at: 1600, press: ["volume-plus"], leds: { track: [0, { k: "ack" }, 0, 0], side: DARK4 }, caption: "VOL+ → Drums" },
        { at: 1750, release: ["volume-plus"] },
        { at: 1880, leds: PLAYING },
        { at: 2500, press: ["volume-minus"], leds: { track: [{ k: "ack" }, 0, 0, 0], side: DARK4 }, caption: "VOL− → Vocals" },
        { at: 2650, release: ["volume-minus"] },
        { at: 2780, leds: PLAYING },
        { at: 3300, release: ["function"] },
      ],
    },
  },
  {
    id: "fx-feedback",
    section: "effects",
    title: "FX feedback",
    gesture: "Lights",
    startState: "Effect latched",
    controls: ["volume-minus", "volume-plus"],
    copy: [
      "With FX mode open, the Track lights show effect activity.",
      "With FX mode closed and effects still on, the middle side lights take over: S2 for tone (Filter, Distortion), S3 for time (Echo, Stutter).",
    ],
    firmwareRef: "§9.7",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "validated",
    timeline: {
      duration: 5200,
      initialLeds: { track: [fxLight(0), METERS[1]!, METERS[2]!, METERS[3]!], side: PLAYING_SIDE },
      steps: [
        { at: 0, caption: "FX open · Filter latched" },
        { at: 1800, press: ["volume-minus", "volume-plus"], caption: "close FX mode" },
        { at: 2050, release: ["volume-minus", "volume-plus"], leds: ACK_ALL },
        { at: 2330, leds: { track: METERS, side: [0, { k: "meter", seed: 9, floor: 72 / 255 }, 0, BEAT] }, caption: "closed · S2 shows the tone effect" },
      ],
    },
  },

  /* ---------------- 06 Scratching & scrubbing ---------------- */
  {
    id: "master-scratch",
    section: "scratching",
    title: "Master scratching",
    gesture: "Hold FUNCTION + rocker",
    startState: "Playing, rocker at rest",
    controls: ["function", "rocker"],
    copy: [
      "While playing, hold FUNCTION and push the rocker up or down. The whole mix moves like a record under your hand.",
      "Alternate directions for scratch strokes. Leave the rocker at rest and the tape stops exactly where it is.",
      "Release FUNCTION and playback carries on from where you left the tape.",
    ],
    limitations: ["If the rocker was already pressed when FUNCTION went down, let it return to rest first."],
    firmwareRef: "§10",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "validated",
    timeline: {
      duration: 5000,
      initialLeds: PLAYING,
      steps: [
        { at: 400, press: ["function"], leds: { side: [0, STILL, STILL, 0] }, caption: "hold FUNCTION — hand on the tape" },
        { at: 700, rocker: 1, leds: { side: [0, 0, 1, 0] }, caption: "push ▲ — forward stroke" },
        { at: 900, rocker: 0, leds: { side: [0, STILL, STILL, 0] } },
        { at: 1050, rocker: -1, leds: { side: [0, 1, 0, 0] }, caption: "pull ▼ — backward stroke" },
        { at: 1250, rocker: 0, leds: { side: [0, STILL, STILL, 0] } },
        { at: 1400, rocker: 1, leds: { side: [0, 0, 1, 0] } },
        { at: 1600, rocker: 0, leds: { side: [0, STILL, STILL, 0] } },
        { at: 1750, rocker: -1, leds: { side: [0, 1, 0, 0] } },
        { at: 1950, rocker: 0, leds: { side: [0, STILL, STILL, 0] }, caption: "rest — tape held still" },
        { at: 2300, release: ["function"], leds: { side: PLAYING_SIDE }, caption: "release — plays on from here" },
      ],
    },
  },
  {
    id: "master-scrub",
    section: "scratching",
    title: "Master scrubbing",
    gesture: "Hold FUNCTION + hold rocker ≥ 750 ms",
    startState: "Master scratch",
    controls: ["function", "rocker"],
    copy: [
      "Hold FUNCTION and keep the rocker pushed one way for at least 750 ms. The tape settles into a steady scrub at up to 1.5×, forward or backward.",
      "Release FUNCTION to resume normal playback from the current position.",
    ],
    limitations: ["Changing direction or letting the rocker rest restarts the 750 ms count. There are no selectable speeds or latched shuttle."],
    firmwareRef: "§11",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "validated",
    timeline: {
      duration: 5000,
      initialLeds: PLAYING,
      steps: [
        { at: 400, press: ["function"], leds: { side: [0, STILL, STILL, 0] }, caption: "hold FUNCTION" },
        { at: 700, rocker: 1, leds: { side: [0, 0, 1, 0] }, caption: "hold ▲" },
        { at: 1450, leds: { side: [0, 0, 1, 1] }, caption: "750 ms — forward scrub 1.5×" },
        { at: 2200, rocker: 0, leds: { side: [0, STILL, STILL, 0] } },
        { at: 2450, rocker: -1, leds: { side: [0, 1, 0, 0] }, caption: "hold ▼" },
        { at: 3200, leds: { side: [1, 1, 0, 0] }, caption: "750 ms — backward scrub" },
        { at: 3900, rocker: 0, leds: { side: [0, STILL, STILL, 0] } },
        { at: 4150, release: ["function"], leds: { side: PLAYING_SIDE }, caption: "release — plays on" },
      ],
    },
  },
  {
    id: "stem-scratch",
    section: "scratching",
    title: "Independent stem scratching",
    gesture: "Hold FUNCTION + move a fader",
    startState: "Playing, stem not reversed",
    controls: ["function", "fader-2"],
    copy: [
      "While playing, hold FUNCTION and move one stem's fader. Up scratches forward, down scratches backward.",
      "Hold the fader still and that stem goes silent and holds its place. The other three keep playing.",
      "Release FUNCTION and the stem rejoins in sync.",
    ],
    limitations: [
      "One stem at a time. A reversed stem cannot be scratched.",
    ],
    firmwareRef: "§12",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "implemented",
    timeline: {
      duration: 5000,
      initialFaders: [0.7, 0.7, 0.7, 0.7],
      initialLeds: PLAYING,
      steps: [
        { at: 400, press: ["function"], caption: "hold FUNCTION" },
        { at: 700, fader: [{ i: 1, to: 0.9, ms: 300 }], ghost: { i: 1, pos: 0.7 }, leds: { track: [METERS[0]!, 1, METERS[2]!, METERS[3]!], side: [0, 0, 1, 0] }, caption: "Fader 2 up — drums forward" },
        { at: 1000, fader: [{ i: 1, to: 0.4, ms: 400 }], leds: { side: [0, 1, 0, 0] }, caption: "down — drums backward" },
        { at: 1400, leds: { track: [METERS[0]!, STILL, METERS[2]!, METERS[3]!], side: [0, STILL, STILL, 0] }, caption: "still — drums silent, held" },
        { at: 1700, fader: [{ i: 1, to: 0.55, ms: 300 }], leds: { track: [METERS[0]!, 1, METERS[2]!, METERS[3]!], side: [0, 0, 1, 0] } },
        { at: 2000, leds: { track: [METERS[0]!, STILL, METERS[2]!, METERS[3]!], side: [0, STILL, STILL, 0] } },
        { at: 2300, release: ["function"], leds: PLAYING, caption: "release — drums rejoin in sync" },
      ],
    },
  },
  {
    id: "volume-pickup",
    section: "scratching",
    title: "Volume pickup",
    gesture: "Move the fader back to its old level",
    startState: "Just finished a stem scratch",
    controls: ["fader-2"],
    copy: [
      "After a stem scratch the stem keeps its old volume (the dashed mark), even though the fader is somewhere else.",
      "Moving the fader does nothing until it reaches or crosses that mark. From then on it controls volume normally.",
    ],
    firmwareRef: "§4.2, §12",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "implemented",
    timeline: {
      duration: 5000,
      initialFaders: [0.7, 0.55, 0.7, 0.7],
      initialLeds: PLAYING,
      steps: [
        { at: 0, ghost: { i: 1, pos: 0.7 }, caption: "volume held at the mark" },
        { at: 600, fader: [{ i: 1, to: 0.4, ms: 600 }], caption: "moving away — no change" },
        { at: 1500, fader: [{ i: 1, to: 0.7, ms: 700 }], caption: "back to the mark…" },
        { at: 2200, ghost: null, caption: "picked up — fader controls volume" },
        { at: 2700, fader: [{ i: 1, to: 0.9, ms: 500 }] },
      ],
    },
  },

  /* ---------------- 07 Song management ---------------- */
  {
    id: "upload",
    section: "songs",
    title: "Load your music",
    gesture: "Companion app over USB",
    startState: "Connected by USB to a computer",
    controls: [],
    copy: [
      "Songs are prepared and sent from the STEM TAPE companion in Chrome or Edge on a computer. Connect the SP-1 with a USB-C data cable, open the companion and follow Connect → Load Stems → Upload.",
      "During a transfer the Track lights blink about three times a second and playback stops. If the upload is interrupted, the previous song stays intact.",
      "Upload time depends on the firmware. The companion shows the measured transfer rate.",
    ],
    limitations: [
      "With st78 the SP-1 holds up to 64 songs in a playlist you arrange in the companion. Switch songs on the device with FUNCTION + VOL+ / VOL− (below).",
    ],
    firmwareRef: "§16.1, §3.2",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "implemented",
    timeline: {
      duration: 4000,
      initialLeds: { track: [0, 1, 2, 3].map(() => ({ k: "blink", on: 160, off: 160 })), side: GAUGE },
      steps: [{ at: 0, caption: "transfer in progress" }],
    },
  },


  {
    id: "next-song",
    section: "songs",
    title: "Next song",
    gesture: "Hold FUNCTION · tap VOL+",
    startState: "Playing or stopped · no loop · FX mode closed",
    controls: ["function", "volume-plus"],
    copy: [
      "Hold FUNCTION and tap VOL+ to go to the next song in the playlist. From the last song it wraps to the first.",
      "While playing, the new song starts from its beginning on the normal tape spin-up. While stopped, it is selected and stays stopped.",
      "One press is one action: a quick tap acts when released, a held press acts after 120 ms, and holding longer does nothing more. Release FUNCTION last.",
    ],
    firmwareRef: "st78 song library §8.1, §8.2",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "implemented",
    timeline: {
      duration: 600 + songLedDurationMs("next") + 1400,
      timingNote: songLedTimingNote(["next"]),
      initialLeds: PLAYING,
      steps: [
        { at: 300, press: ["function"], caption: "hold FUNCTION" },
        { at: 600, press: ["volume-plus"], leds: { track: songLedTrack("next") }, caption: "Next song. From the last song it wraps to the first." },
        { at: 700, release: ["volume-plus"] },
        { at: 600 + songLedDurationMs("next"), leds: { track: METERS }, release: ["function"] },
      ],
    },
  },
  {
    id: "restart-song",
    section: "songs",
    title: "Restart the song",
    gesture: "Hold FUNCTION · tap VOL−",
    startState: "Playing or stopped · no loop · FX mode closed",
    controls: ["function", "volume-minus"],
    copy: [
      "Hold FUNCTION and tap VOL− to restart the current song from its beginning.",
      "After a next, VOL− restarts the new song — it does not go back past it.",
    ],
    firmwareRef: "st78 song library §8.1, §8.2",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "implemented",
    timeline: {
      duration: 600 + songLedDurationMs("restart") + 1400,
      timingNote: songLedTimingNote(["restart"]),
      initialLeds: PLAYING,
      steps: [
        { at: 300, press: ["function"], caption: "hold FUNCTION" },
        { at: 600, press: ["volume-minus"], leds: { track: songLedTrack("restart") }, caption: "Restart — back to the beginning" },
        { at: 700, release: ["volume-minus"] },
        { at: 600 + songLedDurationMs("restart"), leds: { track: METERS }, release: ["function"] },
      ],
    },
  },
  {
    id: "previous-song",
    section: "songs",
    title: "Previous song",
    gesture: "Hold FUNCTION · VOL− · VOL− again within 2 s",
    startState: "Playing or stopped · no loop · FX mode closed",
    controls: ["function", "volume-minus"],
    copy: [
      "Hold FUNCTION and tap VOL− to restart, then tap VOL− again within 2 seconds to go to the previous song. From the first song it wraps to the last.",
      "Each further VOL− inside 2 seconds goes back one more song; the 2-second window starts again each time.",
      "FUNCTION can stay held between presses, or be released and pressed again within the 2 seconds.",
    ],
    firmwareRef: "st78 song library §8.1, §8.2",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "implemented",
    timeline: (() => {
      const r = songLedDurationMs("restart");
      const pv = songLedDurationMs("previous");
      const t1 = 600, t2 = t1 + r + 500, t3 = t2 + pv + 500;
      return {
        duration: t3 + pv + 1500,
        timingNote: `${songLedTimingNote(["restart", "previous"])}; the 2 s window is shown in the captions`,
        initialLeds: PLAYING,
        steps: [
          { at: 300, press: ["function"], caption: "hold FUNCTION" },
          { at: t1, press: ["volume-minus"], leds: { track: songLedTrack("restart") }, caption: "VOL− · restart · 2 s window opens" },
          { at: t1 + 100, release: ["volume-minus"] },
          { at: t1 + r, leds: { track: METERS }, caption: "2 s window ▮▮▮▯ — press again to go back" },
          { at: t2, press: ["volume-minus"], leds: { track: songLedTrack("previous") }, caption: "VOL− again · previous song · window restarts" },
          { at: t2 + 100, release: ["volume-minus"] },
          { at: t2 + pv, leds: { track: METERS }, caption: "2 s window ▮▮▯▯" },
          { at: t3, press: ["volume-minus"], leds: { track: songLedTrack("previous") }, caption: "third VOL− · back one more" },
          { at: t3 + 100, release: ["volume-minus"] },
          { at: t3 + pv, leds: { track: METERS }, release: ["function"], caption: "release FUNCTION last" },
        ],
      } satisfies HwTimeline;
    })(),
  },
  {
    id: "song-change-keeps",
    section: "songs",
    title: "What a song change keeps",
    gesture: "Next · previous · restart",
    startState: "Any song change",
    controls: [],
    copy: [
      "Kept: play/stop state, master and stem volumes, latched effects and their settings, the FX target, brightness.",
      "Reset: loop, reverse, any scratch, and the sound inside the effects (echo tail, stutter).",
      "Pitch and half speed reset on next and previous, and are kept on restart.",
      "At the end of a song playback stops; it does not advance by itself. The selected song is remembered when the SP-1 is switched off.",
    ],
    firmwareRef: "st78 song library §8.1",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "implemented",
  },
  {
    id: "function-volume-ownership",
    section: "songs",
    title: "Who owns FUNCTION + Volume",
    gesture: "Hold FUNCTION + VOL± · depends on what is active",
    startState: "Any",
    controls: ["function", "volume-plus", "volume-minus"],
    copy: [
      "Loop active → FUNCTION + VOL± resizes the loop.",
      "FX mode open → FUNCTION + VOL± steps the FX target.",
      "Otherwise → FUNCTION + VOL± is song navigation. A latched effect with FX mode closed does not block it.",
      "Song navigation does not affect the 5-second FUNCTION power-off: pressing Volume pauses that countdown, and FUNCTION held alone still powers off.",
    ],
    firmwareRef: "st78 song library §8.1, §8.3",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "implemented",
  },
  {
    id: "song-led-confirmations",
    section: "songs",
    title: "Song lights: empty, failed, loading",
    gesture: "Shown on the Track lights after a song change",
    startState: "Song navigation",
    controls: [],
    copy: [
      "Empty playlist: Track 1 and Track 4 flash twice. Failed to load: all four flash three times. Loading: Track 2 and 3 glow dimly, only if a load takes longer than the confirmation.",
      "Only the Track lights change; the side lights keep showing the beat while playing or the battery gauge while stopped.",
    ],
    firmwareRef: "st78 song library §8.2",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "implemented",
    timeline: (() => {
      const e = songLedDurationMs("empty");
      const f = songLedDurationMs("failed");
      const t2 = 400 + e + 700;
      const t3 = t2 + f + 700;
      return {
        duration: t3 + 2000,
        timingNote: songLedTimingNote(["empty", "failed"]),
        initialLeds: STOPPED,
        steps: [
          { at: 400, leds: { track: songLedTrack("empty") }, caption: "empty playlist" },
          { at: t2, leds: { track: songLedTrack("failed") }, caption: "failed to load" },
          { at: t3, leds: { track: [0, 110 / 255, 110 / 255, 0] }, caption: "loading (only if it outlasts the confirmation)" },
        ],
      } satisfies HwTimeline;
    })(),
  },

  /* ---------------- 08 Device management ---------------- */
  {
    id: "brightness",
    section: "device",
    title: "LED brightness",
    gesture: "Hold FUNCTION + PLAY · 5 s",
    startState: "Any",
    controls: ["function", "play"],
    copy: ["Hold FUNCTION and PLAY together for 5 seconds to switch between full and dim lights. The choice is saved."],
    firmwareRef: "§14.4",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "implemented",
    timeline: {
      duration: 7200,
      initialLeds: { track: DARK4, side: GAUGE },
      steps: [
        { at: 300, press: ["function"], caption: "hold FUNCTION + PLAY" },
        { at: 340, press: ["play"] },
        { at: 5340, leds: { side: [0.4, 0.4, 0, 0] }, caption: "5 s — dim" },
        { at: 5800, release: ["play", "function"] },
      ],
    },
  },
  {
    id: "auto-off",
    section: "device",
    title: "Automatic power-off",
    gesture: "Stopped and untouched for 5 minutes",
    startState: "Stopped",
    controls: [],
    copy: ["The SP-1 turns itself off after 5 minutes stopped with nothing touched. A song that is playing never counts as idle."],
    firmwareRef: "§2.3",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "implemented",
    timeline: {
      duration: 4200,
      timingNote: "5 minutes shown compressed",
      initialLeds: STOPPED,
      steps: [
        { at: 0, caption: "stopped, idle" },
        {
          at: 2200,
          leds: {
            track: [0, 1, 2, 3].map(() => ({ k: "seq", pts: [[0, 1], [100, 1], [101, 0]] })),
            side: [0, 1, 2, 3].map(() => ({ k: "seq", pts: [[0, 1], [100, 1], [400, 0]] })),
          },
          caption: "5:00 — power off",
        },
      ],
    },
  },
  {
    id: "firmware-update",
    section: "device",
    title: "Firmware updates",
    gesture: "Download · flash with Firmware Utility",
    startState: "Computer with Chrome or Edge",
    controls: [],
    copy: ["Download the latest approved firmware at the top of this page and install it through solderless.engineering, exactly as in Install STEM TAPE."],
    firmwareRef: "—",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "implemented",
  },
  {
    id: "recovery",
    section: "device",
    title: "Firmware recovery",
    gesture: "Device off · hold Track 1 + Track 4 · plug in USB",
    startState: "Off",
    controls: ["track-1", "track-4"],
    copy: [
      "With the SP-1 off, hold Track 1 and Track 4 and plug in the USB cable. One Track light comes on: the device is in bootloader mode and can be flashed again.",
      "This check runs before STEM TAPE starts, so it works even if the firmware will not boot.",
    ],
    limitations: ["While STEM TAPE is running, Track 1 + Track 4 is an ordinary two-stem solo."],
    firmwareRef: "§16.2",
    firmwareVersion: HW_FIRMWARE_BUILD,
    status: "implemented",
    timeline: {
      duration: 4000,
      initialLeds: { track: DARK4, side: DARK4 },
      steps: [
        { at: 0, caption: "off" },
        { at: 500, press: ["track-1", "track-4"], caption: "hold Track 1 + 4" },
        { at: 1500, caption: "plug in USB — one Track light: bootloader" },
        { at: 3200, release: ["track-1", "track-4"] },
      ],
    },
  },
  /* ---------------- 09 Live song transitions & mashups ---------------- */
  {
    id: "transition-arm",
    section: "transitions",
    title: "Arm a transition",
    gesture: "Hold VOL+ ~1 s, then hold FUNCTION until the Track lights cycle",
    startState: "Playing",
    controls: ["volume-plus", "function"],
    copy: [
      "Press and hold VOLUME UP for approximately one second.",
      "While continuing to hold VOLUME UP, press and hold FUNCTION until the track LEDs cycle.",
      "Release both buttons.",
      "STEM TAPE automatically matches the tempo of the incoming song to the currently playing song.",
    ],
    firmwareRef: "ST84 · Arm a transition",
    firmwareVersion: HW_TRANSITIONS_BUILD,
    status: "implemented",
    timeline: {
      duration: 5200,
      initialLeds: PLAYING,
      steps: [
        { at: 400, press: ["volume-plus"], caption: "1 · hold VOL+" },
        { at: 1400, press: ["function"], caption: "2 · keep holding VOL+, hold FUNCTION" },
        { at: 2000, leds: { track: CHASE }, caption: "track lights cycle — transition armed" },
        { at: 3200, release: ["volume-plus", "function"], leds: PLAYING, caption: "3 · release both — tempo matched" },
      ],
    },
  },
  {
    id: "transition-perform",
    section: "transitions",
    title: "Perform a transition",
    gesture: "Hold rocker UP / DOWN, release to settle",
    startState: "Transition armed",
    controls: ["rocker"],
    copy: [
      "Hold the rocker UP to progressively introduce stems from the incoming song.",
      "Hold the rocker DOWN to progressively restore stems from the outgoing song.",
      "Release the rocker to settle into a stable mashup.",
      "Stems transition in the following order: drums, bass, instruments and vocals.",
    ],
    firmwareRef: "ST84 · Perform a transition",
    firmwareVersion: HW_TRANSITIONS_BUILD,
    status: "implemented",
    timeline: {
      duration: 6000,
      initialLeds: PLAYING,
      steps: [
        { at: 400, rocker: 1, caption: "hold UP — drums, then bass come in" },
        { at: 2400, rocker: 0, caption: "release — stable mashup" },
        { at: 3400, rocker: -1, caption: "hold DOWN — outgoing stems return" },
        { at: 4600, rocker: 0, caption: "release — settle" },
      ],
    },
  },
  {
    id: "transition-mashup",
    section: "transitions",
    title: "Perform a live mashup",
    gesture: "Release the rocker mid-transition",
    startState: "Transition in progress",
    controls: ["rocker"],
    copy: [
      "Release the rocker before completing the transition to perform with stems from both songs simultaneously. Individual volume control, scratching, reversal, looping and live effects remain available.",
    ],
    firmwareRef: "ST84 · Perform a live mashup",
    firmwareVersion: HW_TRANSITIONS_BUILD,
    status: "implemented",
    timeline: {
      duration: 4000,
      initialLeds: PLAYING,
      steps: [
        { at: 400, rocker: 1, caption: "hold UP" },
        { at: 1600, rocker: 0, caption: "release early — both songs play together" },
      ],
    },
  },
  {
    id: "transition-complete",
    section: "transitions",
    title: "Complete a transition",
    gesture: "Hold rocker UP until all four stems have moved",
    startState: "Transition armed or in progress",
    controls: ["rocker"],
    copy: [
      "Hold the rocker UP until all four stems have transitioned to the incoming song. The incoming song retains its matched tempo, which can then be adjusted using the standard pitch controls.",
    ],
    firmwareRef: "ST84 · Complete a transition",
    firmwareVersion: HW_TRANSITIONS_BUILD,
    status: "implemented",
    timeline: {
      duration: 5600,
      initialLeds: PLAYING,
      steps: [
        { at: 400, rocker: 1, caption: "hold UP — drums" },
        { at: 1400, caption: "bass" },
        { at: 2400, caption: "instruments" },
        { at: 3400, caption: "vocals — transition complete" },
        { at: 4000, rocker: 0, caption: "release — incoming song at matched tempo" },
      ],
    },
  },
  {
    id: "transition-cancel",
    section: "transitions",
    title: "Cancel a transition",
    gesture: "Hold VOL− ~1 s, then hold FUNCTION",
    startState: "Transition armed or in progress",
    controls: ["volume-minus", "function"],
    copy: [
      "Press and hold VOLUME DOWN for approximately one second.",
      "While continuing to hold VOLUME DOWN, press and hold FUNCTION to initiate cancellation.",
      "Release both buttons.",
      "STEM TAPE progressively restores the original song.",
    ],
    firmwareRef: "ST84 · Cancel a transition",
    firmwareVersion: HW_TRANSITIONS_BUILD,
    status: "implemented",
    timeline: {
      duration: 4800,
      initialLeds: PLAYING,
      steps: [
        { at: 400, press: ["volume-minus"], caption: "1 · hold VOL−" },
        { at: 1400, press: ["function"], caption: "2 · keep holding VOL−, hold FUNCTION — cancelling" },
        { at: 2800, release: ["volume-minus", "function"], caption: "3 · release both — original song restored" },
      ],
    },
  },
];

export const HARDWARE_LESSONS: readonly HardwareLesson[] = L;

/** The four effects, from ref §9.2. */
export const HW_EFFECTS = [
  { track: 1, name: "Filter", copy: "Sweep the low-pass filter to shape the tone of your music." },
  { track: 2, name: "Echo", copy: "Create rhythmic repetitions and trailing echoes." },
  { track: 3, name: "Distortion", copy: "Introduce saturation and harmonic character." },
  { track: 4, name: "Stutter", copy: "Retrigger fragments of audio rhythmically." },
] as const;

export function lessonsFor(section: HwSectionId): HardwareLesson[] {
  return L.filter((l) => l.section === section);
}

export { BEAT_MS };
