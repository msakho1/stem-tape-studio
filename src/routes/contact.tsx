import { createFileRoute } from "@tanstack/react-router";
import { useState } from "react";
import { useMutation } from "@tanstack/react-query";
import { useServerFn } from "@tanstack/react-start";
import { SiteHeader } from "@/components/SiteHeader";
import { submitContact } from "@/lib/contact.functions";

export const Route = createFileRoute("/contact")({
  staticData: { sitemap: true },
  component: ContactPage,
  head: () => ({ meta: [
    { title: "Report a Bug / Contact — STEM TAPE" },
    { name: "description", content: "Report a bug or send a message to the STEM TAPE project. Tell us what happened and we will reply by email." },
    { property: "og:title", content: "Report a Bug / Contact — STEM TAPE" },
    { property: "og:description", content: "Report a bug or send a message to the STEM TAPE project. Tell us what happened and we will reply by email." },
    { property: "og:type", content: "website" },
    { name: "twitter:card", content: "summary" },
  ] }),
});

const input = "mt-2 w-full border border-[var(--bench-line)] bg-[var(--bench)] px-3 py-3 font-mono text-sm normal-case tracking-normal";
const label = "font-mono text-[10px] uppercase tracking-[0.12em]";

function ContactPage() {
  const [kind, setKind] = useState<"bug" | "contact">("bug");
  const [error, setError] = useState("");
  const [sent, setSent] = useState(false);
  const call = useServerFn(submitContact);
  const mutation = useMutation({ mutationFn: call });

  async function submit(event: React.FormEvent<HTMLFormElement>) {
    event.preventDefault(); setError("");
    const f = new FormData(event.currentTarget);
    try {
      const r = await mutation.mutateAsync({ data: {
        kind, name: String(f.get("name") ?? ""), email: String(f.get("email") ?? ""),
        message: String(f.get("message") ?? ""), context: String(f.get("context") ?? ""), website: String(f.get("website") ?? ""),
      } });
      if (!r.ok) { setError(r.message); return; }
      setSent(true);
    } catch { setError("Check your email address and message, then try again."); }
  }

  return <div className="min-h-screen">
    <SiteHeader active="about" />
    <main className="mx-auto w-full max-w-[600px] px-4 pb-20 pt-8 font-mono text-[var(--ink)]">
      <p className="st-section__title">report a bug / contact</p>
      <h1 className="mt-4 text-2xl uppercase tracking-[0.06em]">Tell us what happened.</h1>
      {sent ? <p role="status" className="mt-8 border border-[var(--bench-line)] p-4 text-sm">Thanks — your message was received.</p> :
      <form onSubmit={submit} className="mt-8 grid gap-4">
        <fieldset className="grid grid-cols-2 gap-3" aria-label="Message type">
          {(["bug", "contact"] as const).map(k => <button key={k} type="button" aria-pressed={kind === k} onClick={() => setKind(k)}
            className="border border-[var(--bench-line)] p-3 text-[11px] uppercase tracking-[0.14em] aria-pressed:border-[var(--ink)] aria-pressed:bg-[var(--ink)] aria-pressed:text-[var(--bench)]">{k === "bug" ? "Report a bug" : "Contact"}</button>)}
        </fieldset>
        <label className={label}>Name (optional)<input name="name" autoComplete="name" maxLength={100} className={input}/></label>
        <label className={label}>Email<input name="email" type="email" autoComplete="email" required maxLength={254} className={input}/></label>
        <label className={label}>Message<textarea name="message" required maxLength={5000} rows={6} className={input}/></label>
        {kind === "bug" && <label className={label}>Firmware version / browser (optional)<input name="context" maxLength={500} placeholder="e.g. st79, Chrome on Mac" className={input}/></label>}
        <input name="website" tabIndex={-1} autoComplete="off" aria-hidden="true" className="hidden"/>
        <button type="submit" disabled={mutation.isPending} className="mt-2 bg-[var(--ink)] px-4 py-4 text-[11px] uppercase tracking-[0.18em] text-[var(--bench)] disabled:opacity-40">{mutation.isPending ? "Sending…" : "Send"}</button>
        {error && <p role="alert" className="text-xs">{error}</p>}
      </form>}
    </main>
  </div>;
}
