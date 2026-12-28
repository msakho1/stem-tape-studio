import { SP1, SP1_PARCEL, SHIPPING_ORIGIN, SP1_INVENTORY, unitsLeft } from "@/commerce/catalog";
import { shipmentSchema, validateShipment, rateCents } from "@/commerce/shipping";
import type { Delivery } from "@/commerce/shipping";
import { SUPPORT_PRODUCT, SUPPORT_TIERS, supportAmountSchema } from "@/commerce/support";

const STRIPE_VERSION = "2026-11-18.endive";

function stripeKey(): string {
  const key = process.env["STRIPE_SECRET_KEY"];
  if (!key) throw new Error("Stripe checkout is not configured.");
  return key;
}

export async function stripe(path: string, body?: URLSearchParams, idempotency?: string): Promise<any> {
  const response = await fetch(`https://api.stripe.com/v1/${path}`, {
    method: body ? "POST" : "GET",
    headers: {
      Authorization: `Bearer ${stripeKey()}`, "Stripe-Version": STRIPE_VERSION,
      ...(body ? {"Content-Type":"application/x-www-form-urlencoded"} : {}),
      ...(idempotency ? {"Idempotency-Key":idempotency} : {}),
    },
    ...(body ? {body} : {}),
  });
  const result = await response.json() as any;
  if (!response.ok) {
    console.error("Stripe checkout request failed", response.status, result.error?.code ?? "unknown");
    throw new Error(result.error?.message ?? "Stripe could not prepare checkout. Please try again.");
  }
  return result;
}

async function shippo(path: string, body?: unknown): Promise<unknown> {
  const appKey = process.env["LOVABLE_API_KEY"];
  const connectionKey = process.env["UDC_SHIPPO_API_KEY"];
  if (!appKey || !connectionKey) throw new Error("Shipping is not configured.");
  const response = await fetch(`https://connector-gateway.lovable.dev/udc_shippo/${path}`, {
    method: body ? "POST" : "GET",
    headers: {Authorization:`Bearer ${appKey}`, "X-Connection-Api-Key":connectionKey, "Content-Type":"application/json"},
    ...(body ? {body:JSON.stringify(body)} : {}),
  });
  const text = await response.text();
  if (!response.ok) {
    // Shippo errors can contain customer addresses. Never log the response body.
    console.error("Shippo request failed", response.status);
    throw new Error(`Shipping service could not calculate a rate (${response.status}). Check the address and try again.`);
  }
  return JSON.parse(text);
}

export async function checkoutConfig() {
  const publishableKey = process.env["STRIPE_PUBLISHABLE_KEY"] ?? "";
  if (!/^pk_(live|test)_/.test(publishableKey)) throw new Error("Stripe payment entry is not configured.");
  const live = stripeKey().includes("_live_");
  if (publishableKey.includes("_live_") !== live) throw new Error("Stripe payment key modes do not match.");
  const [price, tax, account] = await Promise.all([stripe(`prices/${SP1.priceId}`), stripe("tax/settings"), stripe("account")]);
  if (!price.active || price.unit_amount !== SP1.amount || price.currency !== SP1.currency || price.tax_behavior !== SP1.taxBehavior || price.livemode !== live) throw new Error("The SP-1 price needs review before checkout.");
  if (tax.status !== "active") throw new Error("Stripe Tax setup is incomplete.");
  if (!account.charges_enabled) throw new Error("Stripe is not yet ready to accept payments.");
  return {publishableKey, live};
}

export async function quoteShipping(delivery: Delivery) {
  const shipment = shipmentSchema.parse(await shippo("shipments/", {
    address_from: SHIPPING_ORIGIN, address_to: delivery, parcels:[SP1_PARCEL], async:false,
    metadata:"stem-tape-sp1",
  }));
  validateShipment(shipment, Date.now(), stripeKey().includes("_live_"));
  const rates = shipment.rates.filter(r => r.currency === "USD" && !(stripeKey().includes("_live_") && r.test)).map(r => ({
    id:r.object_id, amount:rateCents(r.amount,r.currency), provider:r.provider,
    service:r.servicelevel.name, days:r.estimated_days ?? null,
  })).sort((a,b) => a.amount-b.amount);
  if (!rates.length) throw new Error("No shipping options are available for this address. Check the address or try again later.");
  return {shipmentId:shipment.object_id, rates};
}

/** Paid SP-1 sales since inventory was set, counted from Stripe (the order record). */
export async function sp1Stock() {
  let sold = 0, after = "";
  for (let page = 0; page < 10; page++) {
    const r = await stripe(`checkout/sessions?limit=100&status=complete&created[gte]=${SP1_INVENTORY.since}&expand[]=data.line_items${after}`);
    for (const s of r.data) if (s.payment_status === "paid" && s.metadata?.project === "stem-tape" && s.line_items?.data?.[0]?.price?.id === SP1.priceId) sold++;
    if (!r.has_more || !r.data.length) break;
    after = `&starting_after=${r.data[r.data.length - 1].id}`;
  }
  return {left: unitsLeft(sold)};
}

export async function startCheckout(input: {shipmentId:string; rateId:string; email:string; requestId:string; origin:string}) {
  const config = await checkoutConfig();
  if ((await sp1Stock()).left <= 0) throw new Error("The SP-1 is sold out.");
  const shipment = shipmentSchema.parse(await shippo(`shipments/${input.shipmentId}/`));
  validateShipment(shipment, Date.now(), config.live);
  const rate = shipment.rates.find(r => r.object_id === input.rateId);
  if (!rate || (config.live && rate.test)) throw new Error("Shipping option is no longer available.");
  const shippingAmount = rateCents(rate.amount,rate.currency);
  const address = shipment.address_to;
  // The status page is readable only with this key; a session ID alone is not enough.
  const linkSecret = process.env["ORDER_LINK_SECRET"];
  if (!linkSecret) throw new Error("Payment form is unavailable.");
  const {signCheckout} = await import("@/orders/tracking");
  const statusKey = signCheckout(input.requestId, linkSecret);
  const body = new URLSearchParams({
    mode:"payment", ui_mode:"elements", customer_email:input.email,
    "line_items[0][price]":SP1.priceId, "line_items[0][quantity]":"1",
    "automatic_tax[enabled]":"true", "permissions[update_shipping_details]":"server_only",
    "shipping_address_collection[allowed_countries][0]":"US",
    "shipping_options[0][shipping_rate_data][type]":"fixed_amount",
    "shipping_options[0][shipping_rate_data][fixed_amount][amount]":String(shippingAmount),
    "shipping_options[0][shipping_rate_data][fixed_amount][currency]":"usd",
    "shipping_options[0][shipping_rate_data][display_name]":`${rate.provider} — ${rate.servicelevel.name}`,
    "shipping_options[0][shipping_rate_data][tax_behavior]":"inclusive",
    "metadata[project]":"stem-tape", "metadata[request_id]":input.requestId, "metadata[shippo_shipment_id]":shipment.object_id,
    "metadata[shippo_rate_id]":rate.object_id,
    "payment_intent_data[metadata][shippo_shipment_id]":shipment.object_id,
    "payment_intent_data[metadata][shippo_rate_id]":rate.object_id,
    return_url:`${input.origin}/checkout/complete?session_id={CHECKOUT_SESSION_ID}&key=${statusKey}`,
  });
  const session = await stripe("checkout/sessions", body, `sp1-${input.requestId}`);
  // Shippo's verified destination is authoritative; the browser cannot replace it inside Stripe.
  await stripe(`checkout/sessions/${session.id}`, new URLSearchParams({
    "collected_information[shipping_details][name]":address.name,
    "collected_information[shipping_details][address][line1]":address.street1,
    "collected_information[shipping_details][address][line2]":address.street2 ?? "",
    "collected_information[shipping_details][address][city]":address.city,
    "collected_information[shipping_details][address][state]":address.state,
    "collected_information[shipping_details][address][postal_code]":address.zip,
    "collected_information[shipping_details][address][country]":"US",
  }));
  if (!session.client_secret) throw new Error("Stripe did not return a payment form.");
  return {clientSecret:session.client_secret as string, publishableKey:config.publishableKey, sessionId:session.id as string, total:SP1.amount+shippingAmount, live:config.live, statusKey,
    shippingAddress:{name:address.name,address:{line1:address.street1,line2:address.street2 || null,city:address.city,state:address.state,postal_code:address.zip,country:"US"}}};
}

export async function paymentStatus(sessionId: string, key: string) {
  const linkSecret = process.env["ORDER_LINK_SECRET"];
  if (!linkSecret || !key) throw new Error("Payment could not be verified.");
  const session = await stripe(`checkout/sessions/${sessionId}?expand[]=line_items`);
  if (session.metadata?.project !== "stem-tape" || session.line_items?.data?.[0]?.price?.id !== SP1.priceId) throw new Error("This checkout does not belong to Stem Tape.");
  // Only the browser that started this checkout holds the key; sessions without one are refused.
  const requestId = session.metadata?.request_id;
  const {verifyCheckout} = await import("@/orders/tracking");
  if (typeof requestId !== "string" || !verifyCheckout(requestId, key, linkSecret)) throw new Error("Payment could not be verified.");
  if (session.payment_status === "paid") await sendOrderConfirmation(session);
  // Deliberately return no customer information from this public guest endpoint.
  return {paid:session.payment_status === "paid", status:session.status as string, total:session.amount_total as number, currency:session.currency as string};
}

export async function startSupport(input:{amount:number;email:string;requestId:string;origin:string}) {
  const amount=supportAmountSchema.parse(input.amount);
  const publishableKey=process.env["STRIPE_PUBLISHABLE_KEY"] ?? "";
  const live=stripeKey().includes("_live_");
  if (!/^pk_(live|test)_/.test(publishableKey) || publishableKey.includes("_live_")!==live) throw new Error("Stripe payment entry is not configured.");
  let price: string | undefined=SUPPORT_TIERS.find(t=>t.amount===amount)?.price;
  if (!price) {
    // Stored reusable Price, not inline price_data; Stripe remains the catalog owner.
    const created=await stripe("prices",new URLSearchParams({product:SUPPORT_PRODUCT,currency:"usd",unit_amount:String(amount),nickname:`Custom project support — $${(amount/100).toFixed(2)}`}),`stem-tape-support-price-${amount}`);
    price=created.id;
  }
  if (!price) throw new Error("Support price could not be prepared.");
  // The status page is readable only with this key; a session ID alone is not enough.
  const linkSecret=process.env["ORDER_LINK_SECRET"];
  if (!linkSecret) throw new Error("Support checkout is unavailable.");
  const {signSupport}=await import("@/orders/tracking");
  const statusKey=signSupport(input.requestId,linkSecret);
  const session=await stripe("checkout/sessions",new URLSearchParams({
    mode:"payment",ui_mode:"elements",customer_email:input.email,
    "line_items[0][price]":price,"line_items[0][quantity]":"1",
    "metadata[project]":"stem-tape-support","metadata[request_id]":input.requestId,
    return_url:`${input.origin}/support/complete?session_id={CHECKOUT_SESSION_ID}&key=${statusKey}`,
  }),`support-${input.requestId}`);
  if (!session.client_secret) throw new Error("Stripe did not return a payment form.");
  return {clientSecret:session.client_secret as string,publishableKey,sessionId:session.id as string,total:amount,live,statusKey};
}

export async function supportPaymentStatus(sessionId:string,key:string) {
  const linkSecret=process.env["ORDER_LINK_SECRET"];
  if (!linkSecret || !key) throw new Error("Contribution could not be verified.");
  const session=await stripe(`checkout/sessions/${sessionId}?expand[]=line_items`);
  if (session.metadata?.project!=="stem-tape-support" || session.line_items?.data?.[0]?.price?.product!==SUPPORT_PRODUCT) throw new Error("Contribution could not be verified.");
  // Only the browser that started this contribution holds the key; sessions without one are refused.
  const requestId=session.metadata?.request_id;
  const {verifySupport}=await import("@/orders/tracking");
  if (typeof requestId!=="string" || !verifySupport(requestId,key,linkSecret)) throw new Error("Contribution could not be verified.");
  return {paid:session.payment_status==="paid",status:session.status as string,total:session.amount_total as number,currency:session.currency as string};
}
const usd = (cents: number | null | undefined) => `$${((cents ?? 0) / 100).toFixed(2)}`;

/** Order confirmation, deduplicated per Checkout Session by the idempotency key. Never blocks the status reply. */
async function sendOrderConfirmation(session: any) {
  const email = session.customer_details?.email ?? session.customer_email;
  const ship = session.collected_information?.shipping_details;
  const a = ship?.address;
  const shipTo = ship ? [ship.name, a?.line1, a?.line2, a && `${a.city}, ${a.state} ${a.postal_code}`].filter(Boolean) : [];
  const orderNumber = `ST-${String(session.id).slice(-8).toUpperCase()}`;
  const { sendTemplateEmail } = await import("@/lib/email-templates/send-email");
  try {
    await sendTemplateEmail("order-notification", "Mounirsakho01@gmail.com", {
      templateData: { orderNumber, buyerName: session.customer_details?.name, buyerEmail: email,
        total: usd(session.amount_total), shipping: usd(session.total_details?.amount_shipping), shipTo, sessionId: session.id,
        manageUrl: await manageUrl(session.id) },
      idempotencyKey: `order-notification-${session.id}`,
    });
  } catch (e) {
    console.error("order notification email failed", (e as any)?.code ?? "unknown");
  }
  if (!email) return;
  try {
    await sendTemplateEmail("order-confirmation", email, {
      templateData: {
        orderNumber,
        name: session.customer_details?.name?.split(" ")[0],
        itemTotal: usd(session.amount_subtotal), shipping: usd(session.total_details?.amount_shipping),
        total: usd(session.amount_total), shipTo,
      },
      idempotencyKey: `order-confirmation-${session.id}`,
    });
  } catch (e) {
    console.error("order confirmation email failed", (e as any)?.code ?? "unknown");
  }
}

async function manageUrl(sessionId: string) {
  const secret = process.env["ORDER_LINK_SECRET"];
  if (!secret) return "https://stemtape.com/orders";
  const { signOrder } = await import("@/orders/tracking");
  return `https://stemtape.com/orders/${sessionId}?t=${signOrder(sessionId, secret)}`;
}
