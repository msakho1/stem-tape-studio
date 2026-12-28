import { createFileRoute, Link } from "@tanstack/react-router";
import { queryOptions, useSuspenseQuery } from "@tanstack/react-query";
import { getSp1PaymentStatus } from "@/lib/commerce.functions";

const statusQuery=(sessionId:string,key:string)=>queryOptions({queryKey:["sp1-payment",sessionId,key],queryFn:()=>getSp1PaymentStatus({data:{sessionId,key}}),retry:false});
export const Route=createFileRoute("/checkout_/complete")({
  staticData: { sitemap: false },
  validateSearch:(search:Record<string,unknown>)=>({session_id:typeof search["session_id"]==="string"?search["session_id"]:"",key:typeof search["key"]==="string"?search["key"]:""}),
  loaderDeps:({search})=>({sessionId:search.session_id,key:search.key}),
  loader:({context,deps})=>context.queryClient.ensureQueryData(statusQuery(deps.sessionId,deps.key)),
  component:CompletePage,
  pendingComponent:()=> <p className="p-8 font-mono">Verifying payment with Stripe…</p>,
  errorComponent:()=> <div className="p-8 font-mono"><h1>Payment could not be verified.</h1><p className="mt-3 text-sm">This page does not confirm a successful payment. Check your Stripe receipt before trying again.</p><Link to="/shop" className="mt-4 inline-block underline">Back to SP-1</Link></div>,
  notFoundComponent:()=> <p className="p-8 font-mono">Checkout not found.</p>,
  head:()=>({meta:[{title:"SP-1 Payment Status — STEM TAPE"},{name:"description",content:"Verify your SP-1 checkout payment with Stripe."},{property:"og:title",content:"SP-1 Payment Status — STEM TAPE"},{property:"og:description",content:"Payment verification for Stem Tape SP-1 orders."},{property:"og:type",content:"website"},{name:"twitter:card",content:"summary"},{name:"robots",content:"noindex"}]}),
});
function CompletePage(){
  const {session_id,key}=Route.useSearch();
  const {data}=useSuspenseQuery(statusQuery(session_id,key));
  return <main className="mx-auto max-w-xl px-4 py-16 font-mono text-[var(--ink)]"><p className="text-xs uppercase tracking-[0.2em]">STEM TAPE / SP-1</p><h1 className="mt-8 text-3xl uppercase">{data.paid?"Payment received.":"Payment not completed."}</h1><p className="mt-5 text-xs leading-relaxed">{data.paid?"Thank you for supporting Stem Tape. Your SP-1 payment has been confirmed by Stripe. Shipping is handled by Mounir.":"Stripe has not confirmed a paid order. No successful payment is claimed here."}</p><Link to="/shop" className="mt-8 inline-block border border-[var(--bench-line)] px-4 py-3 text-xs uppercase">Back to SP-1</Link></main>;
}