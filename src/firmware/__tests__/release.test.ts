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
  it("ST84 is the current public release with the approved binary's size and hash", () => {
    const r = currentRelease();
    expect(r?.version).toBe("ST84");
    expect(r?.releaseDate).toBe("2026-12-10");
    expect(r?.sizeBytes).toBe(178568);
    expect(r?.sha256).toBe("60cca8f5d0a1312e1f13759fb60ee9f3d0fa357ad52ec1bee397c1a00c637ead");
    expect(r?.archive.fileName).toBe("STEM_TAPE_ST84.zip");
    expect(r?.archive.sizeBytes).toBe(135057);
    expect(r?.archive.sha256).toBe("8f05031ef9feb3046fbad89d3e5cef73f7e8144eced8669bd8056f60a2ad6467");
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
