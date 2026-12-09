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
  archive: { fileName: "stemtape.zip", url: "/downloads/stemtape.zip", sizeBytes: 800, sha256: "b".repeat(64) },
  device: "SP-1",
  notes: ["n"],
};

describe("firmware release config", () => {
  it("ST82 is the current public release with the approved binary's size and hash", () => {
    const r = currentRelease();
    expect(r?.version).toBe("ST82");
    expect(r?.releaseDate).toBe("2026-12-09");
    expect(r?.sizeBytes).toBe(162632);
    expect(r?.sha256).toBe("7e472c49e46e26965ab90d3081366bd7cff87a535483bb90063acc838a107a50");
    expect(r?.archive.fileName).toBe("STEM_TAPE_ST82.zip");
    expect(r?.archive.sizeBytes).toBe(122334);
    expect(r?.archive.sha256).toBe("9cfc408ec775e2bce7eda333ac1b5276371fcb15bc4192218e3e362c97bf6d51");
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
    ["not a ZIP package", { archive: { ...ok.archive, fileName: "a.bin" } }],
    ["missing package URL", { archive: { ...ok.archive, url: "" } }],
    ["missing package size", { archive: { ...ok.archive, sizeBytes: 0 } }],
    ["bad package hash", { archive: { ...ok.archive, sha256: "xyz" } }],
  ])("refuses %s", (_n, patch) => {
    expect(isDownloadable({ ...ok, ...patch })).toBe(false);
  });
});
