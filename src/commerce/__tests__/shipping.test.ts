import { describe, expect, it } from "vitest";
import { SHIPPING_ORIGIN, SP1_PARCEL } from "../catalog";
import { deliverySchema, rateCents, validateShipment } from "../shipping";
import type { Shipment } from "../shipping";

const now = Date.parse("2026-12-07T05:00:00Z");
const fixture = (): Shipment => ({
  object_id:"fixture-shipment", object_created:new Date(now).toISOString(),
  address_from:{...SHIPPING_ORIGIN},
  address_to:{name:"Test recipient",street1:"276 Fifth Avenue",city:"New York",state:"NY",zip:"10001",country:"US"},
  parcels:[{...SP1_PARCEL}], rates:[], test:false,
});

describe("SP-1 shipping validation", () => {
  it("uses the owner's final 4 × 4 × 3 inch / 0.18 lb package", () => {
    expect(SP1_PARCEL).toEqual({length:"4",width:"4",height:"3",distance_unit:"in",weight:"0.18",mass_unit:"lb"});
    expect(() => validateShipment(fixture(),now,true)).not.toThrow();
  });
  it("rejects non-US destinations on the input and provider response paths", () => {
    expect(deliverySchema.safeParse({email:"test@example.com",name:"Test recipient",street1:"276 Fifth Avenue",city:"Toronto",state:"ON",zip:"10001",country:"CA"}).success).toBe(false);
    const shipment=fixture();shipment.address_to.country="CA";
    expect(()=>validateShipment(shipment,now,true)).toThrow("United States only");
  });
  it("rejects a substituted origin", () => {
    const shipment=fixture();shipment.address_from.street1="Other origin";
    expect(()=>validateShipment(shipment,now,true)).toThrow("origin");
  });
  it("rejects the old incorrect weight", () => {
    const shipment=fixture();shipment.parcels[0]!.weight="0.05";
    expect(()=>validateShipment(shipment,now,true)).toThrow("package");
  });
  it("rejects expired quotes", () => {
    expect(()=>validateShipment(fixture(),now+16*60000,true)).toThrow("expired");
  });
  it("never accepts test shipping for live payment", () => {
    const shipment=fixture();shipment.test=true;
    expect(()=>validateShipment(shipment,now,true)).toThrow("Test shipping");
  });
  it("converts provider USD prices exactly and rejects client-like malformed prices", () => {
    expect(rateCents("6.29","USD")).toBe(629);
    expect(rateCents("0.00","USD")).toBe(0);
    expect(()=>rateCents("6.29","EUR")).toThrow();
    expect(()=>rateCents("-1.00","USD")).toThrow();
    expect(()=>rateCents("6.299","USD")).toThrow();
  });
});