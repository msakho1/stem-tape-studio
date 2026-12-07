import { describe, expect, it } from "vitest";
import { LAST_UPLOAD_REPORT_KEY, loadLastUploadReport, saveLastUploadReport, type ReportStorage } from "../reportStore";
import type { UploadOutcome } from "../flows";

function outcome(): UploadOutcome {
  return {
    songId: 7,
    generation: 9,
    position: 2,
    stats: null,
    xstats: null,
    companion: {
      queries: 1,
      resends: 2,
      ackResyncBytes: 3,
      cacheFillMs: 4,
      fellBackToU: true,
      wallMs: 5000,
      wallBytesPerSecond: 3276.8,
      songBytes: 16384,
      transferPath: "mixed-st79-u",
      fastUploadEligible: true,
      negotiatedWindow: 6,
      negotiations: [{ firstSeq: 0, window: 6, burst: 3, rxChunk: 1024, frameBytes: 8208, headerBytes: 16, ackBytes: 12, streamVersion: 1 }],
      fallbacks: [{ fromSeq: 3, reason: "test fallback", code: 7 }],
      st79MaxNextSeq: 3,
      uSectors: 1,
      uRetries: 2,
    },
  };
}

function memoryStorage(): ReportStorage & { data: Map<string, string> } {
  const data = new Map<string, string>();
  return { data, getItem: k => data.get(k) ?? null, setItem: (k, v) => { data.set(k, v); } };
}

describe("last upload report persistence", () => {
  it("round-trips every measurement across storage instances", () => {
    const storage = memoryStorage();
    const saved = saveLastUploadReport(storage, "sp1:test", outcome(), () => new Date("2026-12-07T03:00:40.093Z"));
    expect(saved.savedAt).toBe("2026-12-07T03:00:40.093Z");
    expect(storage.data.has(LAST_UPLOAD_REPORT_KEY)).toBe(true);
    const loaded = loadLastUploadReport(storage);
    expect(loaded).toEqual(saved);
    expect(loaded?.outcome.companion.negotiatedWindow).toBe(6);
    expect(loaded?.outcome.companion.fallbacks[0]).toEqual({ fromSeq: 3, reason: "test fallback", code: 7 });
    expect(loaded?.outcome.companion.wallBytesPerSecond).toBe(3276.8);
  });

  it("rejects missing, malformed and incompatible reports", () => {
    const storage = memoryStorage();
    expect(loadLastUploadReport(storage)).toBeNull();
    storage.data.set(LAST_UPLOAD_REPORT_KEY, "not json");
    expect(loadLastUploadReport(storage)).toBeNull();
    storage.data.set(LAST_UPLOAD_REPORT_KEY, JSON.stringify({ version: 1, savedAt: "now", deviceKey: "x", outcome: {} }));
    expect(loadLastUploadReport(storage)).toBeNull();
    expect(loadLastUploadReport(null)).toBeNull();
  });

  it("keeps an in-memory report when persistent storage is unavailable", () => {
    const storage: ReportStorage = { getItem: () => null, setItem: () => { throw new Error("quota"); } };
    const saved = saveLastUploadReport(storage, "sp1:test", outcome());
    expect(saved.outcome.companion.transferPath).toBe("mixed-st79-u");
  });
});
