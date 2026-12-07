import { formatSize } from "@/device/formatSize";
/**
 * Centralized STEM TAPE firmware release configuration.
 *
 * To publish a release: upload the approved .bin as a Lovable asset, then add
 * an entry with status "approved", its asset URL, exact byte size and SHA-256.
 * The download page reads only `currentRelease()`; nothing else changes.
 *
 * Builds still in hardware validation are listed with status "validation" and
 * are never offered for download.
 */
import st81Asset from "@/assets/STEM_TAPE_ST81.bin.asset.json";
import st81ZipAsset from "@/assets/STEM_TAPE_ST81.zip.asset.json";

export type FirmwareStatus = "approved" | "validation";

export interface FirmwareRelease {
  version: string;
  buildTag: string;
  status: FirmwareStatus;
  /** ISO date (YYYY-MM-DD) of public release; null until approved. */
  releaseDate: string | null;
  fileName: string;
  /** Direct URL of the binary (asset pointer URL). null until approved. */
  url: string | null;
  sizeBytes: number | null;
  sha256: string | null;
  /** Download package; binary metadata above remains the approved firmware's identity. */
  archive: { fileName: string; url: string; sizeBytes: number; sha256: string };
  device: "SP-1";
  notes: string[];
}

export const FIRMWARE_RELEASES: readonly FirmwareRelease[] = [
  {
    version: "ST81",
    buildTag: "st81",
    status: "approved",
    releaseDate: "2026-12-07",
    fileName: "STEM_TAPE_ST81.bin",
    url: st81Asset.url,
    sizeBytes: 162092,
    sha256: "cd2c50e54f85af635e80e8a7054ec27123c9e3ac010f2a223279c7e82318ed4f",
    archive: {
      fileName: "STEM_TAPE_ST81.zip",
      url: st81ZipAsset.url,
      sizeBytes: st81ZipAsset.size,
      sha256: "d19b55da95f4bdbf11620ba2757e3acfd27f8a2838dbcca233d57b1fd3a05a11",
    },
    device: "SP-1",
    notes: [
      "Initial public release of STEM TAPE.",
      "Four-track stereo stem playback.",
      "Independent stem volume and solo control.",
      "Master and independent stem scratching.",
      "Independent reverse playback.",
      "Beat-synchronized looping with adjustable lengths.",
      "Varispeed and half-speed playback.",
      "Forward and backward shuttle.",
      "Real-time filter, echo, distortion and stutter effects.",
      "Master and independent stem FX routing.",
      "Dynamic LED feedback.",
      "Multi-song library with approximately 3.8 GB of storage.",
      "Optimized USB uploads at approximately 300 KB/s.",
      "Browser-based companion app for song preparation and library management.",
    ],
  },
];

const SHA256_RE = /^[0-9a-f]{64}$/;

/** A release may be downloaded only when every published field is real. */
export function isDownloadable(r: FirmwareRelease | null | undefined): r is FirmwareRelease & {
  url: string;
  sizeBytes: number;
  sha256: string;
  releaseDate: string;
} {
  return (
    !!r &&
    r.status === "approved" &&
    typeof r.url === "string" &&
    r.url.length > 0 &&
    typeof r.sizeBytes === "number" &&
    r.sizeBytes > 0 &&
    typeof r.sha256 === "string" &&
    SHA256_RE.test(r.sha256) &&
    typeof r.releaseDate === "string" &&
    /^\d{4}-\d{2}-\d{2}$/.test(r.releaseDate) &&
    r.fileName.toLowerCase().endsWith(".bin") &&
    r.archive.fileName.toLowerCase().endsWith(".zip") &&
    r.archive.url.length > 0 &&
    r.archive.sizeBytes > 0 &&
    SHA256_RE.test(r.archive.sha256)
  );
}

/** Newest approved, downloadable release (list order = newest first), or null. */
export function currentRelease(list: readonly FirmwareRelease[] = FIRMWARE_RELEASES) {
  return list.find(isDownloadable) ?? null;
}

/** Newest build still in validation, for an honest status line. */
export function buildInValidation(list: readonly FirmwareRelease[] = FIRMWARE_RELEASES) {
  return list.find((r) => r.status === "validation") ?? null;
}

export function formatBytes(n: number): string {
  return formatSize(n);
}
