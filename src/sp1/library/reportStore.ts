import type { UploadOutcome } from "./flows";

export const LAST_UPLOAD_REPORT_KEY = "stem-tape:last-library-upload:v1";

export interface StoredUploadReport {
  version: 1;
  savedAt: string;
  deviceKey: string;
  outcome: UploadOutcome;
}

export type ReportStorage = Pick<Storage, "getItem" | "setItem">;

function isOutcome(value: unknown): value is UploadOutcome {
  if (!value || typeof value !== "object") return false;
  const out = value as Partial<UploadOutcome>;
  const c = out.companion;
  return typeof out.songId === "number" && typeof out.generation === "number" &&
    !!c && typeof c.songBytes === "number" && typeof c.wallMs === "number" &&
    typeof c.wallBytesPerSecond === "number" && typeof c.fellBackToU === "boolean";
}

export function loadLastUploadReport(storage: ReportStorage | null): StoredUploadReport | null {
  if (!storage) return null;
  try {
    const raw = storage.getItem(LAST_UPLOAD_REPORT_KEY);
    if (!raw) return null;
    const value = JSON.parse(raw) as Partial<StoredUploadReport>;
    if (value.version !== 1 || typeof value.savedAt !== "string" ||
      typeof value.deviceKey !== "string" || !isOutcome(value.outcome)) return null;
    return value as StoredUploadReport;
  } catch {
    return null;
  }
}

/** Storage failure never fails an upload; the caller still retains the report in memory. */
export function saveLastUploadReport(
  storage: ReportStorage | null,
  deviceKey: string,
  outcome: UploadOutcome,
  now = () => new Date(),
): StoredUploadReport {
  const report: StoredUploadReport = { version: 1, savedAt: now().toISOString(), deviceKey, outcome };
  try { storage?.setItem(LAST_UPLOAD_REPORT_KEY, JSON.stringify(report)); } catch { /* privacy/quota: memory copy remains */ }
  return report;
}
