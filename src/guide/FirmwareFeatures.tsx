import { AudioLines, Disc3, Library, RefreshCw, Shuffle, SlidersHorizontal, type LucideIcon } from "lucide-react";
import { PRODUCT_FEATURES, PRODUCT_FEATURES_CLOSING } from "@/firmware/features";

/** Emblems by feature position (matches PRODUCT_FEATURES order). */
const EMBLEMS: LucideIcon[] = [AudioLines, Shuffle, Disc3, RefreshCw, SlidersHorizontal, Library];

/** Permanent features list: emblem, title and copy in a two-column grid. */
export function FirmwareFeatures() {
  return (
    <section className="st-section mt-14 w-full" aria-labelledby="features" data-testid="fw-features">
      <h2 id="features" className="m-0 font-mono text-[22px] uppercase leading-tight tracking-tight text-[var(--ink)] md:text-[26px]">
        Features
      </h2>
      <ul className="m-0 mt-8 grid list-none grid-cols-2 gap-x-6 gap-y-10 p-0 md:gap-x-12">
        {PRODUCT_FEATURES.map((f, i) => {
          const Icon = EMBLEMS[i] ?? AudioLines;
          return (
            <li key={f.title} className="min-w-0">
              <Icon aria-hidden="true" className="h-8 w-8 text-[var(--ink)] md:h-9 md:w-9" strokeWidth={2} />
              <h3 className="m-0 mt-5 font-mono text-[14px] uppercase leading-snug tracking-tight text-[var(--ink)] md:text-[16px]">
                {f.title}
              </h3>
              <p className="m-0 mt-2 max-w-[44ch] font-mono text-[12px] leading-[1.8] text-[var(--ink-dim)] md:text-[12.5px]">{f.body}</p>
            </li>
          );
        })}
      </ul>
      <p className="m-0 mt-10 border-t border-[var(--bench-line)] pt-5 font-mono text-[12.5px] leading-[1.85] text-[var(--ink)]">
        {PRODUCT_FEATURES_CLOSING}
      </p>
    </section>
  );
}
