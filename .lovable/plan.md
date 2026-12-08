# Uploader: batch-upload clarity and correct transfer estimate

## Confirmed cause of the wrong estimate
`312.77 MB / 122,000 B/s = 2,563.7 s = 42:44` — exactly the figure shown. The pending estimate uses:
```ts
// src/device/SongLibraryPanel.tsx:139
const pendingRate = lastMeasuredRate() || client.lastUpload?.stats?.bytesPerSecond || 122000;
```
- `lastMeasuredRate()` is an in-memory variable (src/sp1/library/stream.ts:172), lost on every refresh, so before the first upload of a session the fallback applies.
- 122,000 B/s is the old single-song `U` path rate. The fast stream path measured on a physical SP-1 at 289,935 B/s (docs/st79-physical-upload-audit.md:19); release notes state ~300 KB/s.
- Correct figure for 312.77 MB at the measured fast rate: ~1,079 s ≈ 18:00.

## Changes
1. Estimate rate (presentation only, no transfer code touched)
   - Default when no device is connected and nothing is measured: 290,000 B/s.
   - Keep two separate measured rates, persisted in browser storage: fast-stream (`XSTATS.totalBytesPerSecond` from stream uploads) and legacy `U` (`stats.bytesPerSecond`). Never mix them.
   - Rate choice: connected SP-1 with stream support (Q bit 13 + stream v1) -> measured fast-stream rate, else 290,000; connected SP-1 without stream support -> measured legacy rate, else 122,000; no device -> measured fast-stream rate, else 290,000.
   - Same selection seeds the live `VerifiedRate` so the in-progress ETA starts from the right path.
2. Uploader copy in Upload Stems (existing mono style, always visible, no dropdown), verbatim:
   "Prepare one song at a time by processing its individual stems. You can prepare multiple songs before connecting your SP-1 and upload them together in a single batch."
3. Tests: one unit test per rate-choice branch above, a test that stream and legacy measurements never overwrite each other, and that 312.77 MB at the stream fallback yields ~18 min, not 42:44.

## Not changed
Firmware, storage format, USB protocol, stream/U transfer code, integrity checks, batch engine.

## Verification
Unit tests + full regression suite before publishing; preview check that the summary for a prepared set shows the corrected estimate and the new copy.
