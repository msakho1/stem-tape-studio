import { createFileRoute, Link } from "@tanstack/react-router";
import { queryOptions,useSuspenseQuery } from "@tanstack/react-query";
import { getSupportPaymentStatus } from "@/lib/commerce.functions";
const statusQuery=(sessionId:string,key:string)=>queryOptions({queryKey:["support-payment",sessionId,key],queryFn:()=>getSupportPaymentStatus({data:{sessionId,key}}),retry:false});
export const Route=createFileRoute("/support_/complete")({
  staticData: { sitemap: false },
  validateSearch:(search:Record<string,unknown>)=>({session_id:typeof search["session_id"]==="string"?search["session_id"]:"",key:typeof search["key"]==="string"?search["key"]:""}),
  loaderDeps:({search})=>({sessionId:search.session_id,key:search.key}),
  loader:({context,deps})=>context.queryClient.ensureQueryData(statusQuery(deps.sessionId,deps.key)),
  component:SupportComplete,
  errorComponent:()=> <div className="p-8 font-mono">Contribution could not be verified. Check your Stripe receipt before trying again. <Link to="/support" search={{amount:""}} className="underline">Back to support</Link></div>,
  notFoundComponent:()=> <p className="p-8 font-mono">Contribution not found.</p>,
  pendingComponent:()=> <p className="p-8 font-mono">Verifying contribution with Stripe…</p>,
  head:()=>({meta:[{title:"Contribution Status — STEM TAPE"},{name:"description",content:"Stripe verification of your Stem Tape project contribution."},{property:"og:title",content:"Contribution Status — STEM TAPE"},{property:"og:description",content:"Verify your project-support contribution."},{property:"og:type",content:"website"},{name:"twitter:card",content:"summary"},{name:"robots",content:"noindex"}]}),
});
function SupportComplete(){const {session_id,key}=Route.useSearch();const {data}=useSuspenseQuery(statusQuery(session_id,key));return <main className="mx-auto max-w-xl px-4 py-16 font-mono"><p className="text-xs uppercase tracking-[0.2em]">STEM TAPE / Support</p><h1 className="mt-8 text-3xl uppercase">{data.paid?"Thank you for the support.":"Contribution not completed."}</h1><p className="mt-5 text-xs leading-relaxed">{data.paid?"Stripe has confirmed your contribution to Stem Tape. You’re helping keep the tape rolling.":"Stripe has not confirmed payment. No successful contribution is claimed here."}</p><Link to="/firmware" className="mt-8 inline-block underline">Back to STEM TAPE</Link></main>;}