import { createFileRoute } from "@tanstack/react-router";
import { useState } from "react";
import { useMutation, useQuery, useQueryClient } from "@tanstack/react-query";
import { useServerFn } from "@tanstack/react-start";
import { getMessageDetail, sendMessageReply } from "@/lib/messages.functions";
import { Unlock, input, label } from "@/orders/ui";

export const Route = createFileRoute("/messages/$id")({
  staticData: { sitemap: false },
  validateSearch: (s: Record<string, unknown>) => ({ t: typeof s["t"] === "string" ? (s["t"] as string) : undefined }),
  component: MessagePage,
  head: () => ({ meta: [{ title: "Message — STEM TAPE" }, { name: "description", content: "Private owner page for reading and replying to a contact message." }, { name: "robots", content: "noindex, nofollow" }] }),
});

const KIND: Record<string, string> = { bug: "Bug report", contact: "Contact message", uploader: "Uploader issue" };

function MessagePage() {
  const { id } = Route.useParams();
  const { t } = Route.useSearch();
  const fetchMessage = useServerFn(getMessageDetail);
  const send = useServerFn(sendMessageReply);
  const qc = useQueryClient();
  const key = ["owner-message", id, t];
  const q = useQuery({ queryKey: key, queryFn: () => fetchMessage({ data: { id, t } }) });
  const m = useMutation({ mutationFn: send });
  const [status, setStatus] = useState("");
  const [body, setBody] = useState("");

  if (q.isPending) return <main className="p-8 font-mono text-xs uppercase tracking-[0.2em]">Loading…</main>;
  if (q.isError) return <main className="p-8 font-mono text-xs">This message could not be loaded.</main>;
  if (q.data.locked) return <main className="px-4"><Unlock title="Messages · locked" onDone={() => qc.invalidateQueries({ queryKey: key })} /></main>;
  if ("invalid" in q.data) return <main className="p-8 font-mono text-xs">This message link is not valid. Open it from the notification email.</main>;
  const msg = q.data.message;

  return (
    <main className="mx-auto max-w-xl px-4 py-10 font-mono text-xs">
      <h1 className="text-sm uppercase tracking-[0.24em]">{KIND[msg.kind] ?? "Message"}</h1>
      <p className="mt-2 text-[var(--ink-faint)]">{new Date(msg.createdAt).toLocaleString()}</p>
      <dl className="mt-6 space-y-2 border-y border-[var(--bench-line)] py-4">
        <div><dt className="text-[var(--ink-faint)]">From</dt><dd>{msg.name || "Anonymous"} · {msg.email || "no email given"}</dd></div>
        {msg.context ? <div><dt className="text-[var(--ink-faint)]">Context</dt><dd>{msg.context}</dd></div> : null}
        <div><dt className="text-[var(--ink-faint)]">Message</dt><dd className="whitespace-pre-wrap" data-testid="message-body">{msg.message}</dd></div>
      </dl>
      {msg.replies.length > 0 && (
        <section className="mt-6 space-y-3" data-testid="replies">
          <h2 className="uppercase tracking-[0.12em]">Your replies</h2>
          {msg.replies.map((r) => (
            <div key={r.id} className="border-l-2 border-[var(--bench-line)] pl-3">
              <p className="text-[var(--ink-faint)]">{new Date(r.createdAt).toLocaleString()} · {r.emailed ? "sent" : "not sent"}</p>
              <p className="whitespace-pre-wrap">{r.body}</p>
            </div>
          ))}
        </section>
      )}
      {msg.email ? (
        <form className="mt-6 space-y-4" onSubmit={async (e) => {
          e.preventDefault(); setStatus("");
          const r = await m.mutateAsync({ data: { id, t: t ?? "", body } });
          if (!r.ok) setStatus(r.message); else { setStatus(`Reply sent to ${msg.email} from noreply@stemtape.com.`); setBody(""); }
          qc.invalidateQueries({ queryKey: key });
        }}>
          <label className={label}>Reply
            <textarea data-testid="reply-body" required maxLength={5000} rows={7} value={body} onChange={(e) => setBody(e.target.value)} className={input} />
          </label>
          <p className="text-[var(--ink-faint)]">Sent from noreply@stemtape.com. Your personal email is never shown.</p>
          {status ? <p role="status">{status}</p> : null}
          <button className="st-btn w-full" data-testid="reply-send" disabled={m.isPending || !body.trim()}>{m.isPending ? "Sending…" : "Send reply"}</button>
        </form>
      ) : <p className="mt-6">The sender left no email address, so there is no way to reply.</p>}
    </main>
  );
}
