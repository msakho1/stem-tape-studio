import type { LibraryStore, LocalSong } from "@/sp1/library/localLibrary";

/** Existing entries remain visible; new drafts require a confirmed device commit. */
export function visibleLibrarySongs(songs: LocalSong[]): LocalSong[] {
  return songs.filter((song) => !song.pendingUpload);
}

export async function completePreparedUpload(store: LibraryStore, id: string): Promise<void> {
  const song = await store.get(id);
  if (song?.pendingUpload) await store.put({ ...song, pendingUpload: false });
}