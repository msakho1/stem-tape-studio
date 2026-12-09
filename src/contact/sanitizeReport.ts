/**
 * Strips a local diagnostic report down to what is safe to send:
 * no audio samples, no file names/titles, no email addresses, bounded size.
 * Pure function; runs in the browser before the user reviews the report.
 */
const SENSITIVE_KEY = /^(name|names|filename|fileName|file|files|title|artist|album|path|label|email)$/i;
const AUDIO_EXT = /[^\s"'/\\:,()[\]]+\.(wav|wave|mp3|aiff?|flac|m4a|ogg|opus|aac|alac|caf)\b/gi;
const EMAIL = /[A-Z0-9._%+-]+@[A-Z0-9.-]+\.[A-Z]{2,}/gi;
const MAX_ARRAY = 200;
const MAX_STRING = 2000;

function scrubString(s: string): string {
  const out = s.replace(AUDIO_EXT, "[file]").replace(EMAIL, "[email]");
  return out.length > MAX_STRING ? `${out.slice(0, MAX_STRING)}…[truncated]` : out;
}

/** Coarse browser/OS family only, not the full user-agent fingerprint. */
export function coarsePlatform(ua: string): string {
  const browser = /Firefox\/(\d+)/.exec(ua)?.[0] ?? /Edg\/(\d+)/.exec(ua)?.[0] ?? /Chrome\/(\d+)/.exec(ua)?.[0] ?? (/Safari\//.test(ua) ? "Safari" : "unknown");
  const os = /Windows/.test(ua) ? "Windows" : /Mac OS X/.test(ua) ? "macOS" : /Android/.test(ua) ? "Android" : /Linux/.test(ua) ? "Linux" : /iPhone|iPad/.test(ua) ? "iOS" : "unknown";
  return `${browser.replace("/", " ")} · ${os}`;
}

export function sanitizeReport(value: unknown, depth = 0): unknown {
  if (depth > 12) return "[depth limit]";
  if (value === null || typeof value === "boolean" || typeof value === "number") return value;
  if (typeof value === "string") return scrubString(value);
  if (typeof value === "bigint") return value.toString();
  if (ArrayBuffer.isView(value) || value instanceof ArrayBuffer) return `[binary omitted: ${(value as ArrayBuffer).byteLength} bytes]`;
  if (typeof Blob !== "undefined" && value instanceof Blob) return `[blob omitted: ${value.size} bytes]`;
  if (Array.isArray(value)) {
    if (value.length > MAX_ARRAY && value.every((v) => typeof v === "number")) return `[${value.length} numeric values omitted]`;
    const kept = value.slice(0, MAX_ARRAY).map((v) => sanitizeReport(v, depth + 1));
    if (value.length > MAX_ARRAY) kept.push(`[${value.length - MAX_ARRAY} more entries omitted]`);
    return kept;
  }
  if (typeof value === "object") {
    const out: Record<string, unknown> = {};
    for (const [k, v] of Object.entries(value as Record<string, unknown>)) {
      if (typeof v === "function") continue;
      if (SENSITIVE_KEY.test(k)) { out[k] = v == null ? v : "[redacted]"; continue; }
      if (k === "platform" && typeof v === "string") { out[k] = coarsePlatform(v); continue; }
      out[k] = sanitizeReport(v, depth + 1);
    }
    return out;
  }
  return undefined;
}
