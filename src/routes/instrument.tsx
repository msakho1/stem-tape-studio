import { createFileRoute } from "@tanstack/react-router";
import { LabPage } from "@/device/LabPage";

// The playable web instrument. Not linked from the public pages and kept out of
// search and the sitemap until the owner approves its release.
export const Route = createFileRoute("/instrument")({
  staticData: { sitemap: false },
  component: LabPage,
  head: () => ({
    meta: [
      { title: "Stem Tape — Web Instrument" },
      { name: "description", content: "Play the Stem Tape instrument in your browser on a 3D SP-1." },
      { property: "og:title", content: "Stem Tape — Web Instrument" },
      { property: "og:description", content: "Play the Stem Tape instrument in your browser on a 3D SP-1." },
      { property: "og:type", content: "website" },
      { name: "twitter:card", content: "summary" },
      { name: "robots", content: "noindex" },
    ],
  }),
});
