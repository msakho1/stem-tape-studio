/** Attempt limits per visitor address (and, where noted, for everyone together). Pure: shared by server code and tests. */
export const LIMITS = {
  // Owner password: the address limit is taken first so a blocked address cannot use up everyone's attempts.
  ownerAddress: { limit: 10, windowSeconds: 15 * 60 },
  ownerAll: { limit: 3000, windowSeconds: 60 * 60 },
  contact: { limit: 5, windowSeconds: 15 * 60 },
  uploaderReport: { limit: 5, windowSeconds: 15 * 60 },
  shippingQuote: { limit: 30, windowSeconds: 15 * 60 },
  sp1Checkout: { limit: 10, windowSeconds: 15 * 60 },
  supportCheckout: { limit: 10, windowSeconds: 15 * 60 },
} as const;
export type LimitName = keyof typeof LIMITS;

export const TOO_MANY = "Too many attempts. Please wait a few minutes and try again.";

/** Database key for a limit; `address` omitted means the shared, all-visitors counter. */
export function limitKey(name: LimitName, address?: string): string {
  return address === undefined ? `limit:${name}` : `limit:${name}:${address}`;
}
