import { createHmac, timingSafeEqual, createHash } from "node:crypto";

import type { Carrier } from "./carriers";
export { CARRIERS, type Carrier } from "./carriers";

export function trackingUrl(carrier: Carrier, n: string): string {
  const t = encodeURIComponent(n.trim());
  switch (carrier) {
    case "USPS": return `https://tools.usps.com/go/TrackConfirmAction?tLabels=${t}`;
    case "UPS": return `https://www.ups.com/track?tracknum=${t}`;
    case "FedEx": return `https://www.fedex.com/fedextrack/?trknbr=${t}`;
    case "DHL": return `https://www.dhl.com/us-en/home/tracking.html?tracking-id=${t}`;
  }
}

/** HMAC token binding an order link to exactly one Checkout Session. */
export function signOrder(sessionId: string, secret: string): string {
  return createHmac("sha256", secret).update(`order:${sessionId}`).digest("base64url");
}

export function verifyOrder(sessionId: string, token: string, secret: string): boolean {
  const a = createHash("sha256").update(signOrder(sessionId, secret)).digest();
  const b = createHash("sha256").update(token).digest();
  return timingSafeEqual(a, b);
}

export function passwordMatches(input: string, expected: string): boolean {
  const a = createHash("sha256").update(input, "utf8").digest();
  const b = createHash("sha256").update(expected, "utf8").digest();
  return timingSafeEqual(a, b);
}

/** HMAC key binding a contribution status page to the browser request that started it. */
export function signSupport(requestId: string, secret: string): string {
  return createHmac("sha256", secret).update(`support:${requestId}`).digest("base64url");
}

export function verifySupport(requestId: string, key: string, secret: string): boolean {
  const a = createHash("sha256").update(signSupport(requestId, secret)).digest();
  const b = createHash("sha256").update(key).digest();
  return timingSafeEqual(a, b);
}

/** HMAC key binding an SP-1 payment status page to the browser request that started the checkout. */
export function signCheckout(requestId: string, secret: string): string {
  return createHmac("sha256", secret).update(`sp1:${requestId}`).digest("base64url");
}

export function verifyCheckout(requestId: string, key: string, secret: string): boolean {
  const a = createHash("sha256").update(signCheckout(requestId, secret)).digest();
  const b = createHash("sha256").update(key).digest();
  return timingSafeEqual(a, b);
}

/** HMAC token binding a reply link to exactly one contact submission. */
export function signMessage(id: string, secret: string): string {
  return createHmac("sha256", secret).update(`message:${id}`).digest("base64url");
}

export function verifyMessage(id: string, token: string, secret: string): boolean {
  const a = createHash("sha256").update(signMessage(id, secret)).digest();
  const b = createHash("sha256").update(token).digest();
  return timingSafeEqual(a, b);
}
