import { expect, it } from "vitest";
import { completePreparedUpload, visibleLibrarySongs } from "../uploadHandoff";
import { memoryLibrary, type LocalSong } from "@/sp1/library/localLibrary";

const draft: LocalSong = {
  localId: "draft", contentIdHex: "00", title: "New song", artist: "", bpm: 120,
  downbeatFrame: 0, frames: 510, durationSeconds: 510 / 48000, sectorCount: 1,
  blockCount: 16, originalFrames: [510, 510, 510, 510], stemChecksums: [1, 2, 3, 4],
  songChecksum: 5, chunkCount: 1, addedAt: 0, pendingUpload: true,
};
it("processing and incomplete upload do not publish a draft into Your Song Library", async () => {
  const store = memoryLibrary();
  await store.put(draft);
  expect(visibleLibrarySongs(await store.list())).toEqual([]);
  expect((await store.get("draft"))?.pendingUpload).toBe(true);
});
it("confirmed completion publishes the saved song and survives rereading storage", async () => {
  const store = memoryLibrary();
  await store.put(draft);
  await completePreparedUpload(store, "draft");
  expect(visibleLibrarySongs(await store.list()).map((s) => s.localId)).toEqual(["draft"]);
  expect((await store.get("draft"))?.pendingUpload).toBe(false);
  await completePreparedUpload(store, "draft");
  expect(await store.list()).toHaveLength(1);
});
it("preserves existing library songs without the draft marker", () => {
  const { pendingUpload: _, ...existing } = draft;
  expect(visibleLibrarySongs([existing, draft])).toEqual([existing]);
});
