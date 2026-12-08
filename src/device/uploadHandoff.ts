import { formatSize } from "@/device/formatSize";
import type { LibInfo } from "@/sp1/library/frame";
import type { LibraryStore, LocalSong } from "@/sp1/library/localLibrary";

/** Existing entries remain visible; new drafts require a confirmed device commit. */
export function visibleLibrarySongs(songs: LocalSong[]): LocalSong[] {
  return songs.filter((song) => !song.pendingUpload);
}

/** Every prepared draft remains available until a confirmed device commit. */
export function pendingUploadSongs(songs: LocalSong[]): LocalSong[] {
  return songs.filter((song) => song.pendingUpload);
}

export interface PendingUploadSummary {
  songCount: number;
  totalBytes: number;
  estimatedSeconds: number | null;
}

/** The same block-based byte total used by the existing batch progress engine. */
export function summarizePendingUpload(
  songs: readonly Pick<LocalSong, "blockCount">[],
  bytesPerSecond: number,
): PendingUploadSummary {
  const totalBytes = songs.reduce((sum, song) => sum + song.blockCount * 512, 0);
  return {
    songCount: songs.length,
    totalBytes,
    estimatedSeconds: totalBytes > 0 && bytesPerSecond > 0 ? totalBytes / bytesPerSecond : null,
  };
}

export type BatchCapacityInfo = Pick<
  LibInfo,
  "songCount" | "maxSongs" | "freeBlocks" | "largestFreeBlocks"
>;

/**
 * UI preflight only. The unchanged runBatch/uploadSong path remains the
 * authority for allocation, NO_SPACE handling and verified device commits.
 */
export function batchUploadBlockedReason(
  songs: readonly Pick<LocalSong, "title" | "blockCount">[],
  info: BatchCapacityInfo,
): string | null {
  if (songs.length === 0) return null;
  const availableSlots = Math.max(0, info.maxSongs - info.songCount);
  if (songs.length > availableSlots) {
    return `This batch needs ${songs.length} song slots, but only ${availableSlots} are available. Delete songs from the SP-1 or select fewer songs.`;
  }
  const requiredBlocks = songs.reduce((sum, song) => sum + song.blockCount, 0);
  if (requiredBlocks > info.freeBlocks) {
    return `This batch needs ${formatSize(requiredBlocks * 512)}, but only ${formatSize(info.freeBlocks * 512)} is free. Select fewer songs or delete songs from the SP-1.`;
  }
  const tooLarge = songs.find((song) => song.blockCount > info.largestFreeBlocks);
  if (tooLarge) {
    return `“${tooLarge.title || "Untitled"}” is larger than the biggest contiguous free space (${formatSize(info.largestFreeBlocks * 512)}). Delete a song to make room.`;
  }
  return null;
}

export async function completePreparedUpload(store: LibraryStore, id: string): Promise<void> {
  const song = await store.get(id);
  if (song?.pendingUpload) await store.put({ ...song, pendingUpload: false });
}
