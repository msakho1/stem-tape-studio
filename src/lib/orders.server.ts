import { SP1 } from "@/commerce/catalog";
import { stripe } from "@/lib/commerce.server";
import { signOrder, trackingUrl, type Carrier } from "@/orders/tracking";

export type OrderDto = {
  sessionId: string; orderNumber: string; created: number; total: string; shipping: string;
  buyerName: string; buyerEmail: string; shipTo: string[];
  carrier: string | null; trackingNumber: string | null; shippedAt: string | null; token: string;
};

const usd = (c: number | null | undefined) => `$${((c ?? 0) / 100).toFixed(2)}`;
export const orderNumberOf = (id: string) => `ST-${id.slice(-8).toUpperCase()}`;

function toDto(s: any): OrderDto {
  const ship = s.collected_information?.shipping_details; const a = ship?.address; const pi = s.payment_intent;
  return {
    sessionId: s.id, orderNumber: orderNumberOf(s.id), created: s.created, total: usd(s.amount_total),
    shipping: usd(s.total_details?.amount_shipping), buyerName: s.customer_details?.name ?? ship?.name ?? "",
    buyerEmail: s.customer_details?.email ?? s.customer_email ?? "",
    shipTo: ship ? [ship.name, a?.line1, a?.line2, a && `${a.city}, ${a.state} ${a.postal_code}`].filter(Boolean) : [],
    carrier: pi?.shipping?.carrier ?? null, trackingNumber: pi?.shipping?.tracking_number ?? null,
    shippedAt: pi?.metadata?.shipped_at ?? null, token: signOrder(s.id, process.env["ORDER_LINK_SECRET"] ?? ""),
  };
}

const isOurs = (s: any) => s.metadata?.project === "stem-tape" && s.line_items?.data?.[0]?.price?.id === SP1.priceId;

async function readSession(sessionId: string) {
  const s = await stripe(`checkout/sessions/${sessionId}?expand[]=line_items&expand[]=payment_intent`);
  if (!isOurs(s) || s.payment_status !== "paid") throw new Error("Order not found.");
  return s;
}

export async function listOrders(): Promise<OrderDto[]> {
  const r = await stripe(`checkout/sessions?limit=50&status=complete&expand[]=data.line_items&expand[]=data.payment_intent`);
  return (r.data as any[]).filter((s) => isOurs(s) && s.payment_status === "paid").map(toDto);
}

export async function getOrder(sessionId: string) { return toDto(await readSession(sessionId)); }

export async function shipOrder(sessionId: string, carrier: Carrier, trackingNumber: string) {
  const s = await readSession(sessionId);
  const pi = s.payment_intent; const ship = pi?.shipping;
  if (!pi?.id || !ship?.address) throw new Error("This order has no shipping address on file.");
  const body = new URLSearchParams();
  body.set("shipping[name]", ship.name ?? "");
  for (const k of ["line1", "line2", "city", "state", "postal_code", "country"]) if (ship.address[k]) body.set(`shipping[address][${k}]`, ship.address[k]);
  if (ship.phone) body.set("shipping[phone]", ship.phone);
  body.set("shipping[carrier]", carrier);
  body.set("shipping[tracking_number]", trackingNumber);
  body.set("metadata[shipped_at]", new Date().toISOString());
  await stripe(`payment_intents/${pi.id}`, body);
  const dto = toDto({ ...s, payment_intent: { ...pi, shipping: { ...ship, carrier, tracking_number: trackingNumber }, metadata: { ...pi.metadata, shipped_at: body.get("metadata[shipped_at]") } } });
  let emailed = false;
  if (dto.buyerEmail) {
    const { sendTemplateEmail } = await import("@/lib/email-templates/send-email");
    const r = await sendTemplateEmail("order-shipped", dto.buyerEmail, {
      templateData: { orderNumber: dto.orderNumber, name: dto.buyerName.split(" ")[0], carrier, trackingNumber, trackingUrl: trackingUrl(carrier, trackingNumber), shipTo: dto.shipTo },
      idempotencyKey: `order-shipped-${sessionId}-${trackingNumber}`,
    });
    emailed = r.sent;
  }
  return { order: dto, emailed };
}
