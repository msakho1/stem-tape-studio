import { createFileRoute, Link } from "@tanstack/react-router";
import { useState } from "react";
import { useMutation } from "@tanstack/react-query";
import { useServerFn } from "@tanstack/react-start";
import { SUPPORT_TIERS, parseSupportAmount } from "@/commerce/support";
import { createSupportCheckout } from "@/lib/commerce.functions";
import { StripePayment } from "@/commerce/StripePayment";

export const Route=createFileRoute("/support")({
  staticData: { sitemap: true },
  validateSearch:(search:Record<string,unknown>)=>({amount:typeof search["amount"]==="string"?search["amount"]:""}),
  component:SupportPage,
  head:()=>({meta:[{title:"Support the Project — STEM TAPE"},{name:"description",content:"Support independent Stem Tape engineering with $6, $10, $25 or a custom contribution."},{property:"og:title",content:"Support the Project — STEM TAPE"},{property:"og:description",content:"Buy the engineer a coffee, keep the tape rolling or fund the next firmware experiment."},{property:"og:type",content:"website"},{name:"twitter:card",content:"summary"}]}),
});
function SupportPage(){
  const {amount}=Route.useSearch();
  const navigate=Route.useNavigate();
  const [error,setError]=useState("");
  const [session,setSession]=useState<Extract<Awaited<ReturnType<typeof createSupportCheckout>>,{ok:true}>|null>(null);
  const call=useServerFn(createSupportCheckout);
  const mutation=useMutation({mutationFn:call});
  async function submit(event:React.FormEvent<HTMLFormElement>){
    event.preventDefault();setError("");
    const form=new FormData(event.currentTarget);
    try{
      const cents=parseSupportAmount(String(form.get("amount")??""));
      const result=await mutation.mutateAsync({data:{amount:cents,email:String(form.get("email")??""),requestId:crypto.randomUUID(),origin:window.location.origin}});
      if(!result.ok){setError(result.message);return;}
      setSession(result);
    }catch(e){setError(e instanceof Error&& !e.message.startsWith("[")?e.message:"Payment could not be started. Please try again.");}
  }
  return <main className="mx-auto max-w-[600px] px-4 py-10 font-mono text-[var(--ink)]">
    <Link to="/firmware" className="text-[10px] uppercase tracking-[0.18em] text-[var(--ink-dim)]">← STEM TAPE</Link>
    <p className="mt-10 text-[10px] uppercase tracking-[0.2em] text-[var(--ink-faint)]">Independent engineering / project support</p>
    <h1 className="mt-4 text-3xl uppercase tracking-[0.06em]">Keep the tape rolling.</h1>
    <p className="mt-4 text-xs leading-relaxed text-[var(--ink-dim)]">No label. No sponsor. Your contribution supports continued Stem Tape development.</p>
    {!session ? <form onSubmit={submit} className="mt-8 grid gap-4">
      <fieldset aria-label="Contribution choices" className="grid gap-3">{SUPPORT_TIERS.map(t=><button type="button" key={t.amount} onClick={()=>navigate({to:"/support",search:{amount:String(t.amount/100)}})} aria-pressed={amount===String(t.amount/100)||amount===(t.amount/100).toFixed(2)} className="grid grid-cols-[64px_minmax(0,1fr)] items-center gap-3 border border-[var(--bench-line)] p-4 text-left aria-pressed:border-[var(--ink)]"><span className="text-xl">{t.label}</span><span className="text-xs">{t.note}</span></button>)}</fieldset>
      <label className="mt-3 text-[10px] uppercase tracking-[0.12em]">Contribution amount (USD)<input name="amount" type="text" inputMode="decimal" placeholder="$0.00" required value={amount} onBlur={e=>{try{const c=parseSupportAmount(e.target.value);navigate({to:"/support",search:{amount:(c/100).toFixed(2)},replace:true});}catch{/* shown on submit */}}} onChange={e=>navigate({to:"/support",search:{amount:e.target.value},replace:true})} className="mt-2 w-full border border-[var(--bench-line)] bg-[var(--bench)] px-3 py-3 text-sm"/></label>
      <label className="text-[10px] uppercase tracking-[0.12em]">Email<input type="email" name="email" autoComplete="email" required className="mt-2 w-full border border-[var(--bench-line)] bg-[var(--bench)] px-3 py-3 text-sm"/></label>
      <button type="submit" disabled={mutation.isPending} className="mt-2 bg-[var(--ink)] px-4 py-4 text-[11px] uppercase tracking-[0.18em] text-[var(--bench)] disabled:opacity-40">{mutation.isPending?"Preparing payment…":"Continue to payment"}</button>
    </form>:<><p className="mt-8 border border-[var(--bench-line)] p-4 text-sm">Your contribution: ${(session.total/100).toFixed(2)} USD</p><StripePayment {...session} support/><Link to="/support" search={{amount:""}} onClick={()=>{setSession(null);mutation.reset();}} reloadDocument className="mt-4 inline-block text-xs underline">Change contribution</Link></>}
    {error&&<p role="alert" className="mt-4 text-xs leading-relaxed">{error}</p>}
    <p className="mt-6 text-[10px] leading-relaxed text-[var(--ink-faint)]">Voluntary support for this independent project. Not a device purchase or a tax-deductible charitable donation.</p>
  </main>;
}