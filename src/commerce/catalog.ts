/** Confirmed merchant terms. Payment readiness is independent of display pricing. */
export const SP1 = {
  name: "Stem Tape for SP-1",
  amount: 17500,
  currency: "usd",
  taxBehavior: "inclusive",
  countries: ["US"],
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