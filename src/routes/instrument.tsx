import { createFileRoute } from "@tanstack/react-router";
import { LabPage } from "@/device/LabPage";

// The playable web instrument. Not linked from the public pages and kept out of
// search and the sitemap until the owner approves its release.
export const Route = createFileRoute("/instrument")({
  staticData: { sitemap: false },
  component: LabPage,
  head: () => ({
    meta: [
      { title: "Web Instrument — STEM TAPE" },
      { name: "description", content: "Play the STEM TAPE instrument in your browser on a 3D SP-1: mix, scratch and loop four stems in real time." },
      { property: "og:title", content: "Web Instrument — STEM TAPE" },
      { property: "og:description", content: "Play the STEM TAPE instrument in your browser on a 3D SP-1: mix, scratch and loop four stems in real time." },
      { property: "og:type", content: "website" },
      { name: "twitter:card", content: "summary" },
      { name: "robots", content: "noindex" },
    ],
  }),
});
