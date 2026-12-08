import { expect, it } from "vitest";
import {
  batchUploadBlockedReason,
  completePreparedUpload,
  pendingUploadSongs,
  summarizePendingUpload,
  visibleLibrarySongs,
} from "../uploadHandoff";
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

it("lists every prepared draft and leaves uncommitted drafts pending after another song completes", async () => {
  const store = memoryLibrary();
  const second = { ...draft, localId: "draft-2", contentIdHex: "02", title: "Second song", addedAt: 1 };
  await store.put(draft);
  await store.put(second);
  expect(pendingUploadSongs(await store.list()).map((song) => song.localId)).toEqual(["draft", "draft-2"]);
  await completePreparedUpload(store, "draft");
  expect(pendingUploadSongs(await store.list()).map((song) => song.localId)).toEqual(["draft-2"]);
  expect(visibleLibrarySongs(await store.list()).map((song) => song.localId)).toEqual(["draft"]);
  expect((await store.get("draft-2"))?.pendingUpload).toBe(true);
});

it("combines selected upload bytes and estimates seconds from the measured byte rate", () => {
  expect(summarizePendingUpload([{ blockCount: 16 }, { blockCount: 32 }], 12_288)).toEqual({
    songCount: 2,
    totalBytes: 24_576,
    estimatedSeconds: 2,
  });
  expect(summarizePendingUpload([{ blockCount: 16 }], 0).estimatedSeconds).toBeNull();
});

it("rejects a batch that exceeds the remaining song slots before upload", () => {
  const songs = [{ title: "One", blockCount: 16 }, { title: "Two", blockCount: 16 }];
  expect(batchUploadBlockedReason(songs, { songCount: 63, maxSongs: 64, freeBlocks: 100, largestFreeBlocks: 100 }))
    .toBe("This batch needs 2 song slots, but only 1 are available. Delete songs from the SP-1 or select fewer songs.");
});

it("rejects a batch whose combined blocks exceed free storage before upload", () => {
  const songs = [{ title: "One", blockCount: 16 }, { title: "Two", blockCount: 16 }];
  expect(batchUploadBlockedReason(songs, { songCount: 0, maxSongs: 64, freeBlocks: 31, largestFreeBlocks: 100 }))
    .toBe("This batch needs 16.38 KB, but only 15.87 KB is free. Select fewer songs or delete songs from the SP-1.");
});

it("rejects a song that exceeds the largest contiguous free extent before upload", () => {
  expect(batchUploadBlockedReason([{ title: "Large song", blockCount: 32 }], { songCount: 0, maxSongs: 64, freeBlocks: 100, largestFreeBlocks: 31 }))
    .toBe("“Large song” is larger than the biggest contiguous free space (15.87 KB). Delete a song to make room.");
});

it("allows a batch that fits song slots, combined storage and contiguous extents", () => {
  const songs = [{ title: "One", blockCount: 16 }, { title: "Two", blockCount: 16 }];
  expect(batchUploadBlockedReason(songs, { songCount: 62, maxSongs: 64, freeBlocks: 32, largestFreeBlocks: 32 })).toBeNull();
});
