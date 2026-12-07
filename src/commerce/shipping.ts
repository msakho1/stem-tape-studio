import { z } from "zod";
import { SHIPPING_ORIGIN, SP1_PARCEL } from "./catalog";

export const deliverySchema = z.object({
  email: z.string().trim().email().max(254),
  name: z.string().trim().min(2).max(100),
  street1: z.string().trim().min(3).max(100),
  street2: z.string().trim().max(100).default(""),
  city: z.string().trim().min(2).max(80),
  state: z.string().trim().toUpperCase().regex(/^[A-Z]{2}$/),
  zip: z.string().trim().regex(/^\d{5}(-\d{4})?$/),
  country: z.literal("US"),
}).strict();
export type Delivery = z.infer<typeof deliverySchema>;

export const rateSchema = z.object({
  object_id: z.string(), amount: z.string(), currency: z.string(),
  provider: z.string(), servicelevel: z.object({ name: z.string() }),
  estimated_days: z.number().nullable().optional(), test: z.boolean().optional(),
});
export const shipmentSchema = z.object({
  object_id: z.string(), object_created: z.string(),
  address_from: z.object({street1:z.string(), city:z.string(), state:z.string(), zip:z.string(), country:z.string()}),
  address_to: z.object({name:z.string(), street1:z.string(), street2:z.string().nullable().optional(), city:z.string(), state:z.string(), zip:z.string(), country:z.string(), email:z.string().nullable().optional()}),
  parcels: z.array(z.object({length:z.string(), width:z.string(), height:z.string(), weight:z.string(), distance_unit:z.string(), mass_unit:z.string()})),
  rates: z.array(rateSchema), test: z.boolean().optional(),
});
export type Shipment = z.infer<typeof shipmentSchema>;

export function rateCents(amount: string, currency: string): number {
  if (currency !== "USD" || !/^\d+\.\d{2}$/.test(amount)) throw new Error("Invalid shipping price.");
  const [dollars, cents] = amount.split(".");
  const result = Number(dollars) * 100 + Number(cents);
  if (!Number.isSafeInteger(result) || result < 0 || result > 100000) throw new Error("Invalid shipping price.");
  return result;
}

/** Only our fixed one-device shipments can become a paid checkout. */
export function validateShipment(shipment: Shipment, now: number, live: boolean): void {
  const created = Date.parse(shipment.object_created);
  if (!Number.isFinite(created) || now - created > 15 * 60 * 1000 || created > now + 60000) throw new Error("Shipping quote expired. Calculate shipping again.");
  const from = shipment.address_from;
  for (const key of ["street1", "city", "state", "zip", "country"] as const) {
    if (from[key].trim().toLowerCase() !== SHIPPING_ORIGIN[key].toLowerCase()) throw new Error("Shipping origin does not match.");
  }
  const parcel = shipment.parcels[0];
  if (shipment.parcels.length !== 1 || !parcel) throw new Error("Invalid shipping package.");
  for (const key of ["length", "width", "height", "weight"] as const) {
    if (Number(parcel[key]) !== Number(SP1_PARCEL[key])) throw new Error("Invalid shipping package.");
  }
  if (parcel.distance_unit !== "in" || parcel.mass_unit !== "lb") throw new Error("Invalid shipping package units.");
  if (shipment.address_to.country !== "US") throw new Error("Shipping is available within the United States only.");
  if (live && shipment.test) throw new Error("Test shipping quotes cannot be used for live payments.");
}