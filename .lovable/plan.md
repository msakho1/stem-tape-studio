# Batch upload prepared songs

## User-facing changes
- Show every locally prepared song still awaiting its first confirmed SP-1 upload in Upload Stems, including songs prepared earlier or restored after a refresh.
- Give each pending song a checkbox and Remove action. Add Select All / Clear selection and an `Upload N Songs` action; one selected song remains the same one-click upload workflow.
- Newly prepared songs are selected automatically so the existing single-song flow stays direct. Preparing another song does not hide or discard earlier pending songs.
- Show the selected songs’ combined prepared upload size and an estimated transfer time using the same measured/fallback rate already used by upload progress.
- Keep confirmed songs out of the pending queue and out of Your Library until the existing confirmed-commit/device-sync promotion runs.
- Verify completed songs automatically leave pending, interrupted songs remain available, and the selected batch’s song-count, total free-space and per-song contiguous-space requirements pass before starting.

## Implementation
- Add small pure helpers for listing pending songs, reconciling selections, combined byte totals and transfer-time estimates.
- Update only `SongLibraryPanel.tsx` and its upload-handoff helpers/tests; render the pending queue into the existing Upload Stems portal.
- Call the existing guarded `startBatch()` with selected local IDs. Leave `runBatch()`, queue persistence, progress events, cancellation, reconnect reconciliation and interrupted-batch resume unchanged.
- Removing a pending song uses the existing local library store only and is disabled during device activity. No firmware, audio encoding, USB protocol, transfer optimization or storage safeguard files change.

## Verification
- Unit-test multi-draft visibility/selection, combined totals/estimates, individual removal and persistence across store reads.
- Run the uploader/library regression suites and the full test suite; typecheck/build.
- Exercise single-song and multi-song uploads through the simulated SP-1 in the browser, including selection, removal, refresh persistence and interrupted-upload recovery where the simulation supports it.
- Commit the verified changes; do not publish until regression checks pass.
