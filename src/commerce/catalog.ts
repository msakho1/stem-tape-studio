/** Confirmed merchant terms. Payment readiness is independent of display pricing. */
export const SP1 = {
  name: "Stem Tape for SP-1",
  amount: 17500,
  currency: "usd",
  taxBehavior: "inclusive",
  countries: ["US"],
  priceId: "price_1UjuBvBiGQjNxzb7Zm8Qx6WG",
} as const;

/** Units for sale: paid $175 checkouts created on/after `since` (unix s) count against `units`. */
export const SP1_INVENTORY = { units: 3, since: 1796653000 } as const;

export function unitsLeft(paidSales: number): number {
  return Math.max(0, SP1_INVENTORY.units - paidSales);
}

export const SP1_PARCEL = {
  length: "4", width: "4", height: "3", distance_unit: "in",
  weight: "0.18", mass_unit: "lb",
} as const;

export function acceptsDestination(country: string): boolean {
  return SP1.countries.some((allowed) => allowed === country);
}

export const SHIPPING_ORIGIN = {
  name: "STEM TAPE",
  street1: "276 Fifth Avenue",
  city: "New York",
  state: "NY",
  zip: "10001",
  country: "US",
} as const;