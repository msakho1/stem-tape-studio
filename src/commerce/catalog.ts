/** Confirmed merchant terms. Payment readiness is independent of display pricing. */
export const SP1 = {
  name: "Stem Tape for SP-1",
  amount: 100, // TEMP live test; restore 17500 + price_1UjuBvBiGQjNxzb7Zm8Qx6WG
  currency: "usd",
  taxBehavior: "inclusive",
  countries: ["US"],
  priceId: "price_1UjvITBiGQjNxzb7QbZkuVVC",
} as const;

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