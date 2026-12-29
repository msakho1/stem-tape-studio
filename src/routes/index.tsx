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
          "STEM TAPE is free firmware that turns the Teenage Engineering SP-1 into a pocket DJ deck: four stems, scratching, looping, live effects and song mashups.",
      },
      { property: "og:title", content: "STEM TAPE — A DJ Deck in Your Pocket" },
      {
        property: "og:description",
        content:
          "STEM TAPE is free firmware that turns the Teenage Engineering SP-1 into a pocket DJ deck: four stems, scratching, looping, live effects and song mashups.",
      },
      { property: "og:type", content: "website" },
      { name: "twitter:card", content: "summary_large_image" },
    ],
  }),
});

