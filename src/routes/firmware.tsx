import { createFileRoute, Link } from "@tanstack/react-router";
import stemTapeLogo from "@/assets/stemtape-logo.png.asset.json";
import { SupportButton } from "@/components/SupportButton";
import {
  FirmwareDownload,
  InstallSection,
  HardwareGuide,
  CompanionSection,
  RecoverySection,
} from "@/guide/FirmwarePageSections";

export const Route = createFileRoute("/firmware")({
  component: FirmwarePage,
  head: () => ({
    meta: [
      { title: "Firmware — Stem Tape" },
      {
        name: "description",
        content:
          "Download STEM TAPE firmware for the SP-1, install it, and learn every hardware gesture with animated lessons.",
      },
      { property: "og:title", content: "Firmware — Stem Tape" },
      {
        property: "og:description",
        content: "STEM TAPE firmware for the SP-1: download, install and the complete hardware guide.",
      },
      { property: "og:type", content: "website" },
      { name: "twitter:card", content: "summary_large_image" },
    ],
  }),
});

function FirmwarePage() {
  return (
    <div className="min-h-screen">
      {/* ---------- site header ---------- */}
      <header className="border-b border-[var(--bench-line)]">
        <div className="flex items-start justify-between gap-4 px-4 pt-3 md:px-8">
          <p className="font-mono text-[9px] uppercase tracking-[0.24em] text-[var(--ink-faint)] md:text-[10px]">
            not affiliated with teenage engineering
          </p>
          <div className="flex shrink-0 items-center gap-4">
            <nav className="hidden items-center gap-6 lg:flex" aria-label="Site">
              <Link to="/shop" className="st-tab">
                buy an sp-1
              </Link>
              <Link to="/device" className="st-tab">
                uploader
              </Link>
              <Link to="/about" className="st-tab">
                about
              </Link>
              <span className="st-tab" data-on>
                firmware
              </span>
            </nav>
            <SupportButton />
          </div>
        </div>
        <div className="flex flex-wrap items-center gap-x-8 gap-y-3 px-4 pb-3 pt-2 md:px-8 md:pb-4">
          <div className="flex items-center gap-3">
            <Link to="/" aria-label="Stem Tape home">
              <img src={stemTapeLogo.url} alt="Stem Tape logo" width={120} height={120} className="h-16 w-16 object-contain md:h-[120px] md:w-[120px]" />
            </Link>
            <div>
              <p className="font-mono text-xl tracking-tight text-[var(--ink)]">STEM TAPE</p>
              <p className="font-mono text-[11px] uppercase text-[var(--ink-dim)]">
                Created by{" "}
                <a
                  href="https://www.instagram.com/mounirsakho?igsh=MXI3NDM0ZXBoMGR2ZQ%3D%3D&utm_source=qr"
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
          <nav className="ml-auto flex items-center gap-6 lg:hidden" aria-label="Site">
            <Link to="/shop" className="st-tab">
              buy an sp-1
            </Link>
            <Link to="/device" className="st-tab">
              uploader
            </Link>
            <Link to="/about" className="st-tab">
              about
            </Link>
            <span className="st-tab" data-on>
              firmware
            </span>
          </nav>
        </div>
      </header>

      <main className="mx-auto w-full max-w-[920px] px-4 pb-24 pt-10 md:px-8">
        <FirmwareDownload />
        <InstallSection />
        <HardwareGuide />
        <CompanionSection />
        <RecoverySection />
        <p className="mt-14 text-center font-mono text-[9px] uppercase tracking-[0.2em] text-[var(--ink-faint)]">
          not affiliated with teenage engineering
        </p>
      </main>
    </div>
  );
}
