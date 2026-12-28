<!-- LOVABLE:BEGIN -->
> [!IMPORTANT]
> This project is connected to [Lovable](https://lovable.dev). Avoid rewriting
> published git history — force pushing, or rebasing/amending/squashing commits
> that are already pushed — as it rewrites history on Lovable's side and the
> user will likely lose their project history.
>
> Commits you push to the connected branch sync back to Lovable and show up in
> the editor, so keep the branch in a working state.
<!-- LOVABLE:END -->

- Hardware (SP-1 firmware) guide lessons live in src/guide/lessons.hardware.ts, separate from Web lessons; source of truth is the hardware control reference, each lesson cites its section. Why: hardware gestures differ from Web.
- Firmware downloads come only from src/firmware/release.ts via currentRelease(); a build is offered only when approved with url, size, SHA-256 and date. Why: never publish an unapproved binary.
- Firmware download archives retain separate package size/hash metadata and bundle the unchanged approved BIN with the shared third-party notice. Why: verify the downloadable package without losing the binary's identity.
- Guide lesson lists render through src/components/LessonDrawer.tsx with open state from src/guide/lessonCollapse.ts; no surface keeps its own disclosure markup. Why: one collapse affordance everywhere, and an anchor can open a single lesson.
- st78 song library (`L` verb) lives in src/sp1/library/ (pure frame codecs, client, flows, mock device); the UI is src/device/SongLibraryPanel.tsx. `L` is sent only when Q flag bit 12 is set, and the v1.3 single-song path and evaluate() stay untouched. Why: older firmware misreads `L`, and the device owns IDs, addresses and order.
- Fast library upload uses src/sp1/library/stream.ts only when Q bit 13 and L INFO stream version 1 agree; cumulative ACKs govern a pooled 4-window cache, and one command lock spans STREAM through DONE/CLOSED and status recovery. Why: command bytes corrupt stream grammar, and U must remain a safe backward-compatible fallback.
- Prepared library transfers reuse SongLibraryPanel's guarded batch runner; its action/progress render into the Upload Stems target. Draft metadata is promoted by confirmed commit or device sync, not preparation. Why: one transfer owner and no premature library entries.
- Commerce display terms live in src/commerce/catalog.ts; checkout readiness is separate from catalog availability. Why: show confirmed pricing without permitting payment before shipping and Stripe configuration are verified.
- SP-1 payments use Checkout Sessions with on-site Stripe Elements, fixed server-selected prices, and server-only shipping updates; Shippo quotes are re-read and validated before payment. Why: the browser cannot change prices or substitute an unquoted destination.
- Shippo app requests use the linked connector gateway only; Stripe retains orders and payments, with no app-owned order cache or automatic label purchase. Why: respect connection credentials and keep guest one-off fulfillment manual.
- Project support uses separate Stripe products/prices and verified completion paths; custom amounts create stored Prices with deterministic idempotency keys. Why: distinguish contributions from hardware sales and retain an auditable Stripe catalog without inline prices.
- Every public page renders its header through src/components/SiteHeader.tsx with the fixed tab order firmware, uploader, buy an sp-1, about; no route keeps its own nav markup. Why: one header, one tab order, no drift between pages.
- Owner order tools (/orders) are gated by the ADMIN_PASSWORD session plus per-order HMAC link tokens (ORDER_LINK_SECRET); tracking is stored in Stripe PaymentIntent metadata (carrier, tracking_number, shipped_at) because Stripe forbids editing shipping on Checkout-created PaymentIntents. Why: Stripe stays the single order record and email links cannot be forged.
- SP-1 inventory is derived from Stripe: SP1_INVENTORY.units minus paid current-price checkouts since SP1_INVENTORY.since; startCheckout refuses at zero. Why: Stripe stays the single order record, no app-owned stock table.

- Upload time estimates come from src/device/transferRate.ts: separate persisted stream and legacy U measured rates, 290 KB/s stream / 122 KB/s legacy defaults. Why: mixing paths or using the U rate for stream uploads overstated times ~2.4x.
- Preparation lifecycle diagnostics live in src/device/prepLifecycle.ts, recorded only from call sites in src/routes/device.tsx (wrappers, onStage, storage proxy) and exported via the diagnostic report. Why: observe ingestion without altering the pipeline; nothing leaves the browser.
- Uploader issue reports go through src/device/UploaderIssueReport.tsx → submitUploaderReport (kind "uploader", diagnostic jsonb); reports pass src/contact/sanitizeReport.ts first. Why: one contact store, and no audio, file names or identifiers leave the browser.
- Contact replies: notification emails link to /messages/$id with an HMAC token (signMessage, ORDER_LINK_SECRET) behind the same ADMIN_PASSWORD owner session as /orders; replies stored in contact_replies and sent via the contact-reply template from noreply. Why: owner replies without exposing a personal inbox, links unforgeable.
- Sitemap is router-derived (src/lib/sitemap.ts + src/routes/sitemap[.]xml.ts, BASE_URL https://stemtape.com); every route declares staticData.sitemap. Why: new public pages join the sitemap by decision, private/checkout/order pages stay out.
- Permanent product features live in src/firmware/features.ts (rendered by src/guide/FirmwareFeatures.tsx below the download); release notes stay per-release in release.ts. Why: future releases must not rewrite the features list.
- Stem separation lives in src/separation/ (Open-Unmix HQ only via @audio/neural-separate in a Web Worker); models only from separation/models.ts, and results reach the SP-1 uploader only through adoptSeparated in device.tsx. Why: on-device only, one handoff seam.

- Separation workers start through workerFactory.ts with a local module-Blob bootstrap and release its URL on termination. Why: inherit uploader COEP without requiring isolation headers on unrelated static assets or Stripe pages.
- Multithreaded WASM uses threadedRuntime.ts to preserve the installed Emscripten glue in one Blob with its matching WASM URL. Why: pthreads need the unbundled factory and inherited COEP; each provider still competes on measured throughput.
- Runtime WASM binaries use versioned asset pointers under public/wasm and are loaded by worker-only URLs, never binary source imports. Why: keep oversized binaries out of Git and the server bundle while matching the installed runtime.

- Public WASM pointer URLs are worker constants checked against the pointer in tests; do not import public JSON into the worker. Why: preview serves public JSON as data, not an ES module.

- Browser separation announcements share StemSeparationAnnouncement, mounted only in Firmware and Uploader; firmware enters the existing drawer through a document-reloading hash link, and Uploader uses an open request. Why: keep copy consistent and preserve route-specific isolation without changing processing.

- The instrument is LabPage at /instrument; / uses ProductShowcase with one display-only Sp1Renderer canvas. InstrumentSurface uses lazy client-only three.js with neutral loading/text failure, no SVG. Read 3d-game before rendering changes. Why: shared hardware visuals and rendering checks.
- src/instrument3d is a view only: it maps pointers to Control ids for useDeviceSurface's existing handlers through the SurfaceView adapter (src/device/surfaceView.ts) and never holds gesture, audio or LED logic. Why: one gesture engine for SVG, 3D, keyboard and MIDI.
- The SP-1 GLB is the only third-party asset from SP-1 Tape Looper (MIT, notice in public/licenses/sp1-model-MIT.txt), rebuilt by scripts/build-sp1-model.mjs without Teenage Engineering marks; never import Tape Looper code, mappings or firmware logic. Why: licence scope and ST84 as the functional reference.
- Lesson cards (Web and hardware) draw through src/instrument3d/TutorialIllustrations.tsx → Sp1TutorialModel: the same Sp1Renderer in "tutorial" mode, fed frames by the pure src/instrument3d/tutorialFrames.ts from the existing lesson data (guideFrames.ts, hardwareTimeline.ts). Display only, live only while on screen within a slot cap, with 3D still/blank loading; text failures, no SVG. Why: one model everywhere, no path from a tutorial to the instrument or audio, and browsers cap live 3D canvases.
- Homepage intro: DjSetup.ts + djIntroTimeline.ts; TS/shader djWarp must match. Why: same warp.
- Payment status reads (SP-1 and support) require an HMAC key over the checkout's request_id (signCheckout/signSupport, ORDER_LINK_SECRET) carried in the return URL; a session ID alone is refused. Why: session IDs are not credentials.
