import { createFileRoute, Link } from "@tanstack/react-router";
import { LockKeyhole, ArrowLeft, Truck } from "lucide-react";
import hero from "@/assets/sp1-hero-grey.png.asset.json";
import logo from "@/assets/stemtape-logo.png.asset.json";
import { SP1 } from "@/commerce/catalog";
import { useState } from "react";
import { checkoutConfigQuery } from "@/commerce/queries";
import { CheckoutFlow } from "@/commerce/CheckoutFlow";

export const Route = createFileRoute("/checkout")({
  staticData: { sitemap: false },
  loader: ({ context }) => context.queryClient.ensureQueryData(checkoutConfigQuery()),
  component: CheckoutPage,
  pendingComponent: () => <p className="p-8 font-mono">Preparing SP-1 checkout…</p>,
  errorComponent: () => <div className="p-8 font-mono">Checkout is unavailable. <Link to="/shop" className="underline">Return to SP-1</Link></div>,
  notFoundComponent: () => <p className="p-8 font-mono">Checkout not found.</p>,
  head: () => ({
    meta: [
      { title: "SP-1 Checkout — STEM TAPE" },
      { name: "robots", content: "noindex" },
      { name: "description", content: "Buy a Teenage Engineering SP-1 with Stem Tape installed. Secure on-site checkout and shipping within the United States." },
      { property: "og:title", content: "SP-1 Checkout — STEM TAPE" },
      { property: "og:description", content: "A ready-to-play SP-1 with Stem Tape. $175 USD, including tax." },
      { property: "og:type", content: "website" },
      { property: "og:image", content: hero.url },
      { name: "twitter:card", content: "summary_large_image" },
    ],
  }),
});

function CheckoutPage() {
  const [shipping, setShipping] = useState<number | null>(null);
  return (
    <div className="min-h-screen text-[var(--ink)]">
      <header className="border-b border-[var(--bench-line)] px-4 py-4 md:px-8">
        <div className="mx-auto flex max-w-[1080px] items-center justify-between gap-4">
          <Link to="/firmware" className="flex items-center gap-3">
            <img src={logo.url} alt="Stem Tape logo" width={80} height={80} className="h-20 w-20 object-contain" />
            <span className="font-mono text-lg tracking-tight">STEM TAPE</span>
          </Link>
          <span className="flex items-center gap-2 font-mono text-[9px] uppercase tracking-[0.16em] text-[var(--ink-dim)]"><LockKeyhole size={13} /> Secure checkout</span>
        </div>
      </header>
      <main className="mx-auto max-w-[1080px] px-4 pb-20 pt-6 md:px-8 md:pt-10">
        <Link to="/shop" className="inline-flex items-center gap-2 font-mono text-[10px] uppercase tracking-[0.18em] text-[var(--ink-dim)]"><ArrowLeft size={13} /> Back to SP-1</Link>
        <div className="mb-8 mt-8 flex items-end justify-between gap-4 border-b border-[var(--bench-line)] pb-5">
          <h1 className="font-mono text-[26px] uppercase tracking-[0.06em] md:text-[32px]">Make it yours.</h1>
          <span className="font-mono text-[10px] uppercase tracking-[0.16em] text-[var(--ink-faint)]">SP-1 / checkout</span>
        </div>
        <div className="grid gap-8 md:grid-cols-[minmax(0,1fr)_340px] md:gap-12">
          <CheckoutFlow onShipping={setShipping} />
          <aside aria-label="Order summary" className="h-fit border border-[var(--bench-line)] bg-[var(--bench-raised)] p-5 md:sticky md:top-8">
            <p className="font-mono text-[10px] uppercase tracking-[0.18em] text-[var(--ink-dim)]">Your instrument</p>
            <img src={hero.url} alt="Teenage Engineering SP-1 with Stem Tape" width={560} height={560} fetchPriority="high" className="my-4 aspect-square w-full object-contain" />
            <h2 className="font-mono text-base uppercase tracking-[0.06em]">{SP1.name}</h2>
            <p className="mt-2 font-mono text-[11px] leading-relaxed text-[var(--ink-dim)]">Installed, configured and individually tested.<br />One ready-to-play device.</p>
            <dl className="mt-6 grid gap-3 border-t border-[var(--bench-line)] pt-4 font-mono text-[11px]">
              <div className="flex justify-between gap-4"><dt>SP-1 × 1</dt><dd>$175.00 USD</dd></div>
              <div className="flex justify-between gap-4 text-[var(--ink-dim)]"><dt>Sales tax</dt><dd>Included</dd></div>
              <div className="flex justify-between gap-4 text-[var(--ink-dim)]"><dt>Shipping</dt><dd>{shipping === null ? "Calculated next" : `$${(shipping/100).toFixed(2)}`}</dd></div>
              {shipping !== null && <div className="flex justify-between gap-4 border-t border-[var(--bench-line)] pt-3"><dt>Total</dt><dd>${((SP1.amount+shipping)/100).toFixed(2)} USD</dd></div>}
            </dl>
            <p className="mt-6 flex items-center gap-2 border-t border-[var(--bench-line)] pt-4 font-mono text-[10px] text-[var(--ink-dim)]"><Truck size={14} /> Ships from New York, NY</p>
          </aside>
        </div>
      </main>
    </div>
  );
}