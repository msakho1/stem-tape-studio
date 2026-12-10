import { PRODUCT_FEATURES, PRODUCT_FEATURES_CLOSING } from "@/firmware/features";

/** Permanent features list; editorial two-column grid on desktop, single column on mobile. */
export function FirmwareFeatures() {
  return (
    <section className="st-section mt-14 w-full" aria-labelledby="features" data-testid="fw-features">
      <p className="st-section__title">features</p>
      <h2 id="features" className="sr-only">Features</h2>
      <ol className="m-0 mt-2 grid list-none grid-cols-1 gap-x-12 p-0 md:grid-cols-2">
        {PRODUCT_FEATURES.map((f, i) => (
          <li key={f.title} className="grid grid-cols-[auto_minmax(0,1fr)] gap-x-4 border-t border-[var(--bench-line)] py-5">
            <span className="font-mono text-[11px] leading-[1.9] tracking-[0.12em] text-[var(--signal)]">
              {String(i + 1).padStart(2, "0")}
            </span>
            <div className="min-w-0">
              <h3 className="m-0 font-mono text-[14px] uppercase leading-snug tracking-tight text-[var(--ink)] md:text-[15px]">
                {f.title}
              </h3>
              <p className="m-0 mt-2 max-w-[48ch] font-mono text-[12.5px] leading-[1.85] text-[var(--ink-dim)]">{f.body}</p>
            </div>
          </li>
        ))}
      </ol>
      <p className="m-0 border-t border-[var(--bench-line)] pt-5 font-mono text-[12.5px] leading-[1.85] text-[var(--ink)]">
        {PRODUCT_FEATURES_CLOSING}
      </p>
    </section>
  );
}
