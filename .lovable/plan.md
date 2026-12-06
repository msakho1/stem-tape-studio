# STEM TAPE Instructional System Inventory (read-only report)

Deliverable: one self-contained Markdown report at `/mnt/documents/stem-tape-instructional-inventory.md`, plus screenshots under `/mnt/documents/instructional-inventory/`. No app code, copy, animation or design changes.

## Sources to inventory (confirmed present)
- `src/device/guideContent.ts` — guide copy/data
- `src/device/ControlsGuide.tsx` — guide presentation
- `src/device/Sp1GuideIllustration.tsx` — instructional illustrations/animations
- `src/device/__tests__/guideCoverage.test.ts` — documented-vs-implemented coverage
- `src/machine/stemTapeV1Map.ts`, `src/machine/surface.ts`, `src/input/*` — implemented gesture mappings (web truth)
- `src/leds/sp1LedEngine.ts` — LED feedback per state
- `src/routes/index.tsx`, `device.tsx`, `firmware.tsx`, `about.tsx` — where instructions appear; web vs hardware pages
- `src/device/sp1Surface.ts`, `docs/FIRMWARE_CONTRACT_V1.*` — existing hardware-side mappings

## Report sections
1. Existing instructions — every section title and verbatim copy, quoted from source with file:line, per page.
2. Gesture inventory table — Feature | Gesture | Starting state/mode | Result | Release | LED | Animation | Documented/Implemented/Both. Built by cross-referencing guide data against input handlers and reducer commands (incl. FUNCTION+rocker scratch/scrub, Heads, cues, MIDI, FX latches, loop latching).
3. Discrepancies — each with verbatim guide text vs verbatim implementing code.
4. Visual/animation inventory — per illustration: what is shown, highlighted controls, press/hold/release representation, fader/rocker motion, LEDs, timing constants (quoted), interactive vs auto, source file, reusability.
5. Architecture — data structures, styling, config-driven vs hardcoded (with evidence), and a proposal for parallel Web/Hardware instruction sets sharing components (e.g. a `GestureDefinition` schema with a `platform` field; hardware set sourced from firmware).
6. Screenshots — Playwright captures of each guide section at desktop 1280 and mobile 420 widths.

## Method
Read-only greps/reads with verbatim excerpts; Playwright for screenshots only. Firmware treated as authoritative for hardware; no web→hardware equivalence assumed.
