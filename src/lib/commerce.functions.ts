import { createServerFn } from "@tanstack/react-start";
import { z } from "zod";
import { TOO_MANY } from "./limits";
import { deliverySchema } from "@/commerce/shipping";
import { supportAmountSchema } from "@/commerce/support";

export const getCheckoutConfig = createServerFn({method:"GET"}).handler(async () => {
  const {checkoutConfig} = await import("./commerce.server");
  try { return {ok:true as const, ...await checkoutConfig()}; }
  catch (e) { return {ok:false as const, message:e instanceof Error ? e.message : "Checkout is unavailable."}; }
});

export const getShippingQuote = createServerFn({method:"POST"}).inputValidator((data) => deliverySchema.parse(data)).handler(async ({data}) => {
  if (!(await (await import("./limits.server")).allowPublic("shippingQuote"))) return {ok:false as const, message:TOO_MANY};
  const {quoteShipping} = await import("./commerce.server");
  try { return {ok:true as const, ...await quoteShipping(data)}; }
  catch (e) { return {ok:false as const, message:e instanceof Error ? e.message : "Shipping is unavailable."}; }
});

const originSchema = z.string().url().refine(origin => [
  "http://localhost:8080", "https://stem-tape-studio.lovable.app",
  "https://stemtape.com", "https://www.stemtape.com",
  "https://id-preview--8d712038-3bb5-48fe-bd49-527853c64977.lovable.app",
].includes(origin), "Invalid checkout origin.");
export const createSp1Checkout = createServerFn({method:"POST"}).inputValidator((data) => z.object({
  shipmentId:z.string().regex(/^[a-f0-9]{32}$/), rateId:z.string().regex(/^[a-f0-9]{32}$/),
  email:z.string().email().max(254), requestId:z.string().uuid(), origin:originSchema,
}).strict().parse(data)).handler(async ({data}) => {
  if (!(await (await import("./limits.server")).allowPublic("sp1Checkout"))) return {ok:false as const, message:TOO_MANY};
  const {startCheckout} = await import("./commerce.server");
  try { return {ok:true as const, ...await startCheckout(data)}; }
  catch (e) { return {ok:false as const, message:e instanceof Error ? e.message : "Payment form is unavailable."}; }
});

export const getSp1PaymentStatus = createServerFn({method:"GET"}).inputValidator((data) => z.object({sessionId:z.string().regex(/^cs_(live|test)_[A-Za-z0-9]+$/),key:z.string().max(128)}).parse(data)).handler(async ({data}) => {
  const {paymentStatus} = await import("./commerce.server");
  return paymentStatus(data.sessionId, data.key);
});

export const createSupportCheckout=createServerFn({method:"POST"}).inputValidator(data=>z.object({amount:supportAmountSchema,email:z.string().email().max(254),requestId:z.string().uuid(),origin:originSchema}).strict().parse(data)).handler(async({data})=>{
  if (!(await (await import("./limits.server")).allowPublic("supportCheckout"))) return {ok:false as const, message:TOO_MANY};
  const {startSupport}=await import("./commerce.server");
  try {return {ok:true as const,...await startSupport(data)};}
  catch(e){return {ok:false as const,message:e instanceof Error?e.message:"Support checkout is unavailable."};}
});
export const getSupportPaymentStatus=createServerFn({method:"GET"}).inputValidator(data=>z.object({sessionId:z.string().regex(/^cs_(live|test)_[A-Za-z0-9]+$/),key:z.string().max(128)}).parse(data)).handler(async({data})=>{
  const {supportPaymentStatus}=await import("./commerce.server");
  return supportPaymentStatus(data.sessionId,data.key);
});
export const getSp1Stock = createServerFn({method:"GET"}).handler(async () => {
  const {sp1Stock} = await import("./commerce.server");
  try { return {ok:true as const, ...await sp1Stock()}; }
  catch { return {ok:false as const, left:null}; }
});
