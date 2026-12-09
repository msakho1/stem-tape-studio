import { describe, expect, it } from "vitest";
import { sanitizeReport, coarsePlatform } from "../sanitizeReport";
import { uploaderReportSchema } from "../schema";

describe("sanitizeReport", () => {
  it("drops audio sample data", () => {
    const r = sanitizeReport({ pcm: new Float32Array(48000), peaks: Array.from({ length: 5000 }, () => 0.5) }) as any;
    expect(r.pcm).toBe("[binary omitted: 192000 bytes]");
    expect(r.peaks).toBe("[5000 numeric values omitted]");
  });
  it("redacts file names, titles and emails", () => {
    const r = sanitizeReport({ title: "My Song", fileName: "a.wav", events: [{ text: "Loaded vocal: Secret Track_vocals.wav from me@x.com" }] }) as any;
    expect(r.title).toBe("[redacted]");
    expect(r.fileName).toBe("[redacted]");
    expect(r.events[0].text).not.toContain("vocals.wav");
    expect(r.events[0].text).not.toContain("me@x.com");
  });
  it("reduces the user agent to browser and OS family", () => {
    expect(coarsePlatform("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 Chrome/131.0.0.0 Safari/537.36")).toBe("Chrome 131 · Windows");
    expect((sanitizeReport({ platform: "Mozilla/5.0 (X11; Linux x86_64) Firefox/133" }) as any).platform).toBe("Firefox 133 · Linux");
  });
  it("keeps diagnostic numbers and stages", () => {
    const r = sanitizeReport({ preparationLifecycle: { pending: [{ stage: "decode", elapsedMs: 31000 }] } }) as any;
    expect(r.preparationLifecycle.pending[0]).toEqual({ stage: "decode", elapsedMs: 31000 });
  });
});

describe("uploaderReportSchema", () => {
  it("requires a description, email optional", () => {
    expect(uploaderReportSchema.safeParse({ description: " ", report: "{}" }).success).toBe(false);
    expect(uploaderReportSchema.safeParse({ description: "stuck", report: "{}" }).success).toBe(true);
    expect(uploaderReportSchema.safeParse({ description: "stuck", email: "bad", report: "{}" }).success).toBe(false);
  });
});
