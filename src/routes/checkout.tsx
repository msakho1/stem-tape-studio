import { createFileRoute, Link } from "@tanstack/react-router";
import { LockKeyhole, ArrowLeft, Truck } from "lucide-react";
import hero from "@/assets/sp1-hero-grey.png.asset.json";
import logo from "@/assets/stemtape-logo.png.asset.json";
import { SP1 } from "@/commerce/catalog";

export const Route = createFileRoute("/checkout")({
  component: CheckoutPage,
  head: () => ({
    meta: [
      { title: "SP-1 Checkout — STEM TAPE" },
      { name: "description", content: "Buy a Teenage Engineering SP-1 with Stem Tape installed. Secure on-site checkout and shipping within the United States." },
      { property: "og:title", content: "SP-1 Checkout — STEM TAPE" },
      { property: "og:description", content: "A ready-to-play SP-1 with Stem Tape. $175 USD, including tax." },
      { property: "og:type", content: "website" },
      { property: "og:image", content: hero.url },
      { name: "twitter:card", content: "summary_large_image" },
    ],
  }),
});

const inputClass = "mt-2 w-full border border-[var(--bench-line)] bg-[var(--bench)] px-3 py-3 font-mono text-xs text-[var(--ink)] focus:border-[var(--ink)] focus:outline-none";

function CheckoutPage() {
  return (
    <div className="min-h-screen text-[var(--ink)]">
      <header className="border-b border-[var(--bench-line)] px-4 py-4 md:px-8">
        <div className="mx-auto flex max-w-[1080px] items-center justify-between gap-4">
          <Link to="/firmware" className="flex items-center gap-3">
            <img src={logo.url} alt="Stem Tape logo" width={56} height={56} className="h-14 w-14 object-contain" />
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
          <section aria-label="Checkout details" className="min-w-0">
            <div className="flex flex-wrap gap-x-6 gap-y-2 font-mono text-[10px] uppercase tracking-[0.18em]">
              <span>01 / Delivery</span><span className="text-[var(--ink-faint)]">02 / Shipping</span><span className="text-[var(--ink-faint)]">03 / Payment</span>
            </div>
            <h2 className="mt-8 font-mono text-sm uppercase tracking-[0.12em]">Where should we send it?</h2>
            <p className="mt-2 font-mono text-[11px] leading-relaxed text-[var(--ink-dim)]">Shipping within the United States. Your shipping options will be calculated by Shippo.</p>
            <form className="mt-6 grid gap-4" onSubmit={(event) => event.preventDefault()}>
              <label className="font-mono text-[10px] uppercase tracking-[0.12em]">Email<input type="email" autoComplete="email" name="email" required className={inputClass} /></label>
              <label className="font-mono text-[10px] uppercase tracking-[0.12em]">Full name<input autoComplete="shipping name" name="name" required className={inputClass} /></label>
              <label className="font-mono text-[10px] uppercase tracking-[0.12em]">Street address<input autoComplete="shipping address-line1" name="street1" required className={inputClass} /></label>
              <label className="font-mono text-[10px] uppercase tracking-[0.12em]">Apartment, suite, etc. (optional)<input autoComplete="shipping address-line2" name="street2" className={inputClass} /></label>
              <div className="grid grid-cols-[minmax(0,1fr)_80px_100px] gap-3">
                <label className="min-w-0 font-mono text-[10px] uppercase tracking-[0.12em]">City<input autoComplete="shipping address-level2" name="city" required className={inputClass} /></label>
                <label className="font-mono text-[10px] uppercase tracking-[0.12em]">State<input autoComplete="shipping address-level1" name="state" maxLength={2} required className={inputClass} /></label>
                <label className="font-mono text-[10px] uppercase tracking-[0.12em]">ZIP code<input autoComplete="shipping postal-code" name="zip" required className={inputClass} /></label>
              </div>
              <label className="font-mono text-[10px] uppercase tracking-[0.12em]">Country<select name="country" autoComplete="shipping country" className={inputClass}><option value="US">United States</option></select></label>
              <p role="status" className="border border-[var(--bench-line)] bg-[var(--bench-raised)] px-4 py-3 font-mono text-[11px] leading-relaxed text-[var(--ink-dim)]">Shipping setup is being completed. Checkout is not accepting payments yet.</p>
              <button type="submit" disabled className="bg-[var(--ink)] px-4 py-4 font-mono text-[11px] uppercase tracking-[0.18em] text-[var(--bench)] disabled:opacity-40">Calculate shipping</button>
              <p className="font-mono text-[9px] leading-relaxed text-[var(--ink-faint)]">No payment or address is submitted while checkout is being configured.</p>
            </form>
          </section>
          <aside aria-label="Order summary" className="h-fit border border-[var(--bench-line)] bg-[var(--bench-raised)] p-5 md:sticky md:top-8">
            <p className="font-mono text-[10px] uppercase tracking-[0.18em] text-[var(--ink-dim)]">Your instrument</p>
            <img src={hero.url} alt="Teenage Engineering SP-1 with Stem Tape" width={560} height={560} fetchPriority="high" className="my-4 aspect-square w-full object-contain" />
            <h2 className="font-mono text-base uppercase tracking-[0.06em]">{SP1.name}</h2>
            <p className="mt-2 font-mono text-[11px] leading-relaxed text-[var(--ink-dim)]">Installed, configured and individually tested.<br />One ready-to-play device.</p>
            <dl className="mt-6 grid gap-3 border-t border-[var(--bench-line)] pt-4 font-mono text-[11px]">
              <div className="flex justify-between gap-4"><dt>SP-1 × 1</dt><dd>$175.00 USD</dd></div>
              <div className="flex justify-between gap-4 text-[var(--ink-dim)]"><dt>Sales tax</dt><dd>Included</dd></div>
              <div className="flex justify-between gap-4 text-[var(--ink-dim)]"><dt>Shipping</dt><dd>Calculated next</dd></div>
            </dl>
            <p className="mt-6 flex items-center gap-2 border-t border-[var(--bench-line)] pt-4 font-mono text-[10px] text-[var(--ink-dim)]"><Truck size={14} /> Ships from New York, NY</p>
          </aside>
        </div>
      </main>
    </div>
  );
}