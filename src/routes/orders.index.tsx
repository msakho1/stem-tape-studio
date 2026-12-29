import { createFileRoute, Link } from "@tanstack/react-router";
import { useQuery, useQueryClient } from "@tanstack/react-query";
import { useServerFn } from "@tanstack/react-start";
import { getOrders } from "@/lib/orders.functions";
import { Unlock } from "@/orders/ui";

export const Route = createFileRoute("/orders/")({
  staticData: { sitemap: false },
  component: OrdersPage,
  head: () => ({ meta: [{ title: "Orders — STEM TAPE" }, { name: "description", content: "Private owner page listing SP-1 orders." }, { name: "robots", content: "noindex, nofollow" }] }),
});

function OrdersPage() {
  const fetchOrders = useServerFn(getOrders);
  const qc = useQueryClient();
  const q = useQuery({ queryKey: ["owner-orders"], queryFn: () => fetchOrders() });
  if (q.isPending) return <main className="p-8 font-mono text-xs uppercase tracking-[0.2em]">Loading…</main>;
  if (q.isError) return <main className="p-8 font-mono text-xs">Orders could not be loaded. Reload to try again.</main>;
  if (q.data.locked) return <main className="px-4"><Unlock onDone={() => qc.invalidateQueries({ queryKey: ["owner-orders"] })} /></main>;
  return (
    <main className="mx-auto max-w-3xl px-4 py-10">
      <h1 className="font-mono text-sm uppercase tracking-[0.24em]">SP-1 orders</h1>
      {q.data.orders.length === 0 ? <p className="mt-6 font-mono text-xs">No paid orders yet.</p> : null}
      <ul className="mt-6 divide-y divide-[var(--bench-line)] border-y border-[var(--bench-line)]">
        {q.data.orders.map((o) => (
          <li key={o.sessionId}>
            <Link to="/orders/$sessionId" params={{ sessionId: o.sessionId }} search={{ t: o.token }}
              className="grid grid-cols-[minmax(0,1fr)_auto] gap-3 py-4 font-mono text-xs">
              <span className="min-w-0">
                <span className="block uppercase tracking-[0.12em]">#{o.orderNumber} · {o.total}</span>
                <span className="block truncate text-[var(--ink-faint)]">{o.buyerName} · {new Date(o.created * 1000).toLocaleDateString()}</span>
              </span>
              <span className="shrink-0 uppercase tracking-[0.12em]">{o.trackingNumber ? "Shipped" : "To ship"}</span>
            </Link>
          </li>
        ))}
      </ul>
    </main>
  );
}
