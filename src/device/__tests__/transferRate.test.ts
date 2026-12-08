import { expect, it } from "vitest";
import { DEFAULT_LEGACY_BPS, DEFAULT_STREAM_BPS, estimateRate, withOutcome } from "../transferRate";
import { summarizePendingUpload } from "../uploadHandoff";

const none = { stream: 0, legacy: 0 };
const out = (transferPath: string, xs: number, st: number) => ({
  companion: { transferPath, wallBytesPerSecond: 1 } as never,
  xstats: { totalBytesPerSecond: xs } as never, stats: { bytesPerSecond: st } as never,
});
it("no device and nothing measured uses 290 KB/s", () => expect(estimateRate("none", none)).toBe(290_000));
it("stream device uses measured stream rate, else 290 KB/s", () => {
  expect(estimateRate("stream", none)).toBe(DEFAULT_STREAM_BPS);
  expect(estimateRate("stream", { stream: 250_000, legacy: 100_000 })).toBe(250_000);
});
it("legacy device uses measured legacy rate, else 122 KB/s", () => {
  expect(estimateRate("legacy", none)).toBe(DEFAULT_LEGACY_BPS);
  expect(estimateRate("legacy", { stream: 250_000, legacy: 110_000 })).toBe(110_000);
});
it("stream and legacy measurements never overwrite each other; mixed paths ignored", () => {
  const a = withOutcome(none, out("st79", 280_000, 999));
  expect(a).toEqual({ stream: 280_000, legacy: 0 });
  const b = withOutcome(a, out("u", 999, 120_000));
  expect(b).toEqual({ stream: 280_000, legacy: 120_000 });
  expect(withOutcome(b, out("mixed-st79-u", 1, 1))).toEqual(b);
});
it("312.77 MB at the default estimates ~18 min, not 42:44", () => {
  const s = summarizePendingUpload([{ blockCount: 312_770_000 / 512 }], estimateRate("none", none));
  expect(Math.round(s.estimatedSeconds!)).toBe(1079);
});
