import { describe, expect, it } from "vitest";
import { acceptsDestination, SP1 } from "../catalog";

describe("confirmed SP-1 checkout terms", () => {
  it("prices one device at $175 USD including tax", () => {
    expect(SP1.amount).toBe(17500);
    expect(SP1.currency).toBe("usd");
    expect(SP1.taxBehavior).toBe("inclusive");
  });
  it("accepts only United States shipping destinations", () => {
    expect(acceptsDestination("US")).toBe(true);
    expect(acceptsDestination("CA")).toBe(false);
    expect(acceptsDestination("GB")).toBe(false);
    expect(acceptsDestination("")).toBe(false);
  });
});
import { unitsLeft, SP1_INVENTORY } from "@/commerce/catalog";
describe("SP-1 inventory", () => {
  it("starts at 3 units and never goes below zero", () => {
    expect(SP1_INVENTORY.units).toBe(3);
    expect(unitsLeft(0)).toBe(3); expect(unitsLeft(2)).toBe(1); expect(unitsLeft(3)).toBe(0); expect(unitsLeft(5)).toBe(0);
  });
});
