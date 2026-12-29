import { FirmwareFeatures } from "@/guide/FirmwareFeatures";
import { StemSeparationAnnouncement } from "@/components/StemSeparationAnnouncement";
import { createFileRoute } from "@tanstack/react-router";
import { SiteHeader } from "@/components/SiteHeader";
import { MashupAnnouncement } from "@/guide/MashupAnnouncement";
import {
  FirmwareDownload,
  InstallSection,
  HardwareGuide,
  CompanionSection,
  RecoverySection,
  HowToGetStemsSection,
} from "@/guide/FirmwarePageSections";

export const Route = createFileRoute("/firmware")({
  staticData: { sitemap: true },
  component: FirmwarePage,
  head: () => ({
    meta: [
      { title: "Free SP-1 Firmware Download & Guide — STEM TAPE" },
      {
        name: "description",
        content:
          "Download the free STEM TAPE firmware for the SP-1, install it in minutes and learn every hardware gesture with animated lessons.",
      },
      { property: "og:title", content: "Free SP-1 Firmware Download & Guide — STEM TAPE" },
      {
        property: "og:description",
        content: "Download the free STEM TAPE firmware for the SP-1, install it in minutes and learn every hardware gesture with animated lessons.",
      },
      { property: "og:type", content: "website" },
      { name: "twitter:card", content: "summary_large_image" },
    ],
  }),
});

function FirmwarePage() {
  return (
    <div className="min-h-screen">
      <SiteHeader active="firmware" />

      <main className="mx-auto w-full max-w-[920px] px-4 pb-24 pt-10 md:px-8">
        <StemSeparationAnnouncement />
        <MashupAnnouncement />
        <FirmwareDownload />
        <FirmwareFeatures />
        <InstallSection />
        <HardwareGuide />
        <CompanionSection />
        <HowToGetStemsSection />
        <RecoverySection />
        <p className="mt-14 text-center font-mono text-[9px] uppercase tracking-[0.2em] text-[var(--ink-faint)]">
          not affiliated with teenage engineering
        </p>
      </main>
    </div>
  );
}
