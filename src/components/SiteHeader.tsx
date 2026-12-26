import { Link } from "@tanstack/react-router";
import stemTapeLogo from "@/assets/stemtape-logo.png.asset.json";
import { SupportButton } from "@/components/SupportButton";

export type SiteTab = "home" | "firmware" | "uploader" | "shop" | "about";

const INSTAGRAM_URL =
  "https://www.instagram.com/mounirsakho?igsh=MXI3NDM0ZXBoMGR2ZQ%3D%3D&utm_source=qr";

/** One authoritative tab order for every page: firmware, uploader, buy an sp-1, about. */
function SiteNav({ active, className }: { active: SiteTab; className: string }) {
  return (
    <nav className={className} aria-label="Site">
      {active === "firmware" ? (
        <span className="st-tab" data-on>
          firmware
        </span>
      ) : (
        <Link to="/firmware" reloadDocument={active === "uploader"} className="st-tab">
          firmware
        </Link>
      )}
      {active === "uploader" ? (
        <span className="st-tab" data-on>
          uploader
        </span>
      ) : (
        <Link to="/device" reloadDocument className="st-tab">
          uploader
        </Link>
      )}
      {active === "shop" ? (
        <span className="st-tab" data-on>
          buy an sp-1
        </span>
      ) : (
        <Link to="/shop" reloadDocument={active === "uploader"} className="st-tab">
          buy an sp-1
        </Link>
      )}
      {active === "about" ? (
        <span className="st-tab" data-on>
          about
        </span>
      ) : (
        <Link to="/about" reloadDocument={active === "uploader"} className="st-tab">
          about
        </Link>
      )}
    </nav>
  );
}

/**
 * The site-wide header, shared by every public page so the brand block, the
 * creator credit and the tab order can never drift apart between routes.
 */
export function SiteHeader({
  active,
  wordmark = "STEM TAPE",
  wordmarkTag = "p",
}: {
  active: SiteTab;
  wordmark?: string;
  wordmarkTag?: "p" | "h1";
}) {
  const Wordmark = wordmarkTag;

  return (
    <header className="border-b border-[var(--bench-line)]">
      <div className="flex items-start justify-between gap-4 px-4 pt-3 md:px-8">
        <p className="font-mono text-[9px] uppercase tracking-[0.24em] text-[var(--ink-faint)] md:text-[10px]">
          not affiliated with teenage engineering
        </p>
        <div className="flex shrink-0 items-center gap-4">
          <SiteNav active={active} className="hidden items-center gap-6 lg:flex" />
          <SupportButton reloadDocument={active === "uploader"} />
        </div>
      </div>
      <div className="flex flex-wrap items-center gap-x-8 gap-y-3 px-4 pb-3 pt-2 md:px-8 md:pb-4">
        <div className="flex items-center gap-3">
          <Link to="/" reloadDocument={active === "uploader"} aria-label="Stem Tape home">
            <img
              src={stemTapeLogo.url}
              alt="Stem Tape logo"
              width={120}
              height={120}
              className="h-24 w-24 object-contain md:h-[168px] md:w-[168px]"
            />
          </Link>
          <div>
            <Wordmark className={`${wordmark === "STEM TAPE" ? "st-site-wordmark" : "font-mono"} text-xl tracking-tight text-[var(--ink)]`}>
              {wordmark}
            </Wordmark>
            <p className="font-mono text-[11px] uppercase text-[var(--ink-dim)]">
              Created by{" "}
              <a
                href={INSTAGRAM_URL}
                target="_blank"
                rel="noreferrer noopener"
                className="st-link"
                data-testid="creator-link"
              >
                Mounir Sakho
              </a>
            </p>
          </div>
        </div>
        <SiteNav active={active} className="ml-auto flex items-center gap-6 lg:hidden" />
      </div>
    </header>
  );
}
