import { useEffect, useState, useSyncExternalStore } from "react";
import { Link } from "@tanstack/react-router";
import { HowToGetStemsContent } from "@/guide/HowToGetStems";
import { LessonDrawer } from "@/components/LessonDrawer";
import { HardwareIllustration3D } from "@/instrument3d/TutorialIllustrations";
import { HW_GUIDE_PLAYBACK_RATE } from "@/guide/hardwareTimeline";
import { currentRelease, formatBytes } from "@/firmware/release";
import {
  HARDWARE_LESSONS,
  HW_EFFECTS,
  HW_SECTIONS,
  lessonsFor,
  type HardwareLesson,
} from "@/guide/lessons.hardware";
import {
  collapseAllLessons,
  lessonIdFromHash,
  openAllLessons,
  toggleLesson,
  type OpenLessons,
} from "@/guide/lessonCollapse";
import {
  SP1_TAPE_LOOPER_ATTRIBUTION,
  SP1_MODEL_ATTRIBUTION,
  SP1_TAPE_LOOPER_LICENSE,
  SP1_TAPE_LOOPER_REPO_URL,
} from "@/guide/thirdPartyLicenses";

import { lastMeasuredRate, subscribeMeasuredRate } from "@/sp1/library/stream";

const UTILITY_URL = "https://solderless.engineering";

function SectionTitle({ id, kicker, title }: { id?: string; kicker: string; title: string }) {
  return (
    <div id={id} className="scroll-mt-24">
      <p className="st-section__title">{kicker}</p>
      <h2 className="font-mono text-[20px] leading-tight tracking-tight text-[var(--ink)] md:text-[24px]">{title}</h2>
    </div>
  );
}

/* ---------------- 1–4: download + release info ---------------- */
export function FirmwareDownload() {
  const rel = currentRelease();
  const rows: [string, string][] = [
    ["Firmware version", rel?.version ?? "—"],
    ["Release date", rel?.releaseDate ?? "—"],
    ["File size", rel ? formatBytes(rel.archive.sizeBytes) : "—"],
    ["Compatible device", "SP-1"],
  ];
  return (
    <section className="st-section w-full" aria-labelledby="fw-title">
      <p className="st-section__title">sp-1 firmware</p>
      <h1 id="fw-title" className="font-mono text-[26px] leading-[1.2] tracking-tight text-[var(--ink)] md:text-[34px]">
        STEM TAPE. A DJ Deck In Your Pocket
      </h1>
      <div className="mt-4 grid max-w-[62ch] gap-3 font-mono text-[12.5px] leading-[1.85] text-[var(--ink-dim)]">
        <p className="m-0">
          STEM TAPE reimagines the SP-1 as a standalone, pocket-sized DJ deck. Independent stem scratching, reversal,
          beat-synchronized looping and live effects run natively on the original hardware, with no hardware modifications.
        </p>
        <p className="m-0">
          Designed around the SP-1’s limited physical controls, STEM TAPE prioritizes playability with minimal mode switching,
          uninterrupted playback, fast USB uploads and an extensive song library.
        </p>
      </div>
      <p className="mt-4 max-w-[62ch] font-mono text-[12.5px] leading-[1.85] text-[var(--ink-dim)]">
        Transform your SP-1 into a four-stem performance instrument. Deconstruct, remix, loop, reverse, pitch-shift,
        scratch and apply effects to individual elements of a song in real time — all on the original hardware, without
        hardware modifications.
      </p>
      <div className="mt-6 flex flex-wrap items-center gap-3">
        {rel ? (
          <a className="st-btn st-btn--primary" href={rel.archive.url} download={rel.archive.fileName} data-testid="fw-download">
            Download Free Firmware (.ZIP)
          </a>
        ) : (
          <button type="button" className="st-btn st-btn--primary" disabled data-testid="fw-download" aria-describedby="fw-status">
            Download Free Firmware (.ZIP)
          </button>
        )}
        {!rel && (
          <span id="fw-status" className="font-mono text-[11px] uppercase tracking-[0.16em] text-[var(--signal)]">
            no approved release yet
          </span>
        )}
      </div>
      <p className="mt-3 font-mono text-[11px] leading-[1.7] text-[var(--ink-faint)]">
        Free to download. Open-source repository coming soon.
      </p>
      <dl className="mt-6 grid grid-cols-[minmax(0,auto)_minmax(0,1fr)] gap-x-6 gap-y-2 border-t border-[var(--bench-line)] pt-4 font-mono text-[11px]">
        {rows.map(([k, v]) => (
          <div key={k} className="contents">
            <dt className="uppercase tracking-[0.12em] text-[var(--ink-faint)]">{k}</dt>
            <dd className="m-0 min-w-0 break-all text-[var(--ink)]">{v}</dd>
          </div>
        ))}
        <dt className="uppercase tracking-[0.12em] text-[var(--ink-faint)]">{rel ? `${rel.version} — Release notes` : "Release notes"}</dt>
        <dd className="m-0 min-w-0 text-[var(--ink)]">
          {rel ? (
            <ul className="m-0 list-none p-0">
              {rel.notes.map((n) => (
                <li key={n}>· {n}</li>
              ))}
            </ul>
          ) : (
            "Published with the first approved release."
          )}
        </dd>
      </dl>
      <ThirdPartyLicenses />
      <Acknowledgments />
    </section>
  );
}

/**
 * Collapsed attribution row shown beneath the release notes. It renders
 * through LessonDrawer so the collapse affordance matches every other guide
 * surface, and it prints the upstream LICENSE verbatim.
 */
function ThirdPartyLicenses() {
  const [open, setOpen] = useState(false);
  return (
    <div className="mt-6">
      <LessonDrawer
        testId="fw-third-party-licenses"
        title="Third-Party Licenses"
        meta="MIT · SP-1 Tape Looper"
        open={open}
        onToggle={() => setOpen((v) => !v)}
      >
        <div className="grid gap-3">
          <p className="m-0 font-mono text-[11.5px] leading-[1.75] text-[var(--ink-dim)]">
            {SP1_TAPE_LOOPER_ATTRIBUTION}{" "}
            <a
              className="text-[var(--ink)] underline decoration-[var(--bench-line)] underline-offset-4"
              href={SP1_TAPE_LOOPER_REPO_URL}
              target="_blank"
              rel="noopener noreferrer"
            >
              github.com/chattock/sp1-tape-looper ↗
            </a>
          </p>
          <p className="m-0 font-mono text-[11.5px] leading-[1.75] text-[var(--ink-dim)]">
            {SP1_MODEL_ATTRIBUTION}{" "}
            <a className="text-[var(--ink)] underline decoration-[var(--bench-line)] underline-offset-4" href="/licenses/sp1-model-MIT.txt" target="_blank" rel="noopener noreferrer">
              Model license notice ↗
            </a>
          </p>
          <pre className="m-0 overflow-x-auto whitespace-pre-wrap break-words border border-[var(--bench-line)] bg-[var(--bench)] p-3 font-mono text-[10.5px] leading-[1.7] text-[var(--ink-dim)]">
            {SP1_TAPE_LOOPER_LICENSE}
          </pre>
        </div>
      </LessonDrawer>
    </div>
  );
}

const ACK_PARAGRAPHS = [
  "STEM TAPE would not have been possible without the work, curiosity and ingenuity of the SP-1 development community.",
  "A special thank you to Teenage Engineering, Kanye West, Chattock, Solderless, Futuremarc and the wider SP-1 developer community for creating the hardware, tools and technical foundations that made this project possible.",
  "STEM TAPE was developed building upon these foundations to explore new creative possibilities for the SP-1.",
  "Thank you to everyone who continues to experiment, share knowledge and push the boundaries of what this little instrument can do.",
];

function Acknowledgments() {
  const [open, setOpen] = useState(false);
  return (
    <div className="mt-3">
      <LessonDrawer
        testId="fw-acknowledgments"
        title="Acknowledgments"
        meta="Thank you"
        open={open}
        onToggle={() => setOpen((v) => !v)}
      >
        <div className="grid gap-3 font-mono text-[11.5px] leading-[1.75] text-[var(--ink-dim)]">
          <p className="m-0 uppercase tracking-[0.12em] text-[var(--ink)]">Thank you to the community</p>
          {ACK_PARAGRAPHS.map((t) => (
            <p key={t} className="m-0">{t}</p>
          ))}
          <p className="m-0 text-[var(--ink)]">— Mounir Sakho</p>
        </div>
      </LessonDrawer>
    </div>
  );
}

/* ---------------- 5: install ---------------- */
const STEPS = [
  "Download STEM_TAPE_ST84.zip using the button above, then extract the ZIP to get STEM_TAPE_ST84.bin and LICENSES.txt.",
  "On your computer, open https://solderless.engineering using Chrome or Edge.",
  "Follow the instructions on solderless.engineering to connect your SP-1.",
  "Open the Firmware Utility and follow the instructions to flash the extracted STEM_TAPE_ST84.bin file, not the ZIP.",
  "Once installation is complete, use the STEM TAPE companion application to prepare and upload your music.",
];

export function InstallSection() {
  return (
    <section className="st-section mt-14 w-full" aria-labelledby="install">
      <SectionTitle id="install" kicker="installation" title="Install STEM TAPE" />
      <p className="mt-3 max-w-[62ch] font-mono text-[12px] leading-[1.85] text-[var(--ink-dim)]">
        Installing STEM TAPE requires a computer, a USB-C data cable and Google Chrome or Microsoft Edge.
      </p>
      <ol className="mt-4 grid gap-2 p-0 font-mono text-[12px] leading-[1.7] text-[var(--ink)]">
        {STEPS.map((s, i) => (
          <li key={s} className="grid grid-cols-[2.2em_minmax(0,1fr)] list-none">
            <span className="text-[var(--ink-faint)]">{String(i + 1).padStart(2, "0")}</span>
            <span className="min-w-0 break-words">{s}</span>
          </li>
        ))}
      </ol>
      <div className="mt-5 flex flex-wrap items-center gap-3">
        <a className="st-btn" href={UTILITY_URL} target="_blank" rel="noopener noreferrer">
          Open Firmware Utility ↗
        </a>
        <span className="font-mono text-[10px] uppercase tracking-[0.14em] text-[var(--ink-faint)]">
          computer only — flashing does not work from a phone or tablet
        </span>
      </div>
      <div role="note" className="mt-5 border border-[var(--signal)] px-3 py-3 font-mono text-[11.5px] leading-[1.75] text-[var(--ink)]">
        <p className="m-0 uppercase tracking-[0.16em] text-[var(--signal)]">warning</p>
        <p className="m-0 mt-1">
          Once flashed, you will not be able to revert to Teenage Engineering’s stock Stem Player firmware. Do not
          disconnect the device while firmware is being flashed.
        </p>
      </div>
    </section>
  );
}

/* ---------------- 6: hardware guide ---------------- */
/** The lesson's own content: copy, limits, provenance line and the animation. */
function LessonBody({ lesson }: { lesson: HardwareLesson }) {
  const measuredRate = useSyncExternalStore(subscribeMeasuredRate, lastMeasuredRate, () => 0);
  return (
    <div className="grid gap-4 sm:grid-cols-[minmax(0,1fr)_200px]">
      <div className="min-w-0">
        <p className="m-0 font-mono text-[10px] uppercase tracking-[0.14em] text-[var(--signal)]">{lesson.gesture}</p>
        {lesson.copy.map((c) => (
          <p key={c} className="m-0 mt-3 font-mono text-[12px] leading-[1.8] text-[var(--ink-dim)]">
            {c}
          </p>
        ))}
        {lesson.id === "upload" && measuredRate > 0 && <p className="mt-3 font-mono text-[12px] text-[var(--ink-dim)]">Last upload, measured by the SP-1: {(measuredRate / 1000).toFixed(1)} KB/s.</p>}
        {lesson.limitations && (
          <ul className="m-0 mt-3 list-none p-0 font-mono text-[11px] leading-[1.7] text-[var(--ink-faint)]">
            {lesson.limitations.map((l) => (
              <li key={l}>— {l}</li>
            ))}
          </ul>
        )}
        <p className="m-0 mt-3 font-mono text-[9px] uppercase tracking-[0.16em] text-[var(--ink-faint)]">
          from: {lesson.startState} · ref {lesson.firmwareRef} · {lesson.firmwareVersion}
          {lesson.status === "implemented" ? " · not yet hardware-tested" : ""}
        </p>
      </div>
      {lesson.timeline && (
        <div className="order-first sm:order-none">
          <HardwareIllustration3D timeline={lesson.timeline} label={`${lesson.title}: ${lesson.gesture}`} />
        </div>
      )}
    </div>
  );
}

function EffectCards() {
  return (
    <div className="grid grid-cols-2 gap-2 md:grid-cols-4" data-testid="hw-effects">
      {HW_EFFECTS.map((e) => (
        <div key={e.name} className="border border-[var(--bench-line)] p-3">
          <p className="m-0 font-mono text-[9px] uppercase tracking-[0.16em] text-[var(--ink-faint)]">Track {e.track}</p>
          <p className="m-0 mt-1 font-mono text-[13px] text-[var(--ink)]">{e.name}</p>
          <p className="m-0 mt-2 font-mono text-[11px] leading-[1.6] text-[var(--ink-dim)]">{e.copy}</p>
        </div>
      ))}
    </div>
  );
}

const LESSON_IDS = HARDWARE_LESSONS.map((l) => l.id);

export function HardwareGuide() {
  const [open, setOpen] = useState<OpenLessons>(collapseAllLessons);

  /* An anchor aimed at one lesson (e.g. #hw-mute) opens just that lesson; a
     section anchor (#sec-mixing) opens nothing. */
  useEffect(() => {
    const openFromHash = () => {
      const id = lessonIdFromHash(window.location.hash, "hw-");
      if (id) setOpen((cur) => (cur.has(id) ? cur : new Set(cur).add(id)));
    };
    openFromHash();
    window.addEventListener("hashchange", openFromHash);
    return () => window.removeEventListener("hashchange", openFromHash);
  }, []);

  const allOpen = open.size === LESSON_IDS.length;

  return (
    <section className="mt-16 w-full" aria-labelledby="guide">
      <SectionTitle id="guide" kicker="hardware guide" title="Play STEM TAPE on your SP-1" />
      <p className="mt-3 max-w-[62ch] font-mono text-[12px] leading-[1.8] text-[var(--ink-dim)]">
        Every gesture below is taken from the firmware itself. Open a lesson to read it and watch its animation. Coral
        outlines show which controls your hands use; the amber lights show what the SP-1’s own lights do. Animations
        play in slow motion at {Math.round(HW_GUIDE_PLAYBACK_RATE * 100)}% of real speed; the timings quoted in the text are the firmware’s own.
      </p>
      <div className="mt-4 flex items-center justify-between gap-3">
        <p className="font-mono text-[10px] uppercase tracking-[0.2em] text-[var(--ink-faint)]">
          {HARDWARE_LESSONS.length} lessons
        </p>
        <button
          type="button"
          className="st-toggle shrink-0 whitespace-nowrap"
          data-on={allOpen}
          data-testid="hw-expand-all"
          onClick={() => setOpen(() => (allOpen ? collapseAllLessons() : openAllLessons(LESSON_IDS)))}
        >
          {allOpen ? "collapse all" : "expand all"}
        </button>
      </div>
      <nav
        aria-label="Guide sections"
        className="sticky top-0 z-10 -mx-4 mt-3 flex gap-1 overflow-x-auto border-y border-[var(--bench-line)] bg-[var(--bench)] px-4 py-2 md:mx-0"
      >
        {HW_SECTIONS.map((s) => (
          <a key={s.id} href={`#sec-${s.id}`} className="st-tab shrink-0 whitespace-nowrap">
            {s.n} {s.title}
          </a>
        ))}
      </nav>
      {HW_SECTIONS.map((s) => (
        <div key={s.id} id={`sec-${s.id}`} className="mt-10 scroll-mt-16" data-testid={`hw-section-${s.id}`}>
          <h3 className="m-0 mb-4 font-mono text-[12px] uppercase tracking-[0.22em] text-[var(--ink)]">
            <span className="text-[var(--signal)]">{s.n}</span> — {s.title}
          </h3>
          {s.id === "effects" && (
            <div className="mb-4">
              <EffectCards />
            </div>
          )}
          <div className="grid gap-2">
            {lessonsFor(s.id).map((l) => (
              <LessonDrawer
                key={l.id}
                testId={`hw-lesson-${l.id}`}
                anchorId={`hw-${l.id}`}
                title={l.title}
                meta={l.gesture}
                open={open.has(l.id)}
                onToggle={() => setOpen((cur) => toggleLesson(cur, l.id))}
              >
                <LessonBody lesson={l} />
              </LessonDrawer>
            ))}
          </div>
          {s.id === "songs" && (
            <div className="mt-3">
              <Link to="/device" reloadDocument className="st-btn st-btn--primary">
                Open STEM TAPE Companion
              </Link>
            </div>
          )}
        </div>
      ))}
    </section>
  );
}

/* ---------------- 7: companion ---------------- */
export function CompanionSection() {
  return (
    <section className="st-section mt-16 w-full" aria-labelledby="companion">
      <SectionTitle id="companion" kicker="companion" title="Prepare and upload your music" />
      <p className="mt-3 max-w-[62ch] font-mono text-[12px] leading-[1.8] text-[var(--ink-dim)]">
        The companion turns four stems into a song the SP-1 can play and sends it over USB. It runs in Chrome or Edge on
        a computer.
      </p>
      <div className="mt-4">
        <Link to="/device" reloadDocument className="st-btn st-btn--primary">
          Open STEM TAPE Companion
        </Link>
      </div>
    </section>
  );
}

export function HowToGetStemsSection() {
  return (
    <section className="st-section mt-16 w-full" aria-labelledby="get-stems">
      <SectionTitle id="get-stems" kicker="stems" title="How to get stems" />
      <div className="mt-4 max-w-[62ch]"><HowToGetStemsContent /></div>
    </section>
  );
}

/* ---------------- 8: troubleshooting ---------------- */
export function RecoverySection() {
  const items: [string, string][] = [
    [
      "The SP-1 will not start STEM TAPE",
      "With the device off, hold Track 1 and Track 4 and plug in USB. One Track light comes on: bootloader mode. Then flash the firmware again through solderless.engineering.",
    ],
    ["A flash was interrupted", "Use the recovery steps above, then repeat the installation from step 2."],
    ["An upload was interrupted", "Your previous song is kept. Reconnect and upload again from the companion."],
  ];
  return (
    <section className="st-section mt-16 w-full" aria-labelledby="recovery">
      <SectionTitle id="recovery" kicker="troubleshooting" title="Troubleshooting and recovery" />
      <dl className="mt-4 grid gap-4 font-mono text-[12px] leading-[1.75]">
        {items.map(([q, a]) => (
          <div key={q}>
            <dt className="text-[var(--ink)]">{q}</dt>
            <dd className="m-0 mt-1 text-[var(--ink-dim)]">{a}</dd>
          </div>
        ))}
      </dl>
    </section>
  );
}
