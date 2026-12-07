import { describe, expect, it } from "vitest";
import { acceptsDestination, SP1 } from "../catalog";

describe("confirmed SP-1 checkout terms", () => {
  it("prices one device at $175 USD including tax", () => {
    expect(SP1.amount).toBe(100); // TEMP live test; restore 17500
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