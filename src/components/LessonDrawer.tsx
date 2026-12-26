import { type ReactNode } from "react";

/**
 * The one authoritative lesson disclosure: a bordered row whose title bar
 * opens and closes its body. Every guide surface (hardware lessons, Web
 * lessons, the control reference) renders lessons through this component so
 * the collapse affordance is identical everywhere.
 *
 * It is deliberately presentational: which lessons are open is owned by the
 * parent list, so deep links and "expand all" can drive it from outside.
 */
export function LessonDrawer({
  testId,
  anchorId,
  index,
  title,
  meta,
  open,
  onToggle,
  children,
}: {
  testId: string;
  /** Element id used by in-page anchors (e.g. `hw-mute`). */
  anchorId?: string;
  /** Zero-padded position shown before the title. */
  index?: string;
  title: string;
  meta: string;
  open: boolean;
  onToggle: () => void;
  children: ReactNode;
}) {
  return (
    <div
      id={anchorId}
      data-testid={testId}
      data-open={open}
      className="scroll-mt-24 border border-[var(--bench-line)] bg-[var(--bench-raised)]"
    >
      <button
        type="button"
        className="grid w-full grid-cols-[minmax(0,1fr)_auto] items-start gap-x-3 gap-y-1 px-3 py-2 text-left"
        aria-expanded={open}
        onClick={onToggle}
      >
        <span className="st-lesson-title min-w-0 font-mono text-[12px] leading-snug text-[var(--ink)]">
          {index && <span className="text-[var(--ink-faint)]">{index} · </span>}
          {title}
        </span>
        <span aria-hidden className="shrink-0 font-mono text-[10px] text-[var(--ink-faint)]">
          {open ? "⌃" : "⌄"}
        </span>
        <span className="col-span-2 min-w-0 break-words font-mono text-[10px] uppercase tracking-[0.12em] text-[var(--ink-faint)] sm:col-span-1 sm:col-start-1">
          {meta}
        </span>
      </button>
      {open && <div className="border-t border-[var(--bench-line)] px-3 py-3">{children}</div>}
    </div>
  );
}
