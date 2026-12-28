import { describe, expect, it } from "vitest";
import { passwordMatches, signOrder, trackingUrl, verifyOrder } from "../tracking";

const S = "x".repeat(64);
describe("order links", () => {
  it("accepts the token for its own order", () => { expect(verifyOrder("cs_live_A", signOrder("cs_live_A", S), S)).toBe(true); });
  it("rejects a token reused for another order", () => { expect(verifyOrder("cs_live_B", signOrder("cs_live_A", S), S)).toBe(false); });
  it("rejects a tampered token", () => { expect(verifyOrder("cs_live_A", signOrder("cs_live_A", S) + "x", S)).toBe(false); });
  it("rejects a token signed with another secret", () => { expect(verifyOrder("cs_live_A", signOrder("cs_live_A", "y".repeat(64)), S)).toBe(false); });
});
describe("owner password", () => {
  it("rejects a wrong password", () => { expect(passwordMatches("nope", "right-one")).toBe(false); });
  it("accepts the right password", () => { expect(passwordMatches("right-one", "right-one")).toBe(true); });
});
describe("carrier tracking links", () => {
  it("builds one per carrier", () => {
    expect(trackingUrl("USPS", "9400 1")).toBe("https://tools.usps.com/go/TrackConfirmAction?tLabels=9400%201");
    expect(trackingUrl("UPS", "1Z9")).toBe("https://www.ups.com/track?tracknum=1Z9");
    expect(trackingUrl("FedEx", "77")).toBe("https://www.fedex.com/fedextrack/?trknbr=77");
    expect(trackingUrl("DHL", "12")).toBe("https://www.dhl.com/us-en/home/tracking.html?tracking-id=12");
  });
});

import { signMessage, verifyMessage } from "../tracking";
const _so = signOrder;
describe("message reply links", () => {
  const id = "4104045b-5f83-4f31-93ca-c381bda9a965";
  it("accepts its own token and rejects others", () => {
    expect(verifyMessage(id, signMessage(id, "s"), "s")).toBe(true);
    expect(verifyMessage("11111111-1111-1111-1111-111111111111", signMessage(id, "s"), "s")).toBe(false);
    expect(verifyMessage(id, signMessage(id, "other"), "s")).toBe(false);
  });
  it("an order token cannot open a message", () => {
    expect(verifyMessage(id, _so(id, "s"), "s")).toBe(false);
  });
});

import { signSupport, verifySupport } from "../tracking";
describe("contribution status keys", () => {
  const req = "4104045b-5f83-4f31-93ca-c381bda9a965";
  it("accepts the key issued for its own contribution", () => { expect(verifySupport(req, signSupport(req, S), S)).toBe(true); });
  it("rejects a key issued for another contribution", () => { expect(verifySupport("11111111-1111-1111-1111-111111111111", signSupport(req, S), S)).toBe(false); });
  it("rejects a missing or guessed key", () => { expect(verifySupport(req, "", S)).toBe(false); expect(verifySupport(req, "cs_live_A", S)).toBe(false); });
  it("rejects an order token reused as a status key", () => { expect(verifySupport(req, signOrder(req, S), S)).toBe(false); });
});
