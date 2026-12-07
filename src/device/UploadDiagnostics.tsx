import { useState } from "react";
import { ClipboardCopy } from "lucide-react";
import { Button } from "@/components/ui/button";
import { uploadReport } from "@/sp1/library/stream";
import type { UploadOutcome } from "@/sp1/library/flows";

export function UploadDiagnostics({ outcome }: { outcome: UploadOutcome }) {
  const [copyState, setCopyState] = useState("");
  const x = outcome.xstats, host = outcome.companion;
  const rate = (n: number) => `${(n / 1000).toFixed(1)} KB/s · ${(n / 1000000).toFixed(3)} MB/s`;
  return (
    <div className="mt-3 grid gap-2 break-words font-mono text-[11px] text-[var(--ink-dim)]" data-testid="lib-xstats">
      {x && <>
        <p className="text-[var(--ink)]">Measured by the SP-1: {rate(x.totalBytesPerSecond)} sustained · {x.totalMs} ms total</p>
        <p>{x.mode === 2 ? "fast transfer" : "verified-sector transfer"} · stream {rate(x.streamBytesPerSecond)} · commit {x.commitMs} ms</p>
        <dl className="grid grid-cols-[1fr_auto] gap-x-3 gap-y-1">
          {(["writeUs", "readUs", "crcUs", "hashUs", "ackUs", "idleUs", "rxUs"] as const).map(k => (
            <div className="contents" key={k}>
              <dt>{({writeUs:"writing",readUs:"read-back",crcUs:"verification CRC",hashUs:"stem checksums",ackUs:"acknowledging",idleUs:"waiting for data",rxUs:"receiving"})[k]}</dt>
              <dd>{x[k]} µs · {x.streamMs > 0 ? (x[k] / (x.streamMs * 10)).toFixed(1) : "0.0"}%</dd>
            </div>
          ))}
        </dl>
        <p>mode {x.mode} · sectors {x.sectors} · bursts {x.bursts} · resends {x.resends} · dropped {x.dropped} · rx waits {x.rxWaits} · write retries {x.writeRetries} · longest burst {x.burstMaxUs} µs · rx chunk {x.rxChunk}</p>
      </>}
      <p>Companion: {rate(host.wallBytesPerSecond)} · {host.wallMs.toFixed(0)} ms · queries {host.queries} · resends {host.resends} · ACK resync {host.ackResyncBytes} bytes · cache fills {host.cacheFillMs.toFixed(1)} ms · U fallback {host.fellBackToU ? "yes" : "no"}</p>
      <div className="flex flex-wrap items-center gap-2">
        <Button variant="ghost" size="sm" className="st-btn st-btn--quiet" onClick={async () => {
          try { await navigator.clipboard.writeText(uploadReport(outcome, navigator.userAgent)); setCopyState("Copied"); }
          catch { setCopyState("Clipboard unavailable"); }
        }}><ClipboardCopy size={12} />Copy upload report</Button>
        <span role="status">{copyState}</span>
      </div>
    </div>
  );
}