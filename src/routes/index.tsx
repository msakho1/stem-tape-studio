import { createFileRoute, redirect } from "@tanstack/react-router";
import { LabPage } from "@/device/LabPage";

export const Route = createFileRoute("/")({
  staticData: { sitemap: false },
  beforeLoad: () => {
    throw redirect({ to: "/firmware" });
  },
  component: LabPage,
  head: () => ({
    meta: [
      { title: "Stem Tape — Firmware and Hardware Guide" },
      {
        name: "description",
        content:
          "Load Stem Tape directly to your SP-1 and learn every hardware gesture with the complete firmware and installation guide.",
      },
      { property: "og:title", content: "Stem Tape — Firmware and Hardware Guide" },
      {
        property: "og:description",
        content:
          "Stem Tape firmware for the SP-1: download, installation, recovery and the complete hardware guide.",
      },
      { property: "og:type", content: "website" },
      { name: "twitter:card", content: "summary_large_image" },
    ],
  }),
});

