import { formatSize } from "@/device/formatSize";
/**
 * st78 song library on /device: upgrade / erase cards, storage, device
 * playlist (drag to reorder — no audio re-sent), per-song actions, batch
 * upload queue, interrupted-batch resume and diagnostics. The SP-1 is the
 * authority: IDs, addresses, order and selection always come from it.
 */
import { useCallback, useEffect, useMemo, useRef, useState } from "react";
import { ArrowDown, ArrowUp, GripVertical, Loader2 } from "lucide-react";
import { createPortal } from "react-dom";
import {
  batchUploadBlockedReason,
  completePreparedUpload,
  pendingUploadSongs,
  summarizePendingUpload,
  visibleLibrarySongs,
} from "@/device/uploadHandoff";
import { Button } from "@/components/ui/button";
import { VerifiedRate } from "@/sp1/library/stream";
import { useFastUpload } from "@/sp1/library/flows";
import { estimateRate, loadRates, saveRates, withOutcome, type MeasuredRates } from "@/device/transferRate";
import { LibraryClient, LibraryError, LinkError, noSpaceDetail } from "@/sp1/library/client";
import {
  syncDevice, matchSongs, runBatch, uploadSong, mutate, noSpaceMessage, addBlockedReason, resumable,
  type DeviceSong, type SyncResult, type StorageScreen, type DeviceCacheStore, type QueueStore, type BatchEvent, type UploadOutcome,
} from "@/sp1/library/flows";
import { INIT_FLAG, contentIdHex, descriptorBpm, descriptorDurationSeconds, type UploadStats, type LibInfo } from "@/sp1/library/frame";
import { batchSongFor, imageFor, type LibraryStore, type LocalSong } from "@/sp1/library/localLibrary";

const fmtSize = formatSize;
const dur = (s: number) => `${Math.floor(s / 60)}:${String(Math.floor(s % 60)).padStart(2, "0")}`;

export interface SongLibraryPanelProps {
  client: LibraryClient;
  deviceKey: string;
  screen: StorageScreen;
  /** v1.3 storage with nothing stored on it: create the empty library without asking. */
  autoCreate?: boolean;
  store: LibraryStore;
  cache: DeviceCacheStore;
  queue: QueueStore;
  /** Bumped by the page whenever a new song is prepared into the local library. */
  localVersion: number;
  preparedLocalId: string | null;
  uploadTarget: HTMLDivElement | null;
  onBusyChange: (busy: boolean) => void;
  onScreenChange: (s: StorageScreen, info: LibInfo) => void;
  onLog: (text: string, level?: "info" | "success" | "warning" | "error") => void;
  /** Persist and present every completed upload outside this connection-owned panel. */
  onUploadOutcome: (outcome: UploadOutcome) => void;
  /** Called when the link is lost — the page tears the session down. */
  onLinkLost: () => void;
}

interface BatchView {
  current: string | null;
  songFraction: number;
  committedBytes: number;
  sentBytes: number;
  totalBytes: number;
  bytesPerSecond: number;
  etaSeconds: number | null;
  done: string[];
  skipped: { title: string; reason: string }[];
  stopped: string | null;
  running: boolean;
}

export function SongLibraryPanel(p: SongLibraryPanelProps) {
  const { client, deviceKey, store, cache, queue, onLog } = p;
  const [sync, setSync] = useState<SyncResult | null>(null);
  const [order, setOrder] = useState<DeviceSong[]>([]);
  const [local, setLocal] = useState<LocalSong[]>([]);
  const [busy, setBusy] = useState<string | null>(null);
  const [error, setError] = useState<string | null>(null);
  const [picked, setPicked] = useState<Set<string>>(new Set());
  const [pendingPicked, setPendingPicked] = useState<Set<string>>(new Set());
  const [batch, setBatch] = useState<BatchView | null>(null);
  const [rx64, setRx64] = useState(false);
  const cancel = useRef<AbortController | null>(null);
  const [stats, setStats] = useState<UploadStats | null>(null);
  const [verify, setVerify] = useState<Record<number, string>>({});
  const [replaceFor, setReplaceFor] = useState<number | null>(null);
  const [replaceFallback, setReplaceFallback] = useState<{ id: number; position: number; local: LocalSong } | null>(null);
  const [confirm, setConfirm] = useState<"adopt-unsafe" | "erase" | null>(null);
  const [pendingQueue, setPendingQueue] = useState(() => queue.load(deviceKey));
  const dragId = useRef<number | null>(null);

  useEffect(() => {
    const abort = () => cancel.current?.abort();
    window.addEventListener("pagehide", abort);
    return () => { window.removeEventListener("pagehide", abort); abort(); client.streamRxChunk = 0; };
  }, [client]);

  const linkFailed = useCallback(
    (e: unknown) => {
      if (e instanceof LinkError) {
        setError("The connection to the SP-1 was lost. Songs already finished are safe. Reconnect to continue.");
        onLog(`Link lost: ${e.message}`, "error");
        p.onLinkLost();
        return true;
      }
      return false;
    },
    [onLog, p],
  );

  const refresh = useCallback(async () => {
    const s = await syncDevice(client, cache, deviceKey);
    setSync(s);
    setOrder(s.songs);
    onLog(s.fromCache ? `Library unchanged (generation ${s.info.generation}) — read from cache.` : `Read ${s.songs.length} song(s) from the SP-1.`);
    return s;
  }, [cache, client, deviceKey, onLog]);

  useEffect(() => {
    void (async () => {
      try {
        if (p.screen === "library" || p.screen === "v13-storage") await refresh();
        else setSync({ info: await client.info(), songs: [], selectedSongId: 0, fromCache: false, listed: false, fetched: [] });
      } catch (e) {
        if (!linkFailed(e)) setError(e instanceof Error ? e.message : String(e));
      }
    })();
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [p.screen]);

  useEffect(() => {
    void store.list().then(setLocal);
  }, [store, p.localVersion]);

  const [measuredRates, setMeasuredRates] = useState<MeasuredRates>({ stream: 0, legacy: 0 });
  useEffect(() => { setMeasuredRates(loadRates()); }, []);
  const noteOutcome = (o: typeof client.lastUpload) => {
    if (!o) return;
    setMeasuredRates((r) => { const n = withOutcome(r, o); saveRates(n); return n; });
  };
  useEffect(() => { p.onBusyChange(!!busy); }, [busy, p.onBusyChange]);
  const visibleLocal = visibleLibrarySongs(local);
  const pendingSongs = useMemo(() => pendingUploadSongs(local), [local]);
  const info = sync?.info ?? null;
  const match = useMemo(() => matchSongs(order, local.map((l) => ({ ...batchSongFor(store, l) }))), [order, local, store]);
  const localById = useMemo(() => new Map(local.map((l) => [l.localId, l])), [local]);
  const resumeItems = useMemo(() => resumable(pendingQueue, match.localOnDevice).filter((q) => localById.has(q.localId)), [pendingQueue, match, localById]);
  const selectablePending = pendingSongs.filter((song) => !match.localOnDevice.has(song.localId));
  const selectedPending = selectablePending.filter((song) => pendingPicked.has(song.localId));
  const transferMode = info ? (useFastUpload(client.capabilityFlags, info) ? "stream" : "legacy") : "none";
  const pendingRate = estimateRate(transferMode, measuredRates);
  const pendingSummary = summarizePendingUpload(selectedPending, pendingRate);
  const pendingBlockedReason = info ? batchUploadBlockedReason(selectedPending, info) : null;

  // A restored queue starts ready to send; each newly prepared song joins the
  // current selection without hiding or deselecting earlier pending songs.
  useEffect(() => {
    setPendingPicked((current) => {
      const available = new Set(pendingSongs.map((song) => song.localId));
      const next = new Set([...current].filter((id) => available.has(id)));
      if (p.preparedLocalId && available.has(p.preparedLocalId)) next.add(p.preparedLocalId);
      else if (p.localVersion === 0 && current.size === 0) for (const id of available) next.add(id);
      return next;
    });
  }, [pendingSongs, p.preparedLocalId, p.localVersion]);

  // Reconnect recovers a committed song even if its final reply was lost.
  useEffect(() => {
    const confirmed = local.filter((song) => song.pendingUpload && match.localOnDevice.has(song.localId));
    if (!confirmed.length) return;
    void Promise.all(confirmed.map((song) => completePreparedUpload(store, song.localId)))
      .then(() => store.list()).then(setLocal)
      .catch((e) => onLog(`Could not update the saved library: ${String(e)}`, "warning"));
  }, [local, match, store, onLog]);

  /* ---------- guarded runner ---------- */

  async function act(label: string, fn: () => Promise<void>) {
    if (label === "Upload" || label === "Replace") {
      cancel.current = new AbortController(); client.uploadSignal = cancel.current.signal;
    }
    setBusy(label);
    setError(null);
    try {
      await fn();
    } catch (e) {
      if (e instanceof DOMException && e.name === "AbortError") { setError(null); onLog("Upload cancelled. Finished songs are safe."); return; }
      if (linkFailed(e)) return;
      if (e instanceof LibraryError && e.is("STALE")) {
        setError("The SP-1 changed since it was last read. The list has been refreshed — try again.");
        await refresh().catch(() => {});
      } else if (e instanceof LibraryError && e.is("BUSY")) {
        setError("That song is being replaced by an unfinished upload. Finish or cancel the upload first.");
      } else if (e instanceof LibraryError && e.is("IO")) {
        setError("The SP-1 reported a storage fault. Nothing was changed. Try again; if it repeats, the device storage needs attention.");
      } else setError(e instanceof Error ? e.message : String(e));
      onLog(`${label} failed: ${e instanceof Error ? e.message : String(e)}`, "error");
    } finally {
      setBusy(null);
      setBatch((view) => view ? { ...view, running: false } : null);
      client.uploadSignal = undefined; cancel.current = null;
    }
  }

  /* ---------- storage modes ---------- */

  const upgrade = (flags: number) =>
    act("Upgrade", async () => {
      try {
        const r = await mutate(client, 0, () => client.init(flags));
        onLog(`Song library created (generation ${r.value?.generation ?? r.generation}).${r.value?.firstSongId ? " Your current song is now song 1." : ""}`, "success");
        cache.clear(deviceKey);
        queue.save(deviceKey, []);
        setPendingQueue([]);
        setConfirm(null);
        const i = await client.info();
        p.onScreenChange("library", i);
      } catch (e) {
        if (e instanceof LibraryError && e.is("LEGACY_UNSAFE")) {
          setConfirm("adopt-unsafe");
          return;
        }
        throw e;
      }
    });

  // A freshly flashed SP-1 has nothing to keep: create its library silently.
  const autoStarted = useRef(false);
  useEffect(() => {
    if (p.screen !== "v13-storage" || !p.autoCreate || autoStarted.current) return;
    autoStarted.current = true;
    void upgrade(0);
  });

  if (p.screen === "v13-storage" && p.autoCreate && !error) {
    return (
      <section className="up-card" data-testid="lib-auto-create">
        <div className="up-card__head">
          <span className="up-card__num">2</span>
          <span className="up-card__title">your library</span>
        </div>
        <p className="font-mono text-[12px] text-[var(--ink-dim)]">Reading your library…</p>
      </section>
    );
  }

  if (p.screen === "v13-storage") {
    return (
      <section className="up-card" data-testid="lib-upgrade">
        <div className="up-card__head">
          <span className="up-card__num">2</span>
          <span className="up-card__title">your library</span>
        </div>
        <p className="font-mono text-[12px] leading-relaxed text-[var(--ink-dim)]">
          This SP-1 runs firmware that can hold up to 64 songs in a playlist. Upgrading keeps the song that is on it now, as song 1, and takes a moment.
        </p>
        <p className="mt-2 font-mono text-[12px] leading-relaxed text-[var(--ink)]" data-testid="lib-upgrade-oneway">
          This is one-way: older companion builds and older firmware will no longer manage this SP-1 afterwards.
        </p>
        {confirm === "adopt-unsafe" ? (
          <div className="mt-4 grid gap-3" data-testid="lib-adopt-unsafe">
            <p className="font-mono text-[12px] text-[var(--ink)]">The current song can't be carried over as it is.</p>
            <div className="flex flex-wrap gap-3">
              <button className="st-btn st-btn--primary" disabled={!!busy} onClick={() => void upgrade(0)} data-testid="lib-upgrade-without">
                Upgrade without keeping the current song
              </button>
              <button className="st-btn st-btn--quiet" onClick={() => setConfirm(null)}>Cancel</button>
            </div>
          </div>
        ) : (
          <button className="st-btn st-btn--primary mt-4" disabled={!!busy} onClick={() => void upgrade(INIT_FLAG.ADOPT_LEGACY)} data-testid="lib-upgrade-btn">
            {busy ? <Loader2 size={14} className="animate-spin" /> : null} Upgrade to a song library
          </button>
        )}
        {error && <p className="mt-3 font-mono text-[12px] text-[var(--signal)]">{error}</p>}
      </section>
    );
  }

  if (p.screen === "corrupt") {
    return (
      <section className="up-card" data-testid="lib-corrupt">
        <div className="up-card__head">
          <span className="up-card__num">2</span>
          <span className="up-card__title">your library</span>
        </div>
        <p className="font-mono text-[13px] text-[var(--ink)]">The song library on this SP-1 cannot be read.</p>
        {confirm === "erase" ? (
          <div className="mt-4 grid gap-3">
            <p className="font-mono text-[12px] text-[var(--ink-dim)]">Every song on the SP-1 will be erased. This cannot be undone.</p>
            <div className="flex flex-wrap gap-3">
              <button className="st-btn st-btn--primary" disabled={!!busy} data-testid="lib-erase-confirm" onClick={() => void upgrade(INIT_FLAG.FORCE)}>Erase and start a new library</button>
              <button className="st-btn st-btn--quiet" onClick={() => setConfirm(null)}>Cancel</button>
            </div>
          </div>
        ) : (
          <button className="st-btn st-btn--primary mt-4" data-testid="lib-erase" onClick={() => setConfirm("erase")}>Erase and start a new library</button>
        )}
        {error && <p className="mt-3 font-mono text-[12px] text-[var(--signal)]">{error}</p>}
      </section>
    );
  }

  if (p.screen === "unavailable") {
    return (
      <section className="up-card" data-testid="lib-unavailable">
        <p className="font-mono text-[13px] text-[var(--ink)]">This SP-1's storage can't be used right now. Nothing will be changed.</p>
      </section>
    );
  }

  /* ---------- library ---------- */

  const gen = info?.generation ?? 0;
  const selectedId = sync?.selectedSongId ?? 0;
  const bytes = (b: number) => b * (info?.blockBytes ?? 512);

  const doSelect = (id: number) =>
    act("Select", async () => {
      await client.select(id);
      setSync((s) => (s ? { ...s, selectedSongId: id } : s));
      onLog(`Selected song ${id}. The SP-1 loads it when you disconnect.`, "success");
    });

  const doDelete = (id: number) =>
    act("Delete", async () => {
      const prev = order;
      setOrder(order.filter((s) => s.id !== id));
      try {
        await mutate(client, gen, () => client.remove(gen, id));
      } catch (e) {
        setOrder(prev);
        throw e;
      }
      await refresh();
    });

  const commitOrder = (next: DeviceSong[]) =>
    act("Reorder", async () => {
      const prev = order;
      setOrder(next.map((s, i) => ({ ...s, position: i })));
      try {
        await mutate(client, gen, () => client.reorder(gen, next.map((s) => s.id)));
      } catch (e) {
        setOrder(prev);
        throw e;
      }
      await refresh();
    });

  const move = (from: number, to: number) => {
    if (to < 0 || to >= order.length || from === to) return;
    const next = [...order];
    const [it] = next.splice(from, 1);
    if (it) next.splice(to, 0, it);
    void commitOrder(next);
  };

  const doVerify = (id: number) =>
    act("Verify", async () => {
      const r = await client.verify(id, (v) => setVerify((m) => ({ ...m, [id]: `checking ${v.sectorsDone}/${v.sectorsTotal}` })));
      setVerify((m) => ({ ...m, [id]: r.state === 1 ? "verified ✓" : "damaged — upload it again" }));
    });

  const doReplace = (id: number, l: LocalSong) =>
    act("Replace", async () => {
      setReplaceFor(null);
      try {
        const out = await uploadSong(client, imageFor(store, l), { expectGeneration: gen, replaceSongId: id });
        if (out.stats) setStats(out.stats);
        p.onUploadOutcome(out);
        onLog(`Replaced song ${id} with “${l.title}”.`, "success");
      } catch (e) {
        if (e instanceof LibraryError && e.is("NO_SPACE")) {
          setReplaceFallback({ id, position: order.findIndex((s) => s.id === id), local: l });
          const d = noSpaceDetail(e);
          throw new Error(`${noSpaceMessage(l.blockCount, d.freeBlocks, d.largestFreeBlocks)} The old and new versions can't both fit.`);
        }
        throw e;
      }
      await refresh();
    });

  const doReplaceByDelete = () => {
    const f = replaceFallback;
    if (!f) return;
    void act("Replace", async () => {
      setReplaceFallback(null);
      await mutate(client, gen, () => client.remove(gen, f.id));
      const i = await client.info();
      const out = await uploadSong(client, imageFor(store, f.local), { expectGeneration: i.generation, position: f.position });
      if (out.stats) setStats(out.stats);
      p.onUploadOutcome(out);
      onLog(`Replaced “${f.local.title}”; it now has song ID ${out.songId}.`, "success");
      await refresh();
    });
  };

  const startBatch = (ids: string[]) => {
    const selected = ids.map((id) => localById.get(id)).filter((x): x is LocalSong => !!x);
    const onDevice = new Set(order.map((s) => contentIdHex(s.descriptor.contentId)));
    const needsUpload = selected.filter((song) => !onDevice.has(song.contentIdHex));
    if (!info) {
      setError("The SP-1 storage information is not available yet. Reconnect and try again.");
      return;
    }
    const blocked = batchUploadBlockedReason(needsUpload, info);
    if (blocked) {
      setError(blocked);
      onLog(`Upload not started: ${blocked}`, "warning");
      return;
    }
    return act("Upload", async () => {
      const songs = selected.map((l) => batchSongFor(store, l));
      const t0 = performance.now();
      const rate = new VerifiedRate(t0, pendingRate);
      rate.update(0, t0);
      const view: BatchView = { current: null, songFraction: 0, committedBytes: 0, sentBytes: 0, totalBytes: 0, bytesPerSecond: 0, etaSeconds: null, done: [], skipped: [], stopped: null, running: true };
      setBatch({ ...view });
      const promotions: Promise<void>[] = [];
      let sentBase = 0;
      const onEvent = (e: BatchEvent) => {
        const title = (e.localId && localById.get(e.localId)?.title) || "";
        if (e.kind === "start") sentBase = e.committedBytes;
        if (e.kind === "skipped") view.skipped = [...view.skipped, { title, reason: e.message ?? "" }];
        if (e.kind === "committed") {
          view.done = [...view.done, title];
          if (e.localId) promotions.push(completePreparedUpload(store, e.localId));
          if (client.lastUpload) { p.onUploadOutcome(client.lastUpload); noteOutcome(client.lastUpload); }
        }
        if (e.kind === "stopped") view.stopped = e.message ?? "stopped";
        view.current = e.kind === "start" || e.kind === "progress" ? title : view.current;
        view.totalBytes = e.totalBytes;
        view.committedBytes = e.committedBytes;
        const sent = e.kind === "progress" ? sentBase + (e.songBytesSent ?? 0) : e.committedBytes;
        view.sentBytes = sent;
        view.bytesPerSecond = rate.update(sent, performance.now());
        view.etaSeconds = view.bytesPerSecond > 0 ? (view.totalBytes - sent) / view.bytesPerSecond : null;
        const song = e.localId ? songs.find((s) => s.localId === e.localId) : undefined;
        view.songFraction = song && e.kind === "progress" ? (e.songBytesSent ?? 0) / (song.blockCount * 512) : 0;
        setBatch({ ...view });
      };
      const res = await runBatch(client, songs, {
        key: deviceKey, queue, generation: gen, freeBlocks: info.freeBlocks,
        onDevice, onEvent,
      });
      await Promise.all(promotions);
      // Already-on-device recovery is also a confirmed completed image.
      for (const skipped of res.skipped) {
        if (skipped.reason === "already on device") await completePreparedUpload(store, skipped.localId);
      }
      setLocal(await store.list());
      if (res.stats) setStats(res.stats);
      if (client.lastUpload) p.onUploadOutcome(client.lastUpload);
      const completedRate = client.lastUpload?.xstats?.totalBytesPerSecond ?? client.lastUpload?.stats?.bytesPerSecond;
      setBatch({ ...view, running: false, bytesPerSecond: completedRate || view.bytesPerSecond });
      setPicked(new Set());
      setPendingQueue(queue.load(deviceKey));
      onLog(`Upload finished: ${res.committed.length} added, ${res.skipped.length} skipped${res.stopped ? `, stopped: ${res.stopped}` : ""}.`, res.stopped ? "warning" : "success");
      if (res.stopped && !(await client.rawLink.ping())) throw new LinkError("the SP-1 left transfer mode");
      await refresh();
    });
  };

  const removeLocal = (id: string) => void store.remove(id).then(() => store.list().then(setLocal));

  const removePending = (id: string) => {
    if (busy) return;
    setPendingPicked((current) => {
      const next = new Set(current);
      next.delete(id);
      return next;
    });
    void store.remove(id).then(() => {
      const remaining = queue.load(deviceKey).filter((item) => item.localId !== id);
      queue.save(deviceKey, remaining);
      setPendingQueue(remaining);
      return store.list();
    }).then(setLocal).catch((e) => {
      setError(e instanceof Error ? e.message : String(e));
    });
  };

  const usedPct = info && info.totalBlocks ? (info.usedBlocks / info.totalBlocks) * 100 : 0;

  return (
    <>
      <section className="up-card" data-testid="lib-device">
        <div className="up-card__head">
          <span className="up-card__num">2</span>
          <span className="up-card__title">your library</span>
          <span className="up-state" data-on>
            <i />
            {info ? `${info.songCount} / ${info.maxSongs} songs` : "reading"}
          </span>
        </div>

        {info && (
          <div data-testid="lib-storage" className="font-mono text-[12px] text-[var(--ink-dim)]">
            <p className="text-[var(--ink)]">{fmtSize(bytes(info.freeBlocks))} free</p>
            <div className="mt-2 h-2 w-full overflow-hidden rounded-sm border border-[var(--ink-faint)]">
              <div className="h-full bg-[var(--ink)]" style={{ width: `${usedPct}%` }} />
            </div>
            <p className="mt-2">
              {fmtSize(bytes(info.usedBlocks))} used of {fmtSize(bytes(info.totalBlocks))} · largest song that fits {fmtSize(bytes(info.largestFreeBlocks))}
            </p>
          </div>
        )}

        <p className="mt-4 font-mono text-[11px] uppercase tracking-[0.16em] text-[var(--ink-faint)]">
          playlist · drag to reorder · reordering is instant, no audio is re-sent
        </p>
        {order.length === 0 ? (
          <p className="mt-3 font-mono text-[12px] text-[var(--ink-dim)]" data-testid="lib-empty">No songs on the SP-1 yet. Add some below.</p>
        ) : (
          <ol className="mt-2 grid gap-2" data-testid="lib-playlist">
            {order.map((s, i) => {
              const d = s.descriptor;
              const loc = match.deviceToLocal.get(s.id);
              const bpm = descriptorBpm(d);
              const sel = s.id === selectedId;
              return (
                <li
                  key={s.id}
                  draggable={!busy}
                  onDragStart={() => (dragId.current = s.id)}
                  onDragOver={(e) => e.preventDefault()}
                  onDrop={(e) => {
                    e.preventDefault();
                    const from = order.findIndex((x) => x.id === dragId.current);
                    dragId.current = null;
                    if (from >= 0) move(from, i);
                  }}
                  data-testid="lib-row"
                  data-selected={sel}
                  className="grid grid-cols-[auto_minmax(0,1fr)] gap-x-3 gap-y-2 border p-3 sm:grid-cols-[auto_minmax(0,1fr)_auto]"
                  style={{ borderColor: sel ? "var(--ink)" : "var(--ink-faint)" }}
                >
                  <span className="flex items-center gap-1 font-mono text-[12px] text-[var(--ink-faint)]">
                    <GripVertical size={14} className="cursor-grab" aria-hidden />
                    {i + 1}
                  </span>
                  <div className="min-w-0 font-mono">
                    <p className="truncate text-[13px] text-[var(--ink)]">
                      {sel && <span className="mr-2 text-[var(--signal)]" data-testid="lib-selected">● selected</span>}
                      {d.title || "untitled"}
                    </p>
                    <p className="truncate text-[11px] text-[var(--ink-dim)]">
                      {d.artist ? `${d.artist} · ` : ""}{dur(descriptorDurationSeconds(d))} · {bpm ? `${bpm.toFixed(1)} BPM · ` : ""}{fmtSize(bytes(d.blockCount))}
                      {" · "}{loc ? "in your library" : "device only"}
                      {verify[s.id] ? ` · ${verify[s.id]}` : ""}
                    </p>
                  </div>
                  <div className="col-span-2 flex flex-wrap gap-2 sm:col-span-1 sm:justify-end">
                    <button className="st-btn st-btn--quiet" aria-label={`Move ${d.title} up`} disabled={!!busy || i === 0} onClick={() => move(i, i - 1)}><ArrowUp size={12} /></button>
                    <button className="st-btn st-btn--quiet" aria-label={`Move ${d.title} down`} disabled={!!busy || i === order.length - 1} onClick={() => move(i, i + 1)}><ArrowDown size={12} /></button>
                    <button className="st-btn st-btn--quiet" disabled={!!busy || sel} onClick={() => void doSelect(s.id)}>Select</button>
                    <button className="st-btn st-btn--quiet" disabled={!!busy || visibleLocal.length === 0} onClick={() => setReplaceFor(replaceFor === s.id ? null : s.id)}>Replace…</button>
                    <button className="st-btn st-btn--quiet" disabled={!!busy} onClick={() => void doVerify(s.id)}>Verify</button>
                    <button className="st-btn st-btn--quiet" disabled={!!busy} onClick={() => void doDelete(s.id)}>Delete</button>
                  </div>
                  {replaceFor === s.id && (
                    <div className="col-span-full grid gap-1 font-mono text-[12px]" data-testid="lib-replace-picker">
                      <p className="text-[var(--ink-dim)]">Replace with (keeps its place in the playlist):</p>
                      {visibleLocal.map((l) => (
                        <button key={l.localId} className="st-btn st-btn--quiet text-left" onClick={() => void doReplace(s.id, l)}>{l.title || "untitled"} · {fmtSize(l.blockCount * 512)}</button>
                      ))}
                    </div>
                  )}
                </li>
              );
            })}
          </ol>
        )}
        {replaceFallback && (
          <div className="mt-3 flex flex-wrap items-center gap-3 font-mono text-[12px]" data-testid="lib-replace-fallback">
            <span className="text-[var(--ink-dim)]">Delete the current version first? The song gets a new ID.</span>
            <button className="st-btn st-btn--primary" onClick={doReplaceByDelete}>Delete the current version first</button>
            <button className="st-btn st-btn--quiet" onClick={() => setReplaceFallback(null)}>Cancel</button>
          </div>
        )}
        {busy && !batch?.running && (
          <p className="mt-3 flex items-center gap-2 font-mono text-[12px] text-[var(--ink)]"><Loader2 size={12} className="animate-spin" />{busy}…</p>
        )}
        {error && <p className="mt-3 font-mono text-[12px] text-[var(--signal)]" data-testid="lib-error">{error}</p>}
      </section>

      <section hidden className="up-card" data-testid="lib-local">
        <div className="up-card__head">
          <span className="up-card__title">your song library</span>
          <span className="font-mono text-[11px] text-[var(--ink-faint)]">saved on this computer</span>
        </div>
        {resumeItems.length > 0 && !batch?.running && (
          <div className="mb-4 flex flex-wrap items-center gap-3 border border-[var(--ink)] p-3 font-mono text-[12px]" data-testid="lib-resume">
            <span className="text-[var(--ink)]">Resume: {resumeItems.length} song{resumeItems.length === 1 ? "" : "s"} left</span>
            <button className="st-btn st-btn--primary" disabled={!!busy} onClick={() => void startBatch(resumeItems.map((q) => q.localId))}>Resume upload</button>
            <button className="st-btn st-btn--quiet" onClick={() => { queue.save(deviceKey, []); setPendingQueue([]); }}>Discard</button>
          </div>
        )}
        {visibleLocal.length === 0 ? (
          <p className="font-mono text-[12px] text-[var(--ink-dim)]" data-testid="lib-local-empty">Songs appear here after they have been fully added to the SP-1.</p>
        ) : (
          <ul className="grid gap-2">
            {visibleLocal.map((l) => {
              const on = match.localOnDevice.has(l.localId);
              const blocked = info ? addBlockedReason(l.blockCount, info) : null;
              return (
                <li key={l.localId} className="grid grid-cols-[auto_minmax(0,1fr)_auto] items-center gap-3 font-mono text-[12px]" data-testid="lib-local-row">
                  <input
                    type="checkbox"
                    aria-label={`Add ${l.title}`}
                    disabled={on || !!blocked || !!busy}
                    checked={picked.has(l.localId)}
                    onChange={(e) => setPicked((s) => { const n = new Set(s); if (e.target.checked) n.add(l.localId); else n.delete(l.localId); return n; })}
                  />
                  <div className="min-w-0">
                    <p className="truncate text-[var(--ink)]">{l.title || "untitled"}</p>
                    <p className="truncate text-[11px] text-[var(--ink-dim)]">
                      {dur(l.durationSeconds)} · {l.bpm ? `${l.bpm.toFixed(1)} BPM · ` : ""}{fmtSize(l.blockCount * 512)} · {on ? "on this device" : blocked ?? "not on this device"}
                    </p>
                  </div>
                  <button className="st-btn st-btn--quiet" disabled={!!busy} onClick={() => removeLocal(l.localId)} aria-label={`Remove ${l.title} from this computer`}>Remove</button>
                </li>
              );
            })}
          </ul>
        )}
        {visibleLocal.some((song) => !match.localOnDevice.has(song.localId)) && <button
          className="st-btn st-btn--primary mt-4"
          data-testid="lib-add"
          disabled={picked.size === 0 || !!busy}
          onClick={() => void startBatch([...picked])}
        >
          Add {picked.size || ""} song{picked.size === 1 ? "" : "s"} to the SP-1
        </button>}

      </section>

      {p.uploadTarget && createPortal(
        <div className="mt-4" data-testid="lib-prepared-upload">
          {resumeItems.length > 0 && !batch?.running && (
            <div className="mb-4 flex flex-wrap items-center gap-3 border border-[var(--ink)] p-3 font-mono text-[12px]" data-testid="lib-resume-visible">
              <span className="min-w-0 flex-1 text-[var(--ink)]">Interrupted upload: {resumeItems.length} song{resumeItems.length === 1 ? "" : "s"} left</span>
              <button className="st-btn st-btn--primary" data-testid="lib-resume-upload" disabled={!!busy || !info} onClick={() => void startBatch(resumeItems.map((q) => q.localId))}>Resume upload</button>
              <button className="st-btn st-btn--quiet" disabled={!!busy} onClick={() => { queue.save(deviceKey, []); setPendingQueue([]); }}>Discard recovery queue</button>
            </div>
          )}
          {pendingSongs.length > 0 && (
            <div className="grid gap-3" data-testid="lib-pending-queue">
              <div className="flex flex-wrap items-center justify-between gap-2">
                <p className="m-0 font-mono text-[11px] uppercase tracking-[0.16em] text-[var(--ink-faint)]">
                  {pendingSongs.length} prepared song{pendingSongs.length === 1 ? "" : "s"} awaiting upload
                </p>
                <div className="flex gap-2">
                  <button className="st-btn st-btn--quiet" data-testid="lib-pending-select-all" disabled={!!busy || selectablePending.length === 0} onClick={() => setPendingPicked(new Set(selectablePending.map((song) => song.localId)))}>Select All</button>
                  <button className="st-btn st-btn--quiet" data-testid="lib-pending-clear" disabled={!!busy || pendingPicked.size === 0} onClick={() => setPendingPicked(new Set())}>Clear</button>
                </div>
              </div>
              <ul className="m-0 grid list-none gap-2 p-0">
                {pendingSongs.map((song) => {
                  const on = match.localOnDevice.has(song.localId);
                  return (
                    <li key={song.localId} className="grid grid-cols-[auto_minmax(0,1fr)] gap-x-3 gap-y-2 border border-[var(--bench-line)] p-3 sm:grid-cols-[auto_minmax(0,1fr)_auto] sm:items-center" data-testid="lib-pending-row">
                      <input
                        type="checkbox"
                        aria-label={`Select ${song.title || "untitled"} for upload`}
                        disabled={on || !!busy}
                        checked={!on && pendingPicked.has(song.localId)}
                        onChange={(e) => setPendingPicked((current) => {
                          const next = new Set(current);
                          if (e.target.checked) next.add(song.localId);
                          else next.delete(song.localId);
                          return next;
                        })}
                      />
                      <div className="min-w-0 font-mono">
                        <p className="m-0 truncate text-[13px] text-[var(--ink)]">{song.title || "untitled"}</p>
                        <p className="m-0 mt-1 truncate text-[11px] text-[var(--ink-dim)]">
                          {dur(song.durationSeconds)} · {song.bpm ? `${song.bpm.toFixed(1)} BPM · ` : ""}{fmtSize(song.blockCount * 512)}{on ? " · on this SP-1" : ""}
                        </p>
                      </div>
                      <button className="st-btn st-btn--quiet col-start-2 justify-self-start sm:col-start-auto" disabled={!!busy} onClick={() => removePending(song.localId)} aria-label={`Remove ${song.title || "untitled"} from pending uploads`}>Remove</button>
                    </li>
                  );
                })}
              </ul>
              {selectedPending.length > 0 && (
                <p className="m-0 font-mono text-[12px] text-[var(--ink-dim)]" data-testid="lib-pending-summary">
                  Selected: {fmtSize(pendingSummary.totalBytes)} · estimated transfer time {pendingSummary.estimatedSeconds === null ? "—" : dur(Math.ceil(pendingSummary.estimatedSeconds))}
                </p>
              )}
              <button
                className="st-btn st-btn--primary justify-self-start"
                data-testid="lib-prepared-add"
                disabled={!!busy || !info || selectedPending.length === 0 || !!pendingBlockedReason}
                onClick={() => void startBatch(selectedPending.map((song) => song.localId))}
              >
                {busy === "Upload" ? "Uploading…" : selectedPending.length > 0 ? `Upload ${selectedPending.length} Song${selectedPending.length === 1 ? "" : "s"}` : "Upload Songs"}
              </button>
              {pendingBlockedReason && <p className="m-0 font-mono text-[12px] text-[var(--signal)]" data-testid="lib-pending-blocked">{pendingBlockedReason}</p>}
            </div>
          )}
          {error && <p className="mt-2 font-mono text-[12px] text-[var(--signal)]">{error}</p>}
        {batch && (
          <div className="mt-4 grid gap-2 font-mono text-[12px]" data-testid="lib-batch">
            <div className="h-2 w-full overflow-hidden border border-[var(--ink-faint)]">
              <div className="h-full bg-[var(--ink)]" style={{ width: `${batch.totalBytes ? (batch.sentBytes / batch.totalBytes) * 100 : 0}%` }} />
            </div>
            <p className="text-[var(--ink)]">
              {batch.running ? `Sending “${batch.current ?? ""}” · ${Math.round(batch.songFraction * 100)}%` : batch.stopped ? `Stopped: ${batch.stopped}` : "All done"}
            </p>
            <p className="text-[var(--ink-dim)]" data-testid="lib-batch-rate">
              {fmtSize(batch.sentBytes)} of {fmtSize(batch.totalBytes)} · {formatSize(batch.bytesPerSecond)}/s
              {batch.running && batch.etaSeconds !== null ? ` · ${dur(batch.etaSeconds)} left` : ""}
            </p>
            {batch.running && <Button variant="ghost" size="sm" className="st-btn st-btn--quiet justify-self-start" onClick={() => cancel.current?.abort()}>Cancel upload</Button>}
            {batch.done.length > 0 && <p className="text-[var(--ink-dim)]">Added: {batch.done.join(", ")}</p>}
            {batch.skipped.map((s, i) => <p key={i} className="text-[var(--ink-dim)]">Skipped “{s.title}”: {s.reason}</p>)}
          </div>
        )}

        </div>, p.uploadTarget)}

      <details hidden className="up-card" data-testid="lib-diagnostics">
        <summary className="cursor-pointer font-mono text-[13px] uppercase tracking-[0.18em] text-[var(--ink)]">library diagnostics</summary>
        {info && (
          <div className="mt-3 grid gap-1 font-mono text-[11px] text-[var(--ink-dim)]">
            <p>firmware build {info.buildTag} · library protocol v{info.libProtoVersion} · storage mode {info.mode} (library)</p>
            <p>generation {info.generation} · pool {info.poolStartBlock}+{info.totalBlocks} blocks · device {info.deviceBlocks} blocks · next song ID {info.nextSongId}</p>
            <p>sync: {sync?.fromCache ? "cache hit" : `listed, fetched ${sync?.fetched.length ?? 0} descriptor(s)`}</p>
            <label className="mt-2 flex items-center gap-2">
              <input type="checkbox" checked={rx64} disabled={!!busy} onChange={e => { setRx64(e.target.checked); client.streamRxChunk = e.target.checked ? 64 : 0; }} />
              USB receive: 64-byte transfers (A/B test)
            </label>
            {stats ? (
              <p data-testid="lib-stats">
                last upload: {stats.sectorsOk} sectors · {stats.retries} retries · {stats.errors} errors · {stats.elapsedMs} ms ({stats.rxMs} rx / {stats.writeMs} write / {stats.verifyMs} verify) · slowest {stats.maxSectorMs} ms · {(stats.bytesPerSecond / 1024).toFixed(0)} KiB/s
              </p>
            ) : (
              <p>no upload this session</p>
            )}
          </div>
        )}
      </details>
    </>
  );
}
