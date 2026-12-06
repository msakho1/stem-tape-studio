/**
 * Open/closed bookkeeping for lesson lists.
 *
 * Kept free of React and of the DOM so the collapse rules can be tested
 * directly: which lessons are open is plain state owned by the list, and the
 * only outside force that opens one is an in-page anchor.
 */

export type OpenLessons = ReadonlySet<string>;

/** Open `id`, or close it if it is already open. Everything else is untouched. */
export function toggleLesson(cur: OpenLessons, id: string): Set<string> {
  const next = new Set(cur);
  if (next.has(id)) next.delete(id);
  else next.add(id);
  return next;
}

/** Every id open — the "expand all" case. */
export function openAllLessons(ids: readonly string[]): Set<string> {
  return new Set(ids);
}

/** Nothing open — the "collapse all" case. */
export function collapseAllLessons(): Set<string> {
  return new Set();
}

/**
 * The lesson a hash points at, or null.
 *
 * `#hw-mute` with prefix `hw-` yields `mute`; a hash aimed at anything else
 * (a section anchor such as `#sec-mixing`, or bare `#`) yields null so a
 * section jump never silently opens a lesson.
 */
export function lessonIdFromHash(hash: string, prefix: string): string | null {
  const raw = hash.startsWith("#") ? hash.slice(1) : hash;
  if (!raw.startsWith(prefix)) return null;
  const id = raw.slice(prefix.length);
  return id.length > 0 ? id : null;
}
