import { useEffect, useRef, useState } from "react";
import { useNavigate } from "@tanstack/react-router";
import type { StripeCheckoutLoadActionsSuccess, StripeCheckoutContact } from "@stripe/stripe-js";

export function StripePayment({clientSecret,publishableKey,total,sessionId,live,support=false,statusKey="",shippingAddress}:{clientSecret:string;publishableKey:string;total:number;sessionId:string;live:boolean;support?:boolean;statusKey?:string;shippingAddress?:StripeCheckoutContact}) {
  const mount = useRef<HTMLDivElement>(null);
  const actions = useRef<StripeCheckoutLoadActionsSuccess | null>(null);
  const [ready,setReady] = useState(false);
  const [busy,setBusy] = useState(false);
  const [error,setError] = useState("");
  const navigate = useNavigate();
  useEffect(() => {
    let disposed = false;
    let cleanup: (() => void) | undefined;
    async function initialize() {
      const {loadStripe} = await import("@stripe/stripe-js/pure");
      const stripe = await loadStripe(publishableKey);
      if (!stripe) throw new Error("Stripe could not load. Check your connection and try again.");
      if (disposed) return;
      const checkout = stripe.initCheckoutElementsSdk({clientSecret, adaptivePricing:{allowed:false}, elementsOptions:{appearance:{theme:"stripe",variables:{fontFamily:"monospace",borderRadius:"0px",colorPrimary:"#292929"}}}});
      const result = await checkout.loadActions();
      if (result.type === "error") throw new Error(result.error.message);
      if (disposed || !mount.current) return;
      actions.current = result.actions;
      const payment = checkout.createPaymentElement({layout:"tabs"});
      payment.on("ready", () => {if (!disposed) setReady(true);});
      payment.mount(mount.current);
      cleanup = () => payment.destroy();
    }
    initialize().catch(e => {if (!disposed) setError(e instanceof Error ? e.message : "Payment entry could not load.");});
    return () => {disposed=true; actions.current=null; cleanup?.();};
  },[clientSecret,publishableKey]);

  async function pay() {
    if (!actions.current || busy) return;
    setBusy(true); setError("");
    try {
      // The address was validated and set on the session by the server; Stripe.js still requires it at confirm.
      const address = actions.current.getSession().shippingAddress ?? shippingAddress;
      if (address) {
        const updated = await actions.current.runServerUpdate(() => Promise.resolve());
        if (updated.type === "error") {setError(updated.error.message);return;}
      }
      const result = await actions.current.confirm({redirect:"if_required"});
      if (result.type === "error") {setError(result.error.message);return;}
      if (support) await navigate({to:"/support/complete",search:{session_id:sessionId,key:statusKey}});
      else await navigate({to:"/checkout/complete",search:{session_id:sessionId,key:statusKey}});
    } catch (e) {setError(e instanceof Error ? e.message : "Payment could not complete. Please try again.");}
    finally {setBusy(false);}
  }
  return <section aria-label="Secure Stripe payment" className="mt-6">
    <h2 className="mb-4 font-mono text-sm uppercase tracking-[0.12em]">Payment</h2>
    {!ready && !error && <p role="status" className="mb-3 font-mono text-[11px]">Loading secure payment entry…</p>}
    <div ref={mount} />
    {error && <p role="alert" className="mt-4 font-mono text-[11px] leading-relaxed">{error}</p>}
    <button type="button" disabled={!ready || busy} onClick={pay} className="mt-5 w-full bg-[var(--ink)] px-4 py-4 font-mono text-[11px] uppercase tracking-[0.18em] text-[var(--bench)] disabled:opacity-40">{busy ? "Processing payment…" : `Pay $${(total/100).toFixed(2)} USD`}</button>
    <p className="mt-3 font-mono text-[9px] leading-relaxed text-[var(--ink-dim)]">{live ? "This is a live checkout. " : "Test checkout — no real money. "}Payment details are handled securely by Stripe. Card verification may require your bank’s approval.</p>
  </section>;
}