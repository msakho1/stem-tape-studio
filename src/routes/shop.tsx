import { createFileRoute, Link } from "@tanstack/react-router";
import stemTapeLogo from "@/assets/stemtape-logo.png.asset.json";
import { useState } from "react";
import hero from "@/assets/sp1-hero-grey.png.asset.json";
import whiteSide from "@/assets/sp1-white-side.png.asset.json";
import { SupportButton } from "@/components/SupportButton";

const GALLERY = [
  { url: hero.url, alt: "Teenage Engineering SP-1 with Stem Tape — front view on grey" },
  { url: whiteSide.url, alt: "SP-1 side view" },
];


export const Route = createFileRoute("/shop")({
  component: ShopPage,
  head: () => ({
    meta: [
      { title: "Stem Tape for SP-1 — Shop" },
      {
        name: "description",
        content:
          "Stem Tape for SP-1: a free four-track tape looper for the browser. Built for performance, designed like hardware, running in real time on your device.",
      },
      { property: "og:title", content: "Stem Tape for SP-1 — Shop" },
      {
        property: "og:description",
        content:
          "A four-track tape looper for the browser. Built for performance. Designed like hardware. Runs in real time.",
      },
      { property: "og:type", content: "product" },
      { name: "twitter:card", content: "summary_large_image" },
    ],
  }),
});

const SECTIONS: { id: string; label: string; body: string[] }[] = [
  {
    id: "details",
    label: "product description",
    body: [
      "Teenage Engineering SP-1 — Powered by STEM TAPE.",
      "A standalone four-track stereo performance instrument with the latest STEM TAPE firmware preinstalled, configured and ready to play.",
      "STEM TAPE expands the capabilities of the original SP-1, introducing independent stem scratching, reverse playback, beat-synchronized looping, varispeed playback, real-time effects and a multi-song library — all controlled directly through the original physical interface.",
      "All audio processing runs natively on the device without hardware modifications or external processing.",
      "Prepare, transfer and manage your music through the free STEM TAPE companion app. Once loaded, the instrument operates entirely independently of a computer.",
      "Every unit is a genuine Teenage Engineering SP-1, individually configured and tested before shipping.",
    ],
  },
  {
    id: "features",
    label: "features",
    body: [
      "4-TRACK STEREO STEM PLAYBACK — Play four synchronized stereo stems at 48 kHz, 16-bit audio quality, with independent control over each track.",
      "PHYSICAL STEM CONTROL — Four physical faders provide immediate, hands-on control over vocals, drums, bass, instruments, or any combination of separated audio.",
      "INDEPENDENT TRACK SOLO — Instantly isolate individual stems without interrupting playback or losing synchronization.",
      "MASTER SCRATCHING — Manipulate the entire mix with expressive, bidirectional, vinyl-inspired scratching directly from the hardware.",
      "INDEPENDENT STEM SCRATCHING — Scratch individual stems using the physical faders while the remaining tracks continue playing uninterrupted. Release to seamlessly rejoin the mix.",
      "INDEPENDENT REVERSE PLAYBACK — Reverse individual stems in real time while the remaining tracks continue playing forward.",
      "BEAT-SYNCHRONIZED LOOPING — Create momentary or sustained loops with adjustable lengths from 1/8 to one bar. Resize loops during playback without interrupting the performance.",
      "VARISPEED PLAYBACK — Manipulate pitch and playback speed together for tape-inspired performance, with incremental semitone adjustments and instant half-speed playback.",
      "FAST FORWARD & REWIND — Shuttle through songs in either direction directly from the hardware.",
      "REAL-TIME EFFECTS RACK — Four built-in effects: low-pass filter, echo, distortion and stutter. Apply effects momentarily or latch them for sustained processing.",
      "INDEPENDENT FX ROUTING — Apply the effects rack to the entire mix or isolate processing to an individual stem.",
      "LIVE FX INTENSITY CONTROL — Increase or decrease effect intensity in real time, with support for multiple simultaneous effects.",
      "DYNAMIC LED FEEDBACK — Responsive LED animations communicate stem activity, loop progression, effect engagement, scratching direction and performance states.",
      "MULTI-SONG LIBRARY — Approximately 3.8 GB of onboard storage provides capacity for up to 82 minutes of four-stem stereo audio, with direct song navigation, restart and playback controls.",
      "STANDALONE PERFORMANCE — All audio processing takes place directly on the SP-1. No computer, internet connection, external DSP or additional hardware is required during performance.",
      "STEM TAPE COMPANION APP — Prepare, organize, upload, reorder, replace and manage your song library through a dedicated browser-based companion with high-speed USB transfer and verified audio integrity.",
      "READY OUT OF THE BOX — STEM TAPE comes preinstalled and configured. Every device is individually tested before shipping.",
    ],
  },
  {
    id: "support",
    label: "support the project",
    body: [
      "STEM TAPE firmware is independently developed and freely available to everyone. You do not need to purchase an SP-1 through this website to use STEM TAPE.",
      "While the SP-1 is available through other retailers, purchasing directly from this website supports the independent developer and helps fund the continued development of STEM TAPE.",
    ],
  },
];

function ShopPage() {
  const [open, setOpen] = useState<string | null>(null);
  const [shot, setShot] = useState(0);
  const current = GALLERY[shot] ?? GALLERY[0]!;


  return (
    <div className="min-h-screen">
      {/* ---------- site header ---------- */}
      <header className="border-b border-[var(--bench-line)]">
        <div className="flex items-start justify-between gap-4 px-4 pt-3 md:px-8">
          <p className="font-mono text-[9px] uppercase tracking-[0.24em] text-[var(--ink-faint)] md:text-[10px]">
            unofficial · independent r&amp;d · not affiliated with teenage engineering
          </p>
          <SupportButton />
        </div>
        <div className="flex flex-wrap items-center gap-x-8 gap-y-3 px-4 pb-3 pt-2 md:px-8 md:pb-4">
          <Link to="/" className="flex items-center gap-3">
            <img src={stemTapeLogo.url} alt="Stem Tape logo" width={120} height={120} className="h-16 w-16 object-contain md:h-[120px] md:w-[120px]" />
            <div>
              <p className="font-mono text-xl tracking-tight text-[var(--ink)]">Stem Tape</p>
              <p className="font-mono text-[11px] text-[var(--ink-dim)]">shop · sp-1 interface</p>
            </div>
          </Link>
          <nav className="ml-auto flex items-center gap-6" aria-label="Site">
            <span className="st-tab" data-on>
              buy an sp-1
            </span>
            <Link to="/device" className="st-tab">
              uploader
            </Link>
            <Link to="/firmware" className="st-tab">
              firmware
            </Link>
            <Link to="/about" className="st-tab">
              about
            </Link>
          </nav>
        </div>
      </header>

      {/* breadcrumb */}
      <div className="flex items-center justify-between gap-4 px-4 pb-6 pt-4 md:px-8">
        <p className="font-mono text-[10px] uppercase tracking-[0.22em] text-[var(--ink-dim)]">
          shop <span className="text-[var(--ink-faint)]">/</span> sp-1 interface{" "}
          <span className="text-[var(--ink-faint)]">/</span>{" "}
          <span className="text-[var(--ink)]">stem tape</span>
        </p>
        <Link to="/firmware" className="st-link font-mono text-[10px] uppercase tracking-[0.18em]">
          ← home
        </Link>
      </div>

      <main className="mx-auto w-full max-w-[820px] px-4 pb-20 md:px-8">
        {/* product photo slideshow */}
        <figure className="relative flex flex-col items-center">
          <img
            src={current.url}
            alt={current.alt}
            className="relative z-10 w-full max-w-[560px] select-none"
            draggable={false}
          />
          <div className="z-10 mt-4 flex items-center gap-2">
            {GALLERY.map((g, i) => (
              <button
                key={g.url}
                type="button"
                aria-label={`View photo ${i + 1}`}
                aria-current={i === shot}
                onClick={() => setShot(i)}
                className={`h-1.5 w-1.5 rounded-full transition-opacity ${
                  i === shot ? "bg-[var(--ink)]" : "bg-[var(--ink-faint)] opacity-60"
                }`}
              />
            ))}
          </div>
          <div className="z-10 mt-4 flex flex-wrap items-center justify-center gap-2">
            {GALLERY.map((g, i) => (
              <button
                key={g.url}
                type="button"
                onClick={() => setShot(i)}
                className={`h-16 w-16 border p-1 transition-colors ${
                  i === shot ? "border-[var(--ink)]" : "border-[var(--bench-line)]"
                }`}
              >
                <img src={g.url} alt="" className="h-full w-full object-contain" draggable={false} />
              </button>
            ))}
          </div>
        </figure>



        {/* title block */}
        <h1 className="mt-10 font-mono text-[26px] uppercase tracking-[0.06em] text-[var(--ink)] md:text-[32px]">
          Stem Tape for SP-1
        </h1>
        <p className="mt-2 font-mono text-[15px] text-[var(--ink)] underline underline-offset-4">$175</p>

        <p className="mt-5 max-w-md font-mono text-[12px] leading-[1.9] text-[var(--ink-dim)]">
          Teenage Engineering SP-1, fully loaded with Stem Tape.
          <br />
          Installed, configured and individually tested.
          <br />
          No setup — take it out of the box and play.
        </p>

        {/* actions */}
        <Link
          to="/checkout"
          className="mt-7 block w-full bg-[var(--ink)] px-4 py-4 text-center font-mono text-[11px] uppercase tracking-[0.22em] text-[var(--bench)] transition-opacity hover:opacity-90"
        >
          buy an sp-1
        </Link>

        {/* accordions */}
        <div className="mt-8 border-t border-[var(--bench-line)]">
          {SECTIONS.map((s) => {
            const on = open === s.id;
            return (
              <div key={s.id} className="border-b border-[var(--bench-line)]">
                <button
                  type="button"
                  aria-expanded={on}
                  onClick={() => setOpen(on ? null : s.id)}
                  className="flex w-full items-center justify-between gap-4 py-4 font-mono text-[11px] uppercase tracking-[0.18em] text-[var(--ink)]"
                >
                  {s.label}
                  <span aria-hidden className="text-[var(--ink-dim)]">
                    {on ? "⌄" : "›"}
                  </span>
                </button>
                {on && (
                  <div className="-mt-1 grid gap-3 pb-4">
                    {s.body.map((para) => (
                      <p
                        key={para}
                        className="font-mono text-[11px] leading-relaxed text-[var(--ink-dim)]"
                      >
                        {para}
                      </p>
                    ))}
                  </div>
                )}
              </div>
            );
          })}
        </div>

        <p className="mt-10 text-center font-mono text-[9px] uppercase tracking-[0.2em] text-[var(--ink-faint)]">
          unofficial · independent r&amp;d · not affiliated with teenage engineering
        </p>
      </main>
    </div>
  );
}
