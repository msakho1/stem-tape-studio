import { createFileRoute } from "@tanstack/react-router";
import { ProductShowcase } from "@/instrument3d/ProductShowcase";

export const Route = createFileRoute("/")({
  staticData: { sitemap: true },
  component: ProductShowcase,
  head: () => ({
    meta: [
      { title: "STEM TAPE — A DJ Deck in Your Pocket" },
      {
        name: "description",
        content:
          "Explore STEM TAPE on SP-1: independent stems, scratching, looping and live song transitions. Play the web instrument and separate stems free in your browser.",
      },
      { property: "og:title", content: "STEM TAPE — A DJ Deck in Your Pocket" },
      {
        property: "og:description",
        content:
          "Four stems. Endless possibilities. Discover STEM TAPE firmware for SP-1, the playable web instrument and free browser-based stem separation.",
      },
      { property: "og:type", content: "website" },
      { name: "twitter:card", content: "summary_large_image" },
    ],
  }),
});

