import { createFileRoute, Link, redirect } from "@tanstack/react-router";
import stemTapeLogo from "@/assets/stemtape-logo.png.asset.json";
import { useCallback, useEffect, useMemo, useState } from "react";
import { DeviceSurface } from "@/device/DeviceSurface";
import { KeyboardPanel } from "@/device/KeyboardPanel";
import { ControlsGuide, LESSONS } from "@/device/ControlsGuide";
import { Sp1GuideIllustration } from "@/device/Sp1GuideIllustration";
import { HeadsStatus } from "@/device/HeadsStatus";
import { Sp1DiagnosticDrawer } from "@/device/Sp1DiagnosticDrawer";
import { SupportButton } from "@/components/SupportButton";
import { LessonDrawer } from "@/components/LessonDrawer";
import {
  collapseAllLessons,
  openAllLessons,
  toggleLesson,
  type OpenLessons,
} from "@/guide/lessonCollapse";
import { KEY_HINTS, useDeviceSurface } from "@/device/useDeviceSurface";
import { CONTROL_LABELS } from "@/device/geometry";
import { ProjectDrawer } from "@/audio/ProjectDrawer";
import { Waveform } from "@/components/tape/Waveform";
import { useAudioEngine } from "@/audio/useAudioEngine";
import { formatBytes } from "@/audio/format";
import { narrateCommand } from "@/device/narrate";
import { loadDemoProject } from "@/audio/loadDemo";
import { session, type SessionState } from "@/audio/session";

export const Route = createFileRoute("/")({
  staticData: { sitemap: false },
  beforeLoad: () => {
    throw redirect({ to: "/firmware" });
  },
  component: LabPage,
  head: () => ({
    meta: [
      { title: "Stem Tape — Firmware and Hardware Guide" },
      {
        name: "description",
        content:
          "Load Stem Tape directly to your SP-1 and learn every hardware gesture with the complete firmware and installation guide.",
      },
      { property: "og:title", content: "Stem Tape — Firmware and Hardware Guide" },
      {
        property: "og:description",
        content:
          "Stem Tape firmware for the SP-1: download, installation, recovery and the complete hardware guide.",
      },
      { property: "og:type", content: "website" },
      { name: "twitter:card", content: "summary_large_image" },
    ],
  }),
});

type Tab = "tape" | "projects" | "guide";
const TABS: { id: Tab; label: string }[] = [
  { id: "tape", label: "tape" },
  { id: "projects", label: "projects" },
  { id: "guide", label: "guide" },
];

const TRACK_ROLES = ["vocals", "drums", "bass", "instruments"] as const;
const LESSON_IDS = LESSONS.map((l) => l.id);

function clock(s: number) {
  if (!Number.isFinite(s) || s < 0) s = 0;
  const m = Math.floor(s / 60);
  const sec = Math.floor(s % 60);
  return `${m}:${sec.toString().padStart(2, "0")}`;
}

function LabPage() {
  const [tab, setTab] = useState<Tab>("tape");
  const [showHitZones, setShowHitZones] = useState(false);
  const [mounted, setMounted] = useState(false);
  const [sess, setSess] = useState<SessionState>(() => session.get());
  const [demoBusy, setDemoBusy] = useState(false);
  const [openLessons, setOpenLessons] = useState<OpenLessons>(collapseAllLessons);
  const [showRingerNotice, setShowRingerNotice] = useState(false);
  useEffect(() => setMounted(true), []);
  useEffect(() => {
    if (typeof window === "undefined") return;
    const dismissed = window.sessionStorage.getItem("st-ringer-notice") === "1";
    setShowRingerNotice(!dismissed);
  }, []);
  useEffect(() => {
    const off = session.subscribe(setSess);
    return () => {
      off();
    };
  }, []);

  const {
    state,
    leds,
    sp1Leds,
    observed,
    ready,
    powerHoldMs,
    setPowerHoldMs,
    svgRef,
    capRefs,
    rockerRef,
    faderValuesRef,
    rawLog,
    gestureLog,
    handlers,
    arbiter,
    heldKeys,
    globalScrub,
    applyEngineHeads,
  } = useDeviceSurface();

  const { engine, status, acks, unlock, unlockNote, headsInFlight } = useAudioEngine(state.commands);

  // ---- Heads: the engine's ack is the only writer of headsMode -------------
  const [headsNotice, setHeadsNotice] = useState<string | null>(null);
  const headsAck = acks.find((a) => a.type === "heads.enter" || a.type === "heads.exit");
  const headsAckId = headsAck?.id ?? 0;
  useEffect(() => {
    if (!headsAck) return;
    if (headsAck.type === "heads.exit") {
      applyEngineHeads({ active: false });
      setHeadsNotice(null);
      return;
    }
    if (headsAck.status === "completed") {
      applyEngineHeads({ active: true });
      setHeadsNotice(null);
      return;
    }
    // Rejected entry: the surface must NOT claim heads, and the musician gets
    // product language, never the engine's internal detail string.
    // Physical LED failure pattern: all four Track LEDs flash twice rapidly.
    applyEngineHeads({ active: false, rejectedAt: performance.now() });
    setHeadsNotice(
      /decoded (lane|Vocal)|no output bus/i.test(headsAck.detail)
        ? "HEADS unavailable · load a vocal stem first"
        : "HEADS unavailable · audio engine locked",
    );
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [headsAckId]);

  // Clear the notice once it has been read.
  useEffect(() => {
    if (!headsNotice) return;
    const id = window.setTimeout(() => setHeadsNotice(null), 3200);
    return () => window.clearTimeout(id);
  }, [headsNotice]);

  // Low-frequency failsafe ONLY: catches an engine that stopped heads on its
  // own (context loss, lifecycle reconcile). It never runs while a heads
  // command is in flight, so it cannot fight the ack path.
  const engineHeadsActive = status.heads.active;
  useEffect(() => {
    if (headsInFlight > 0) return;
    const id = window.setInterval(() => {
      if (headsInFlight > 0) return;
      if (engine.heads.active !== state.headsMode) applyEngineHeads({ active: engine.heads.active });
    }, 1000);
    return () => window.clearInterval(id);
  }, [engine, headsInFlight, state.headsMode, applyEngineHeads, engineHeadsActive]);


  const control = {
    faders: state.tracks.map((t) => t.volume),
    mutes: state.tracks.map((t) => t.content === "muted"),
    masterVolume: state.masterVolume,
    speed: state.speed,
    globalLoop: state.globalLoop,
    window: state.window,
    filter: { mode: state.filter.mode, amount: state.filter.amount },
    grid: { bpm: state.grid.bpm, source: state.grid.source },
    song: state.song,
    // Stem Instrument Mode markers travel with the project.
    cues: mounted ? engine.cues.list() : [],
  };

  const active = state.activeTrack;
  const activeRole = TRACK_ROLES[active] ?? "vocals";
  const activeStem = sess.stems[activeRole];
  const activeTrackStatus = status.tracks[active];
  const buffer = mounted ? engine.getBuffer(active as 0 | 1 | 2 | 3) : null;
  const progress = status.duration > 0 ? status.position / status.duration : 0;
  const loopWindow = useMemo(
    () => (state.window.end > state.window.start ? { start: state.window.start, end: state.window.end } : null),
    [state.window.start, state.window.end],
  );

  const tryDemo = useCallback(async () => {
    setDemoBusy(true);
    await unlock();
    await loadDemoProject(engine);
    setDemoBusy(false);
  }, [engine, unlock]);

  // "What just happened?" narrates the SEMANTIC command the surface emitted —
  // the actual effect, lane or head — not the internal gesture identifier.
  const lastCommand = state.commands[state.commands.length - 1];
  const lastGesture = lastCommand
    ? narrateCommand(lastCommand, state)
    : (gestureLog[0]?.text ?? "Nothing yet — press a control on the SP-1.");
  const loaded = TRACK_ROLES.filter((r) => sess.stems[r] && !sess.stems[r]!.trashed);

  return (
    <div className="min-h-screen pb-16 lg:pb-0">
      {/* ---------- top bar ---------- */}
      <header className="border-b border-[var(--bench-line)]">
        <div className="flex items-start justify-between gap-4 px-4 pt-3 md:px-8">
          <p className="font-mono text-[9px] uppercase tracking-[0.24em] text-[var(--ink-faint)] md:text-[10px]">
            not affiliated with teenage engineering
          </p>
          <div className="flex shrink-0 items-center gap-4">
            <nav className="hidden items-center gap-6 lg:flex" aria-label="Site">
              <span className="st-tab" data-on>
                instrument
              </span>
              <Link to="/device" reloadDocument className="st-tab">
                uploader
              </Link>
              <Link to="/firmware" className="st-tab">
                firmware
              </Link>
              <Link to="/about" className="st-tab">
                about
              </Link>
            </nav>
            <SupportButton />
          </div>
        </div>
        <div className="flex flex-wrap items-center gap-x-8 gap-y-3 px-4 pb-3 pt-2 md:px-8 md:pb-4">
          <div className="flex items-center gap-3">
            <img src={stemTapeLogo.url} alt="Stem Tape logo" width={120} height={120} className="h-16 w-16 object-contain md:h-[120px] md:w-[120px]" />
            <div>
              <h1 className="font-mono text-xl tracking-tight text-[var(--ink)]">Stem Tape</h1>
              <p className="font-mono text-[11px] text-[var(--ink-dim)]">
                A four-track tape looper for the browser · created by{" "}
                <a
                  href="https://www.instagram.com/mounirsakho?igsh=MXI3NDM0ZXBoMGR2ZQ%3D%3D&utm_source=qr"
                  target="_blank"
                  rel="noreferrer noopener"
                  className="st-link"
                  data-testid="creator-link"
                >
                  Mounir Sakho
                </a>
              </p>
            </div>
          </div>

          <nav className="order-3 hidden gap-6 lg:order-none lg:flex" aria-label="Sections">
            {TABS.map((t) => (
              <button key={t.id} type="button" className="st-tab" data-on={tab === t.id} onClick={() => setTab(t.id)}>
                {t.label}
              </button>
            ))}
          </nav>

          <div className="ml-auto flex flex-1 gap-3 lg:flex-none">
            <button type="button" className="st-cta flex-1" onClick={() => setTab("projects")}>
              ↑ load stems
            </button>
            <button
              type="button"
              className="st-cta flex-1"
              data-testid="try-demo"
              disabled={demoBusy}
              onClick={() => void tryDemo()}
            >
              ▷ {demoBusy ? "loading…" : "try demo"}
            </button>
          </div>

          <nav className="flex w-full items-center gap-6 lg:hidden" aria-label="Site">
            <span className="st-tab" data-on>
              instrument
            </span>
            <Link to="/device" reloadDocument className="st-tab">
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

      {tab === "tape" && (
        <div className="grid gap-0 lg:grid-cols-[minmax(0,1fr)_360px_300px]">
          {/* ---------- instrument ---------- */}
          <section className="border-b border-[var(--bench-line)] px-4 py-5 md:px-8 lg:border-b-0 lg:border-r">
            <div className="mb-4 flex items-start justify-between gap-4">
              <p className="max-w-sm font-mono text-[12px] leading-relaxed text-[var(--ink-dim)]">
                The SP-1 is the interface. Drag its faders, press its buttons, and combine gestures — audio responds
                in real time.
              </p>
              <p className="shrink-0 font-mono text-[10px] uppercase tracking-[0.14em] text-[var(--ink-faint)]">
                {mounted && status.contextState === "running" ? `audio live · ${status.sampleRate ?? "?"} Hz` : "audio ready"}
              </p>
            </div>
            {/* Touch devices route through the ringer switch on iOS; say so once,
                where the musician is about to press PLAY. */}
            {showRingerNotice && (
              <div className="mb-3 flex items-start gap-2 border border-[var(--bench-line)] bg-[var(--bench-raised)] px-2 py-1.5 lg:hidden">
                <p className="flex-1 font-mono text-[10px] leading-relaxed text-[var(--ink-faint)]">
                  Ensure your ringer is on to hear sound.
                </p>
                <button
                  type="button"
                  aria-label="Dismiss ringer notice"
                  className="shrink-0 font-mono text-[10px] leading-none text-[var(--ink-dim)] hover:text-[var(--ink)]"
                  onClick={() => {
                    setShowRingerNotice(false);
                    if (typeof window !== "undefined") window.sessionStorage.setItem("st-ringer-notice", "1");
                  }}
                >
                  ×
                </button>
              </div>
            )}
            {state.perf.fxOverlay && (
              <p
                className="mb-3 border border-[var(--signal)] px-2 py-1.5 font-mono text-[10px] uppercase tracking-[0.18em] text-[var(--signal)]"
                data-testid="fx-scope-banner"
                data-fx-scope={state.perf.fxScope}
              >
                fx {state.perf.fxScope === "global" ? "· global · whole mix" : `· stem · track ${state.perf.activeStem + 1}`}
              </p>
            )}
            <HeadsStatus active={state.headsMode} heads={status.headLanes} source={status.headsSource} notice={headsNotice} />
            <DeviceSurface
              svgRef={svgRef}
              capRefs={capRefs}
              rockerRef={rockerRef}
              faderValues={state.tracks.map((t) => t.volume)}
              pressed={state.pressed}
              leds={leds}
              showHitZones={showHitZones}
              lights={state.lights}
              {...handlers}
            />
            <div className="hidden lg:block">
              <KeyboardPanel
                heldKeys={heldKeys}
                fxOverlay={state.perf.fxOverlay}
                headsMode={state.headsMode}
                globalScrub={globalScrub}
              />
            </div>
            <ControlsGuide showHitZones={showHitZones} onToggleHitZones={() => setShowHitZones((v) => !v)} />
          </section>

          {/* ---------- live readout ---------- */}
          <section className="border-b border-[var(--bench-line)] px-4 py-5 md:px-8 lg:border-b-0 lg:border-r lg:px-5">
            <p className="font-mono text-[10px] uppercase tracking-[0.24em] text-[var(--signal)]">live</p>
            <h2 className="mt-1 font-mono text-xl tracking-tight text-[var(--ink)]" data-testid="live-track">
              track <span className="text-[var(--signal)]">{active + 1}</span> ·{" "}
              <span className="uppercase">{activeRole}</span>
            </h2>
            <p className="mt-1 font-mono text-[10px] uppercase tracking-[0.14em] text-[var(--ink-dim)]">
              loop 1/{state.globalLoop.division}{state.globalLoop.active ? (state.globalLoop.latched ? " latched" : " held") : ""} · filter {state.filter.mode === "off" ? "bypass" : state.filter.mode} ·{" "}
              {state.window.reverse ? "reverse" : "forward"}
            </p>

            <ul className="mt-4 grid gap-2" data-testid="track-list">
              {TRACK_ROLES.map((role, i) => {
                const t = status.tracks[i];
                const muted = state.tracks[i]?.content === "muted";
                return (
                  <li key={role}>
                    <div className="st-track" data-on={i === active} data-muted={muted}>
                      <span className="st-track__n">{i + 1}</span>
                      <span className="st-track__name">{sess.stems[role]?.filename ?? role}</span>
                      <span className="st-track__v">
                        {muted ? "muted" : `${Math.round((state.tracks[i]?.volume ?? 0) * 100)}%`}
                      </span>
                      <span className="st-track__tag">{t?.decoded ? (i === active ? "loop" : "") : "empty"}</span>
                    </div>
                  </li>
                );
              })}
            </ul>

            <div className="mt-4 border border-[var(--bench-line)] bg-[var(--bench-raised)] p-2">
              <Waveform buffer={buffer} progress={progress} slices={state.globalLoop.division} loop={loopWindow} height={78} />
            </div>
            <p className="mt-2 font-mono text-[11px] tabular-nums text-[var(--ink-dim)]">
              {clock(status.position)} / {clock(status.duration)}
            </p>

            <div className="mt-5 border-t border-[var(--bench-line)] pt-3">
              <p className="font-mono text-[10px] uppercase tracking-[0.18em] text-[var(--ink-faint)]">
                what just happened?
              </p>
              <p className="mt-1 font-mono text-[12px] text-[var(--ink)]" data-testid="what-happened">
                {lastGesture}
              </p>
              {activeStem && (
                <p className="mt-1 font-mono text-[10px] text-[var(--ink-faint)]">
                  {activeStem.filename} · {formatBytes(activeTrackStatus?.decodedBytes ?? 0)} decoded
                </p>
              )}
            </div>

            <Sp1DiagnosticDrawer state={state} leds={leds} arbiter={arbiter} sp1={sp1Leds} />
          </section>

          {/* ---------- project rail ---------- */}
          <aside className="px-4 py-5 md:px-8 lg:px-5">
            <p className="font-mono text-[10px] uppercase tracking-[0.24em] text-[var(--ink-faint)]">project</p>
            <p className="mt-1 font-mono text-[13px] uppercase text-[var(--ink)]">{sess.name}</p>
            <p className="mt-1 font-mono text-[10px] uppercase tracking-[0.14em] text-[var(--ink-dim)]">
              {sess.saved ? "saved locally" : loaded.length ? "unsaved — local only" : "no stems loaded"}
            </p>
            <ul className="mt-4 grid gap-2 border-t border-[var(--bench-line)] pt-3">
              {TRACK_ROLES.map((role) => (
                <li key={role} className="flex items-baseline justify-between gap-3 font-mono text-[11px]">
                  <span className="truncate text-[var(--ink)]">{sess.stems[role]?.filename ?? `${role} —`}</span>
                  <button type="button" className="st-link" onClick={() => setTab("projects")}>
                    {sess.stems[role] ? "replace" : "load"}
                  </button>
                </li>
              ))}
            </ul>
            <button type="button" className="st-link mt-4" onClick={() => setTab("projects")}>
              manage project
            </button>
          </aside>
        </div>
      )}

      {tab === "projects" && (
        <div className="px-4 py-5 md:px-8">
          <ProjectDrawer engine={engine} status={status} control={control} />
        </div>
      )}

      {tab === "guide" && (
        <div className="grid gap-5 px-4 py-5 md:px-8">
          <section className="st-section">
            <p className="st-section__title">how to perform with stem tape</p>
            <p className="mt-1 font-mono text-[11px] leading-relaxed text-[var(--ink-dim)]">
              Load four stems (or press TRY DEMO), press PLAY, and perform with the Track buttons, the faders and
              FUNCTION. Tempo, beat phase and bar lines are detected automatically from the audio — you never set a
              grid.
            </p>
          </section>

          <div className="flex items-center justify-between gap-3">
            <p className="font-mono text-[10px] uppercase tracking-[0.2em] text-[var(--ink-faint)]">
              {LESSONS.length} lessons
            </p>
            <button
              type="button"
              className="st-toggle"
              data-on={openLessons.size === LESSON_IDS.length}
              data-testid="guide-expand-all"
              onClick={() =>
                setOpenLessons(() =>
                  openLessons.size === LESSON_IDS.length ? collapseAllLessons() : openAllLessons(LESSON_IDS),
                )
              }
            >
              {openLessons.size === LESSON_IDS.length ? "collapse all" : "expand all"}
            </button>
          </div>

          <div className="grid gap-2 md:grid-cols-2 xl:grid-cols-3">
            {LESSONS.map((l, i) => (
              <LessonDrawer
                key={l.id}
                testId={`guide-${l.id}`}
                index={String(i + 1).padStart(2, "0")}
                title={l.title}
                meta={l.gesture}
                open={openLessons.has(l.id)}
                onToggle={() => setOpenLessons((cur) => toggleLesson(cur, l.id))}
              >
                <Sp1GuideIllustration highlight={l.highlight} motion={l.motion} held={l.held ?? []} />
                <p className="mt-2 font-mono text-[11px] leading-relaxed text-[var(--ink-dim)]">{l.body}</p>
              </LessonDrawer>
            ))}
          </div>

          <div className="grid gap-5 lg:grid-cols-2">
            <section className="st-section hidden lg:block">
              <p className="st-section__title">keyboard parity</p>
              <div className="flex flex-wrap gap-x-4 gap-y-1 font-mono text-[11px] text-[var(--ink-dim)]">
                {KEY_HINTS.map(([key, ctrl]) => (
                  <span key={ctrl}>
                    <span className="text-[var(--ink)]">{key.toLowerCase()}</span> → {CONTROL_LABELS[ctrl]}
                  </span>
                ))}
              </div>
              <p className="mt-3 font-mono text-[11px] leading-relaxed text-[var(--ink-faint)]">
                Y/H · U/J · I/K · O/L ride faders 1–4 and can be held at the same time. Hold two controls to emit a
                chord. Single, double and triple taps are mutually exclusive — the surface waits out the multi-tap
                window before committing a Track action.
              </p>
            </section>
            <section className="st-section">
              <p className="st-section__title">signal order</p>
              <p className="font-mono text-[11px] leading-relaxed text-[var(--ink-dim)]">
                stem → TONE → MOD → MOTION → SPACE → fader → solo → master. Each of the four FX banks holds three
                algorithms; the selected one is named in the readout the moment it fires.
              </p>
            </section>
          </div>
        </div>
      )}


      {/* ---------- transport bar ---------- */}
      <div className="hidden border-t border-[var(--bench-line)] px-8 py-3 lg:flex lg:items-center lg:gap-6">
        <span className="font-mono text-[12px] tabular-nums text-[var(--ink)]">
          {clock(status.position)} / {clock(status.duration)}
        </span>
        <div className="min-w-0 flex-1">
          <Waveform buffer={buffer} progress={progress} slices={state.globalLoop.division} loop={loopWindow} height={40} />
        </div>
        <span className="font-mono text-[12px] text-[var(--ink-dim)]">{sess.songGrid ? `${sess.songGrid.bpm.toFixed(2)} BPM` : "— BPM"}</span>
        <span className="font-mono text-[12px] tabular-nums text-[var(--ink)]">{status.rate.toFixed(2)}×</span>
      </div>

      {/* ---------- mobile tab bar ---------- */}
      <nav className="fixed inset-x-0 bottom-0 z-20 grid grid-cols-3 border-t border-[var(--bench-line)] bg-[var(--bench)] lg:hidden" aria-label="Sections">
        {TABS.map((t) => (
          <button key={t.id} type="button" className="st-tab st-tab--bar" data-on={tab === t.id} onClick={() => setTab(t.id)}>
            {t.label}
          </button>
        ))}
      </nav>
    </div>
  );
}
