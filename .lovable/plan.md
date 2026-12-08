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
   - Choose fallback by the path the batch will actually use: fast-stream rate 290,000 B/s when the connected SP-1 reports stream support (Q bit 13 + stream v1), else 122,000 B/s.
   - Persist the last device-measured rate (`XSTATS.totalBytesPerSecond`) in browser storage so the estimate survives refresh; it takes priority over fallbacks.
   - Label the figure as "approx." and, when no measurement exists yet, "based on typical SP-1 speed".
   - Same rate source for the live `VerifiedRate` seed so the in-progress ETA does not open at 122 KB/s.
2. Uploader copy in Upload Stems (existing mono style, no dropdown)
   - Line: "You can prepare several songs and upload them to the SP-1 together. Prepared songs wait here until you upload them."
   - Near the stem drop/prepare step: "Stems for one song are processed one after another; the song is ready when all its stems finish."
3. Tests: unit test that rate selection returns measured > stream fallback > U fallback, and that 312.77 MB at the stream fallback yields ~18 min, not 42:44.

## Not changed
Firmware, storage format, USB protocol, stream/U transfer code, integrity checks, batch engine.

## Verification
Unit tests + full suite; preview check that the summary for a prepared set shows the corrected estimate and the new copy.
