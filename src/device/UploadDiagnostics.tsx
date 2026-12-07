import { useState } from "react";
import { ClipboardCopy } from "lucide-react";
import { Button } from "@/components/ui/button";
import { uploadReport } from "@/sp1/library/stream";
import { XSTATS_KEYS, type XStats } from "@/sp1/library/frame";
import type { UploadOutcome } from "@/sp1/library/flows";

const PATH_LABEL = {
  st79: "ST79 streaming only",
  "mixed-st79-u": "ST79 prefix + verified-sector U",
  u: "Verified-sector U only",
  unknown: "Not established",
} as const;

const X_LABEL: Record<(typeof XSTATS_KEYS)[number], string> = {
  mode: "transfer mode (1=U, 2=ST79)",
  sectors: "ST79 sectors",
  bursts: "bursts",
  resends: "device resends",
  dropped: "dropped frames",
  rxWaits: "receive waits",
  rxCalls: "receive calls",
  rxBytes: "receive bytes",
  rxUs: "receiving",
  writeUs: "writing",
  readUs: "read-back",
  crcUs: "verification CRC",
  hashUs: "stem checksums",
  ackUs: "acknowledging",
  idleUs: "waiting for data",
  streamMs: "stream duration",
  burstMaxUs: "longest burst",
  commitMs: "commit duration",
  totalMs: "device total duration",
  rxChunk: "USB receive chunk",
  writeRetries: "device write retries",
  blocks: "512-byte blocks",
  streamBytesPerSecond: "stream throughput",
  totalBytesPerSecond: "device sustained throughput",
};

function xValue(key: keyof XStats, value: number): string {
  if (key.endsWith("Us")) return `${value.toLocaleString()} µs`;
  if (key.endsWith("Ms")) return `${value.toLocaleString()} ms`;
  if (key.endsWith("BytesPerSecond")) return `${(value / 1000).toFixed(1)} kB/s`;
  if (key === "rxChunk" || key === "rxBytes") return `${value.toLocaleString()} bytes`;
  return value.toLocaleString();
}

export function UploadDiagnostics({ outcome, savedAt, deviceKey }: {
  outcome: UploadOutcome;
  savedAt?: string;
  deviceKey?: string;
}) {
  const [copyState, setCopyState] = useState("");
  const x = outcome.xstats, host = outcome.companion;
  const rate = (n: number) => `${(n / 1000).toFixed(1)} kB/s · ${(n / 1000000).toFixed(3)} MB/s`;
  const lastNegotiation = host.negotiations.at(-1);
  return (
    <div className="grid gap-4 break-words font-mono text-[11px] text-[var(--ink-dim)]" data-testid="lib-xstats">
      <div className="grid gap-2">
        <p className="font-mono text-[14px] text-[var(--ink)]" data-testid="upload-transfer-path">
          {PATH_LABEL[host.transferPath]}
        </p>
        <p data-testid="upload-wall-rate">
          Actual end-to-end (BEGIN → COMMIT): <span className="text-[var(--ink)]">{rate(host.wallBytesPerSecond)}</span>
          {" · "}{host.wallMs.toFixed(0)} ms · {host.songBytes.toLocaleString()} bytes
        </p>
        <p data-testid="upload-window">
          Negotiated window: <span className="text-[var(--ink)]">{host.negotiatedWindow ?? "not negotiated"}</span>
          {lastNegotiation ? ` sectors · stream v${lastNegotiation.streamVersion} · burst ${lastNegotiation.burst} · RX ${lastNegotiation.rxChunk} bytes` : ""}
        </p>
        <p data-testid="upload-retransmissions">
          Retransmissions: companion {host.resends} · U retries {host.uRetries}
          {x ? ` · device ${x.resends} · dropped ${x.dropped} · write retries ${x.writeRetries}` : ""}
        </p>
        <p data-testid="upload-fallbacks">
          U fallback: {host.fellBackToU ? "yes" : "no"}
          {host.fallbacks.length > 0 && (
            <span className="mt-1 block">
              {host.fallbacks.map((f, i) => <span className="block" key={`${f.fromSeq}-${i}`}>sector {f.fromSeq}: {f.reason}</span>)}
            </span>
          )}
        </p>
        {savedAt && <p>Saved {savedAt}{deviceKey ? ` · ${deviceKey}` : ""} · retained on this computer</p>}
      </div>

      <div>
        <p className="mb-2 uppercase tracking-[0.14em] text-[var(--ink)]">All XSTATS measurements</p>
        {x ? (
          <dl className="grid grid-cols-[minmax(0,1fr)_auto] gap-x-3 gap-y-1" data-testid="xstats-all">
            {XSTATS_KEYS.map(k => (
              <div className="contents" key={k} data-xstat={k}>
                <dt>{X_LABEL[k]} <span className="text-[var(--ink-faint)]">[{k}]</span></dt>
                <dd className="text-right text-[var(--ink)]">{xValue(k, x[k])}</dd>
              </div>
            ))}
          </dl>
        ) : <p data-testid="xstats-unavailable">XSTATS unavailable for this upload. Companion measurements above are still valid.</p>}
      </div>

      <p>
        Companion counters: queries {host.queries} · resends {host.resends} · ACK resync {host.ackResyncBytes} bytes · cache fills {host.cacheFillMs.toFixed(1)} ms · ST79 max verified nextSeq {host.st79MaxNextSeq} · U sectors {host.uSectors}
      </p>

      <div className="flex flex-wrap items-center gap-3">
        <Button className="st-btn st-btn--primary" data-testid="copy-upload-report" onClick={async () => {
          try {
            await navigator.clipboard.writeText(uploadReport(outcome, navigator.userAgent, savedAt));
            setCopyState("Copied — includes XSTATS, negotiation, path, fallbacks and throughput");
          } catch { setCopyState("Clipboard unavailable"); }
        }}><ClipboardCopy size={14} />Copy upload report</Button>
        <span role="status" className="text-[var(--ink)]">{copyState}</span>
      </div>
    </div>
  );
}
