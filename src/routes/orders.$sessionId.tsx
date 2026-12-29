import { createFileRoute, Link } from "@tanstack/react-router";
import { useState } from "react";
import { useMutation, useQuery, useQueryClient } from "@tanstack/react-query";
import { useServerFn } from "@tanstack/react-start";
import { getOrderDetail, sendTracking } from "@/lib/orders.functions";
import { CARRIERS, type Carrier } from "@/orders/carriers";
import { Unlock, input, label } from "@/orders/ui";

export const Route = createFileRoute("/orders/$sessionId")({
  staticData: { sitemap: false },
  validateSearch: (s: Record<string, unknown>) => ({ t: typeof s["t"] === "string" ? (s["t"] as string) : undefined }),
  component: OrderPage,
  head: () => ({ meta: [{ title: "Order — STEM TAPE" }, { name: "description", content: "Private owner page for one SP-1 order and its tracking details." }, { name: "robots", content: "noindex, nofollow" }] }),
});

function OrderPage() {
  const { sessionId } = Route.useParams();
  const { t } = Route.useSearch();
  const fetchOrder = useServerFn(getOrderDetail);
  const send = useServerFn(sendTracking);
  const qc = useQueryClient();
  const key = ["owner-order", sessionId, t];
  const q = useQuery({ queryKey: key, queryFn: () => fetchOrder({ data: { sessionId, t } }) });
  const m = useMutation({ mutationFn: send });
  const [msg, setMsg] = useState("");

  if (q.isPending) return <main className="p-8 font-mono text-xs uppercase tracking-[0.2em]">Loading…</main>;
  if (q.isError) return <main className="p-8 font-mono text-xs">This order could not be loaded.</main>;
  if (q.data.locked) return <main className="px-4"><Unlock onDone={() => qc.invalidateQueries({ queryKey: key })} /></main>;
  if ("invalid" in q.data) return <main className="p-8 font-mono text-xs">This order link is not valid. Open it from the order email or the <Link to="/orders" className="st-link">orders list</Link>.</main>;
  const o = q.data.order;

  return (
    <main className="mx-auto max-w-xl px-4 py-10 font-mono text-xs">
      <Link to="/orders" className="st-link uppercase tracking-[0.12em]">← all orders</Link>
      <h1 className="mt-6 text-sm uppercase tracking-[0.24em]">Order #{o.orderNumber}</h1>
      <p className="mt-2 uppercase tracking-[0.12em]">{o.trackingNumber ? `Shipped · tracking sent (${o.carrier} ${o.trackingNumber})` : "Not shipped yet"}</p>
      <dl className="mt-6 space-y-2 border-y border-[var(--bench-line)] py-4">
        <div><dt className="text-[var(--ink-faint)]">Buyer</dt><dd>{o.buyerName} · {o.buyerEmail}</dd></div>
        <div><dt className="text-[var(--ink-faint)]">Total paid</dt><dd>{o.total} (shipping {o.shipping})</dd></div>
        <div><dt className="text-[var(--ink-faint)]">Ship to</dt><dd>{o.shipTo.map((l) => <span key={l} className="block">{l}</span>)}</dd></div>
      </dl>
      <form className="mt-6 space-y-4" onSubmit={async (e) => {
        e.preventDefault(); setMsg("");
        const f = new FormData(e.currentTarget);
        const r = await m.mutateAsync({ data: { sessionId, t: t ?? "", carrier: String(f.get("carrier")) as Carrier, trackingNumber: String(f.get("tracking") ?? "") } });
        if (!r.ok) { setMsg(r.message); return; }
        setMsg(r.emailed ? "Tracking saved and emailed to the buyer." : "Tracking saved, but the buyer email could not be sent.");
        qc.invalidateQueries({ queryKey: key }); qc.invalidateQueries({ queryKey: ["owner-orders"] });
      }}>
        <label className={label}>Carrier
          <select name="carrier" defaultValue={o.carrier ?? "USPS"} className={input}>{CARRIERS.map((c) => <option key={c}>{c}</option>)}</select>
        </label>
        <label className={label}>Tracking number
          <input name="tracking" defaultValue={o.trackingNumber ?? ""} required minLength={4} maxLength={64} className={input} />
        </label>
        {msg ? <p role="status">{msg}</p> : null}
        <button className="st-btn w-full" disabled={m.isPending}>{m.isPending ? "Sending…" : o.trackingNumber ? "Update & resend tracking" : "Send tracking"}</button>
      </form>
    </main>
  );
}
