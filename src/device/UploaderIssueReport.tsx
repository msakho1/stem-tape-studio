import { useState } from "react";
import { useMutation } from "@tanstack/react-query";
import { useServerFn } from "@tanstack/react-start";
import { Send } from "lucide-react";
import { Dialog, DialogContent, DialogDescription, DialogTitle } from "@/components/ui/dialog";
import { submitUploaderReport } from "@/lib/contact.functions";
import { sanitizeReport } from "@/contact/sanitizeReport";
import { uploaderReportSchema } from "@/contact/schema";

const field = "mt-1 w-full border border-[var(--bench-line)] bg-transparent px-3 py-2 font-mono text-[12px] text-[var(--ink)] outline-hidden focus:border-[var(--ink)]";
const label = "grid font-mono text-[11px] uppercase tracking-[0.14em] text-[var(--ink-dim)]";

/** Uploader-only issue report. Nothing is sent until the user presses Submit. */
export function UploaderIssueReport({ buildReport }: { buildReport: () => unknown }) {
  const [open, setOpen] = useState(false);
  const [report, setReport] = useState("");
  const [review, setReview] = useState(false);
  const [description, setDescription] = useState("");
  const [email, setEmail] = useState("");
  const [error, setError] = useState<string | null>(null);
  const [sentId, setSentId] = useState<string | null>(null);
  const submit = useServerFn(submitUploaderReport);
  const mutation = useMutation({ mutationFn: submit });

  const openDialog = () => {
    setReport(JSON.stringify(sanitizeReport(buildReport()), null, 2));
    setReview(false); setError(null); setSentId(null); setOpen(true);
  };

  const onSubmit = (e: React.FormEvent<HTMLFormElement>) => {
    e.preventDefault();
    const website = String(new FormData(e.currentTarget).get("website") ?? "");
    const parsed = uploaderReportSchema.safeParse({ description, email, report, website });
    if (!parsed.success) { setError(parsed.error.issues[0]?.message ?? "Check the form."); return; }
    setError(null);
    mutation.mutate({ data: parsed.data }, {
      onSuccess: (r) => { if (r.ok) { setSentId(r.id); setDescription(""); } else setError(r.message); },
      onError: () => setError("Your report could not be sent. Please try again."),
    });
  };

  return (
    <details className="up-card" data-testid="issue-report">
      <summary className="cursor-pointer font-mono text-[13px] uppercase tracking-[0.18em] text-[var(--ink)]">Experiencing an upload issue?</summary>
      <p className="mt-3 font-mono text-[11px] leading-relaxed text-[var(--ink-dim)]">
        If you’re experiencing issues with audio preparation, device connectivity or song transfers, submit a diagnostic report to help us identify and resolve the issue. Your audio files are never included.
      </p>
      <button type="button" className="up-act mt-4 uppercase" data-testid="open-issue-report" onClick={openDialog}>
        <Send size={15} strokeWidth={1.4} />
        Submit diagnostic report to STEM TAPE
      </button>

      <Dialog open={open} onOpenChange={setOpen}>
        <DialogContent className="max-h-[90vh] overflow-y-auto rounded-none border-[var(--bench-line)] bg-[var(--bench)] font-mono text-[var(--ink)]" data-testid="issue-dialog">
          <DialogTitle className="font-mono text-[13px] uppercase tracking-[0.18em]">Report an upload issue</DialogTitle>
          {sentId ? (
            <div data-testid="issue-sent" className="grid gap-3 text-[12px] leading-relaxed">
              <p>Report received. Thank you — it has been delivered to STEM TAPE with your diagnostic report.</p>
              <p className="text-[var(--ink-faint)]">Reference {sentId.slice(0, 8)}</p>
              <button type="button" className="up-act" onClick={() => setOpen(false)}>Close</button>
            </div>
          ) : (
            <form onSubmit={onSubmit} className="grid gap-4">
              <DialogDescription className="font-mono text-[11px] leading-relaxed text-[var(--ink-dim)]">
                Only sent when you press Submit. File names, song titles and audio are removed from the report.
              </DialogDescription>
              <label className={label}>Description of the issue
                <textarea data-testid="issue-description" required maxLength={5000} rows={5} value={description} onChange={(e) => setDescription(e.target.value)} className={field} />
              </label>
              <label className={label}>Email for follow-up (optional)
                <input data-testid="issue-email" type="email" autoComplete="email" maxLength={254} value={email} onChange={(e) => setEmail(e.target.value)} className={field} />
              </label>
              <input name="website" tabIndex={-1} autoComplete="off" aria-hidden="true" className="hidden" />
              <div className="grid gap-2 text-[11px] text-[var(--ink-dim)]">
                <div className="flex items-center justify-between gap-3">
                  <span>Diagnostic report attached · {(new Blob([report]).size / 1000).toFixed(1)} KB</span>
                  <button type="button" className="underline" data-testid="issue-review" onClick={() => setReview((v) => !v)}>{review ? "hide contents" : "review contents"}</button>
                </div>
                {review && (
                  <pre data-testid="issue-report-contents" className="max-h-[240px] overflow-auto whitespace-pre-wrap break-words border border-[var(--bench-line)] p-2 text-[10px]">{report}</pre>
                )}
              </div>
              <button type="submit" data-testid="issue-submit" disabled={mutation.isPending} className="bg-[var(--ink)] px-4 py-4 text-[11px] uppercase tracking-[0.18em] text-[var(--bench)] disabled:opacity-40">
                {mutation.isPending ? "Sending…" : "Submit report"}
              </button>
              {error && <p role="alert" className="text-xs">{error}</p>}
            </form>
          )}
        </DialogContent>
      </Dialog>
    </details>
  );
}
