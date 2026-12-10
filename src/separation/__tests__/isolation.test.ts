import { describe, expect, it } from "vitest";
import { isolateUploader } from "../isolation";

describe("route-specific separation isolation", () => {
  it("isolates uploader HTML while preserving response headers and status", () => {
    const response = isolateUploader(new Request("https://stemtape.com/device?test=1"), new Response("ok", { headers: { "content-type": "text/html", "x-test": "retained" } }));
    expect(response.headers.get("cross-origin-opener-policy")).toBe("same-origin");
    expect(response.headers.get("cross-origin-embedder-policy")).toBe("require-corp");
    expect(response.headers.get("x-test")).toBe("retained");
  });
  it("leaves Stripe, other pages and data responses unchanged", () => {
    for (const path of ["/checkout", "/support", "/shop", "/firmware", "/api/public/stripe", "/device/other"]) {
      const response = new Response("ok", { headers: { "content-type": "text/html" } });
      expect(isolateUploader(new Request(`https://stemtape.com${path}`), response)).toBe(response);
    }
    const data = new Response("{}", { headers: { "content-type": "application/json" } });
    expect(isolateUploader(new Request("https://stemtape.com/device"), data)).toBe(data);
  });
});