import { describe, expect, it } from "vitest";
import { LIMITS, limitKey } from "./limits";

describe("attempt limits", () => {
  it("allows 10 owner password attempts per address in 15 minutes", () => {
    expect(LIMITS.ownerAddress).toEqual({ limit: 10, windowSeconds: 900 });
  });
  it("keeps the per-address owner counter separate from the shared one", () => {
    expect(limitKey("ownerAddress", "1.2.3.4")).toBe("limit:ownerAddress:1.2.3.4");
    expect(limitKey("ownerAll")).toBe("limit:ownerAll");
    expect(limitKey("ownerAddress", "1.2.3.4")).not.toBe(limitKey("ownerAddress", "1.2.3.5"));
  });
  it("allows 5 contact messages and 5 uploader reports per address in 15 minutes", () => {
    expect(LIMITS.contact).toEqual({ limit: 5, windowSeconds: 900 });
    expect(LIMITS.uploaderReport).toEqual({ limit: 5, windowSeconds: 900 });
  });
});
