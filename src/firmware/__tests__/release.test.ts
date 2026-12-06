import { describe, expect, it } from "vitest";
import { FIRMWARE_RELEASES, currentRelease, isDownloadable, type FirmwareRelease } from "@/firmware/release";

const ok: FirmwareRelease = {
  version: "1.0.0",
  buildTag: "stXX",
  status: "approved",
  releaseDate: "2027-01-01",
  fileName: "stemtape.bin",
  url: "/__l5e/assets-v1/x/stemtape.bin",
  sizeBytes: 1000,
  sha256: "a".repeat(64),
  device: "SP-1",
  notes: ["n"],
};

describe("firmware release config", () => {
  it("ships no downloadable build until one is approved", () => {
    expect(currentRelease()).toBeNull();
    expect(FIRMWARE_RELEASES.every((r) => r.status !== "approved" || isDownloadable(r))).toBe(true);
  });
  it("a fully specified approved release is downloadable", () => {
    expect(isDownloadable(ok)).toBe(true);
    expect(currentRelease([ok])).toBe(ok);
  });
  it.each([
    ["validation status", { status: "validation" as const }],
    ["missing url", { url: null }],
    ["bad sha", { sha256: "xyz" }],
    ["missing size", { sizeBytes: null }],
    ["missing date", { releaseDate: null }],
    ["not a .bin", { fileName: "a.uf2" }],
  ])("refuses %s", (_n, patch) => {
    expect(isDownloadable({ ...ok, ...patch })).toBe(false);
  });
});
