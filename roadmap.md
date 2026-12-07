# Roadmap

## Existing-account Stripe checkout
- [x] Connect the owner’s existing STEM TAPE Stripe account securely; no active one-time prices found
- [x] Create the SP-1 product and fixed price — $175 USD, tax inclusive (live Stripe catalog)
- [x] Build custom on-site checkout and connect the shop purchase action
- [x] Connect Shippo and calculate destination-specific shipping — verified real rates; 4 × 4 × 3 inches and 0.18 lb
- [x] Enable on-site Stripe payment entry — live account and publishable key verified; no real charge submitted
- [x] Verify desktop/mobile delivery → real rates → on-site payment entry, with no horizontal overflow
- [ ] Complete a test payment — requires test credentials/product; connected credentials are live, so no real payment submitted
- [x] Wire project contributions — $6 / $10 / $25 and custom amount; real $6 and $12.34 on-site payment forms verified without submitting payment
- [ ] Configure Stripe Tax registrations — blocked: owner is not registered yet; no registrations added

## Direct prepared-song upload
- [x] Keep newly prepared audio out of the visible library until confirmed device completion
- [x] Put the existing guarded add action and progress inside Upload Stems
- [x] Verify preparation → direct upload → library appearance, cancellation/retry/reconnect, and regression tests (749 passing; mobile browser flow passed)

## ST79 diagnostics visibility and persistence
- [x] Verify the published commit contains ST79 (`2b75365` includes `87b7430`) and inspect public bundles
- [x] Expose Copy upload report outside collapsed diagnostics and retain it after disconnect
- [x] Persist the last library upload report across refreshes and include it in diagnostic JSON
- [x] Record STREAM negotiation, transfer path, fallback reasons, retransmissions and end-to-end rate without protocol changes
- [x] Suppress the legacy empty-song message in multi-song mode
- [x] Run unit/browser verification, publish, and verify the public interface

## ST79 physical transfer audit (read-only)
- [ ] Establish STREAM vs U for the original 89.3 MB run — blocked: its session measurements were not supplied or persisted
- [ ] Retrieve the original physical timing, retransmissions and fallbacks — blocked: cannot reconstruct them retroactively
- [ ] Confirm the original negotiated window and fallback events — blocked: old report omitted them; new reports now capture both
- [ ] Isolate the remaining bottleneck — needs a new physical report; 289.938 kB/s estimate is 0.673% above 288 kB/s
- [x] Explain the false empty-device connection log: library mode skips legacy `readIndex()` but logs its null state
- [x] Preserve transfer architecture and record evidence in `docs/st79-physical-upload-audit.md`

## In progress — master scratch correction (S3 rework)
- [ ] Fix doubled/echo audio: single in-flight migration + retire every stale node voice at worklet takeover
- [ ] Replace absolute rocker displacement with pointer hand-velocity → signed master velocity
- [ ] Hand-stop: held-still pointer decays commanded velocity to 0 within a short tunable timeout
- [ ] One rocker drag owner; capture survives crossing centre and leaving visual bounds
- [ ] Visual rocker motion decoupled from audio velocity
- [ ] Tests: stale node retirement, held-still → 0, reversal through zero, continuous (non-retriggered) reversal
- [ ] Full vitest + tsgo + build, then stop for browser acceptance

## Explicitly out of scope this pass
- Isolated stem (FUNCTION + fader) scratch — still legacy granular `laneFaderScrub`; NOT complete
- Loop / FX / LED / unrelated UI changes

## st79 fast upload stream
- [x] Protocol codecs, capability gate, event-driven reads and exclusive stream lock
- [x] Bounded frame cache, cumulative ACK sender, cancellation and U fallback recovery
- [x] Fault-capable mock and protocol/recovery regressions
- [x] Measured-rate diagnostics, copy report, volatile USB A/B toggle and firmware copy
- [x] Full tests, live browser checks and commit (physical throughput remains unmeasured)
