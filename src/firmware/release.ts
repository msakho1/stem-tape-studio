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
  device: "SP-1";
  notes: string[];
}

export const FIRMWARE_RELEASES: readonly FirmwareRelease[] = [
  {
    version: "st78",
    buildTag: "st78",
    status: "validation",
    releaseDate: null,
    fileName: "stemtape-st78.bin",
    url: null,
    sizeBytes: null,
    sha256: null,
    device: "SP-1",
    notes: ["Song library: up to 64 songs, on-device next / previous / restart (in hardware validation)."],
  },
  {
    version: "st77",
    buildTag: "st77",
    status: "validation",
    releaseDate: null,
    fileName: "stemtape-st77.bin",
    url: null,
    sizeBytes: null,
    sha256: null,
    device: "SP-1",
    notes: ["Independent stem scratch (awaiting hardware validation)."],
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
    r.fileName.toLowerCase().endsWith(".bin")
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
  return `${(n / 1048576).toFixed(2)} MiB (${n.toLocaleString("en-US")} bytes)`;
}
