import { useState } from "react";
import { useSuspenseQuery, useMutation } from "@tanstack/react-query";
import { useServerFn } from "@tanstack/react-start";
import { checkoutConfigQuery } from "./queries";
import { deliverySchema } from "./shipping";
import type { Delivery } from "./shipping";
import { getShippingQuote, createSp1Checkout } from "@/lib/commerce.functions";
import { StripePayment } from "./StripePayment";

const inputClass = "mt-2 w-full border border-[var(--bench-line)] bg-[var(--bench)] px-3 py-3 font-mono text-xs text-[var(--ink)] focus:border-[var(--ink)] focus:outline-none";
type Quote = Extract<Awaited<ReturnType<typeof getShippingQuote>>,{ok:true}>;
type Session = Extract<Awaited<ReturnType<typeof createSp1Checkout>>,{ok:true}>;

export function CheckoutFlow({onShipping}:{onShipping:(amount:number|null)=>void}) {
  const {data:config} = useSuspenseQuery(checkoutConfigQuery());
  const [delivery,setDelivery] = useState<Delivery|null>(null);
  const [quote,setQuote] = useState<Quote|null>(null);
  const [rate,setRate] = useState("");
  const [session,setSession] = useState<Session|null>(null);
  const [error,setError] = useState("");
  const quoteFn = useServerFn(getShippingQuote);
  const checkoutFn = useServerFn(createSp1Checkout);
  const quoteMutation = useMutation({mutationFn:quoteFn});
  const checkoutMutation = useMutation({mutationFn:checkoutFn});
  const busy = quoteMutation.isPending || checkoutMutation.isPending;

  async function submit(event:React.FormEvent<HTMLFormElement>) {
    event.preventDefault(); setError("");
    const parsed=deliverySchema.safeParse(Object.fromEntries(new FormData(event.currentTarget)));
    if (!parsed.success) {setError("Check your email and complete US shipping address, including a two-letter state and ZIP code.");return;}
    try {
      const result=await quoteMutation.mutateAsync({data:parsed.data});
      if (!result.ok) {setError(result.message);return;}
      setDelivery(parsed.data);setQuote(result);setRate("");onShipping(null);
    } catch(e) {setError(e instanceof Error ? e.message : "Shipping could not load.");}
  }
  async function continueToPayment() {
    if (!quote || !delivery || !rate || busy) return;
    setError("");
    try {
      const result=await checkoutMutation.mutateAsync({data:{shipmentId:quote.shipmentId,rateId:rate,email:delivery.email,requestId:crypto.randomUUID(),origin:window.location.origin}});
      if (!result.ok) {setError(result.message);return;}
      setSession(result);
    } catch(e) {setError(e instanceof Error ? e.message : "Payment could not load.");}
  }
  function edit() {setQuote(null);setSession(null);setRate("");setError("");onShipping(null);}
  return <section aria-label="Checkout details" className="min-w-0">
    <div className="flex flex-wrap gap-x-6 gap-y-2 font-mono text-[10px] uppercase tracking-[0.18em]">
      <span className={quote?"text-[var(--ink-faint)]":""}>01 / Delivery</span><span className={!quote || session?"text-[var(--ink-faint)]":""}>02 / Shipping</span><span className={!session?"text-[var(--ink-faint)]":""}>03 / Payment</span>
    </div>
    {!quote ? <>
      <h2 className="mt-8 font-mono text-sm uppercase tracking-[0.12em]">Where should we send it?</h2>
      <p className="mt-2 font-mono text-[11px] leading-relaxed text-[var(--ink-dim)]">Shipping within the United States. Your shipping options are calculated by Shippo.</p>
      <form className="mt-6 grid gap-4" onSubmit={submit}>
        <label className="font-mono text-[10px] uppercase tracking-[0.12em]">Email<input type="email" autoComplete="email" name="email" defaultValue={delivery?.email} required className={inputClass}/></label>
        <label className="font-mono text-[10px] uppercase tracking-[0.12em]">Full name<input autoComplete="shipping name" name="name" defaultValue={delivery?.name} required className={inputClass}/></label>
        <label className="font-mono text-[10px] uppercase tracking-[0.12em]">Street address<input autoComplete="shipping address-line1" name="street1" defaultValue={delivery?.street1} required className={inputClass}/></label>
        <label className="font-mono text-[10px] uppercase tracking-[0.12em]">Apartment, suite, etc. (optional)<input autoComplete="shipping address-line2" name="street2" defaultValue={delivery?.street2} className={inputClass}/></label>
        <div className="grid grid-cols-[minmax(0,1fr)_70px_100px] gap-3">
          <label className="min-w-0 font-mono text-[10px] uppercase tracking-[0.12em]">City<input autoComplete="shipping address-level2" name="city" defaultValue={delivery?.city} required className={inputClass}/></label>
          <label className="font-mono text-[10px] uppercase tracking-[0.12em]">State<input autoComplete="shipping address-level1" name="state" defaultValue={delivery?.state} maxLength={2} required className={inputClass}/></label>
          <label className="font-mono text-[10px] uppercase tracking-[0.12em]">ZIP code<input autoComplete="shipping postal-code" name="zip" defaultValue={delivery?.zip} required className={inputClass}/></label>
        </div>
        <label className="font-mono text-[10px] uppercase tracking-[0.12em]">Country<select name="country" autoComplete="shipping country" className={inputClass}><option value="US">United States</option></select></label>
        {!config.ok && <p role="status" className="border border-[var(--bench-line)] bg-[var(--bench-raised)] px-4 py-3 font-mono text-[11px] leading-relaxed">{config.message} No payments are accepted until this is resolved.</p>}
        <button type="submit" disabled={!config.ok || busy} className="bg-[var(--ink)] px-4 py-4 font-mono text-[11px] uppercase tracking-[0.18em] text-[var(--bench)] disabled:opacity-40">{busy?"Calculating shipping…":"Calculate shipping"}</button>
      </form>
    </> : <>
      <div className="mt-8 border border-[var(--bench-line)] p-4 font-mono text-[11px] leading-relaxed">
        <p>{delivery?.name}</p><p>{delivery?.street1}{delivery?.street2?`, ${delivery.street2}`:""}</p><p>{delivery?.city}, {delivery?.state} {delivery?.zip}</p>
        <button type="button" disabled={busy} onClick={edit} className="mt-3 underline underline-offset-4">Edit delivery address</button>
      </div>
      {!session && <>
        <h2 className="mb-4 mt-6 font-mono text-sm uppercase tracking-[0.12em]">Choose shipping</h2>
        <fieldset aria-label="Shipping options" className="grid gap-3">{quote.rates.map(option=><label key={option.id} className="grid grid-cols-[20px_minmax(0,1fr)_auto] items-start gap-3 border border-[var(--bench-line)] p-4 font-mono text-[11px]">
          <input type="radio" name="shipping-rate" value={option.id} checked={rate===option.id} onChange={()=>{setRate(option.id);onShipping(option.amount);}}/>
          <span>{option.provider} — {option.service}{option.days!==null && <span className="mt-1 block text-[var(--ink-dim)]">Estimated {option.days} business days</span>}</span><span>${(option.amount/100).toFixed(2)}</span>
        </label>)}</fieldset>
        <button type="button" disabled={!rate || busy} onClick={continueToPayment} className="mt-5 w-full bg-[var(--ink)] px-4 py-4 font-mono text-[11px] uppercase tracking-[0.18em] text-[var(--bench)] disabled:opacity-40">{busy?"Preparing payment…":"Continue to payment"}</button>
      </>}
      {session && <StripePayment {...session}/>}
    </>}
    {error && <p role="alert" className="mt-4 border border-[var(--bench-line)] p-3 font-mono text-[11px] leading-relaxed">{error}</p>}
  </section>;
}