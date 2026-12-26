# 3D SP-1 as the playable STEM TAPE web instrument

## 1. Investigation findings

Tags: [V] verified this turn by reading the file or response, [A] assessment, [U] not verified.

### Source and delivery
- [V] `https://tapelooper.club/` is a Vercel-hosted static site (canonical `sp1-tape-looper.vercel.app`). The guide loads `field-guide/device.js`, which declares:
  ```js
  import * as T from 'three';
  import {GLTFLoader} from 'three/addons/loaders/GLTFLoader.js';
  import {OrbitControls} from 'three/addons/controls/OrbitControls.js';
  const modelURL=new URL('../assets/sp1.glb?v=24-slim-round-openings',import.meta.url);
  ```
- [V] Rendering framework: vendored three.js, `REVISION = '180'`, plain `WebGLRenderer` (`antialias`, ACES filmic tone mapping, exposure 1.12, pixel ratio capped at 2), no React, no post-processing library.
- [V] The same file is in the public repository `chattock/sp1-tape-looper` at `web/assets/sp1.glb` and `web/field-guide/assets/sp1.glb`, both 2,341,244 bytes, identical in size to the served file.

### Geometry and textures (parsed from the GLB JSON chunk)
```text
asset: {'generator': 'Khronos glTF Blender I/O v4.1.60', 'version': '2.0'}
extensionsUsed: None   required: None
nodes 154  meshes 148  materials 20  textures 0  images 0  animations 0
triangles 53112  vertices 68895
root extras: {"units":"metres","revision":"reference-model-23","dimensions_status":"provisional; photo derived"}
```
- [V] No textures at all: 20 flat PBR materials (`Warm grey polymer`, `Machined aluminium`, `Satin aluminium`, `Printed play red`, eight `LED.*`, ...). Uncompressed (no Draco/meshopt).
- [V] Every control is a separately named node carrying motion metadata:
  ```text
  Button.Function / Button.Play         axis x, travel -0.0005 m
  Button.Track1..4                      axis z, travel -0.00035 m
  Button.VolumeMinus / VolumePlus       axis y, travel -0.0003 m
  Fader1..4 (Cap, Carrier, Stem)        axis y, min -0.005225, max 0.005025 m
  Rocker                                axis z, +/-0.045 rad, "photo-estimated click endpoints ... not mechanically measured"
  LED.Track1..4, LED.Side1..4           led_id track.1..4 / side.1..4, one material each
  ```
- [V] The model also contains `Print.RearTELogo0`, `Print.RearTELogo1`, `Print.RearCredits`, `Print.RearModel` and CE/WEEE marks.
- [A] It is an original Blender reconstruction from photographs, not Teenage Engineering CAD. Dimensions are approximate by its own metadata.

### Licensing
- [V] Repository licence (GitHub API): `MIT`; `LICENSE` reads `Copyright (c) 2026 chattock`. The tree holds no separate licence, notice or exclusion for the model; `LICENSES/` lists only firmware and three.js components.
- [V] The site's own notices page excludes only the Bluetooth vendor components from "the project MIT license"; it does not mention the model.
- [A] Reuse verdict: the GLB can be copied, modified and shipped commercially under MIT, provided the MIT copyright and permission notice ships with it.
- [A] Two limits MIT does not cover: (1) the Teenage Engineering logo and rear print meshes are trademarks, not licensable by the repository authors, so they are removed from our copy; (2) the SP-1 industrial design itself belongs to Teenage Engineering. STEM TAPE already depicts and sells the SP-1, so the 3D model adds detail, not a new category of exposure.
- [U] Who authored the mesh (commit history of the GLB) and whether the authors consider it covered. This is an engineering reading, not legal advice; a one-line written confirmation from the maintainers is recommended before the public release and does not block preview work.

### Fit with the existing instrument
- [V] The instrument is `src/routes/index.tsx` → `<DeviceSurface>` (SVG, "props in, pixels out, no gesture logic") driven by `useDeviceSurface()`, which exposes `handlers.onControlPointerDown/Move/Up/Cancel(control, e)`, `leds`, `sp1Leds`, `faderValuesRef`, and writes fader caps and rocker tilt imperatively through `capRefs` / `rockerRef`.
- [V] The 14 `Control` ids in `src/device/geometry.ts` (play, function, volume-minus/plus, rocker-fwd/rwd, track-button-1..4, fader-1..4) correspond one-to-one with the model's named nodes.
- [V] `PHYSICAL_LED_MAP` in `src/leds/sp1LedEngine.ts` has exactly eight slots (track-led-1..4, side-led-1..4, "side LED nearest PLAY" first) with brightness 0..127; the model has exactly eight LED materials.
- [V] The project has no three.js dependency today.

## 2. What will be built

The 3D model becomes the instrument's surface on the web instrument page. Gesture recognition, the chord arbiter, the reducer, the audio engine and the LED engine are not touched: the 3D surface is a second "dumb" view feeding the same `Control` handlers. Nothing from Tape Looper's simulator, firmware core, gestures, LED patterns or key mappings is imported; only the GLB.

```text
pointer / touch / key
        |
  Sp1Surface3D  (raycast -> Control id)        DeviceSurface (SVG, fallback)
        \________________________   ______________________/
                                 \ /
                    useDeviceSurface handlers  (unchanged)
                                  |
          surface reducer -> command stream -> AudioEngine (unchanged)
                                  |
            resolveSp1LedFrame -> 8 brightness values -> LED emissive
```

### Steps
1. **Asset pipeline.** Copy the GLB to `/tmp`, remove the TE logo, rear credits and rear model print nodes, merge static housing/port/print meshes by material, keep every control and LED node separate, compress with meshopt. Store as a versioned asset pointer; add the MIT notice to the site's third-party notices. A test asserts the required node names and the absence of the removed prints.
2. **Model map** (`src/instrument3d/modelMap.ts`, pure): node name → `Control`, node name → LED slot, press axis/travel, fader travel, rocker angle. Values are read from the GLB extras; the control assignment is STEM TAPE's own.
3. **Renderer** (`src/instrument3d/Sp1Renderer.ts`, plain three.js, client-only, lazy-loaded): one scene, procedural environment light (no HDR download), baked contact shadow, pixel ratio capped (2 desktop, 1.5 phone), render on demand, continuous only while a control is animating or an LED is in an animated mode.
4. **Input.** Invisible hit proxies per control, at least 44 CSS px at a 335 px render width, extended outward for the edge-mounted PLAY, FUNCTION, VOL and rocker. Each pointer raycasts only the 14 proxies, captures its pointer, and calls the existing handler synchronously, so multi-finger chords (FUNCTION + track, FUNCTION + rocker scratch, four faders at once) reach the arbiter exactly as today. Keyboard and MIDI paths are unchanged.
5. **View adapter.** Replace the SVG-specific `svgRef` / `capRefs` / `rockerRef` coupling in `useDeviceSurface` with a small view interface (screen point → fader value, set fader position, set rocker tilt) implemented by both surfaces. Behaviour-preserving refactor; existing surface tests must pass unchanged.
6. **Motion.** Buttons travel along their axis with a short spring; fader caps follow the same per-frame batch that feeds the control bus; rocker tilts +/-0.045 rad and follows the scratch drag.
7. **LEDs.** Each frame of `sp1Leds` sets emissive intensity on the matching LED material plus a small additive halo; "dim" lights mode scales globally. Side LED order is checked against PLAY/FUNCTION node positions in a test.
8. **Camera.** Fixed three-quarter playing view that keeps the top face, both side rails and the top edge reachable; portrait framing on phones. Rotation is a separate "inspect" toggle so a drag on the instrument is never ambiguous between playing and orbiting.
9. **Identity.** STEM TAPE stage (black, red accents, existing type), device in its real finish, no Tape Looper theme or glass styling.
10. **Fallback.** No WebGL, context loss or load failure falls back to the current SVG surface. The SVG guide illustrations stay as they are.
11. **Verification.** Unit tests for the model map, fader mapping and LED mapping; existing surface, arbiter and LED suites; a browser run at 1280x1800 and 390x844 that presses each control on the canvas and asserts the resulting commands, a two-pointer chord, a fader drag and an LED change. Preview only; no publish until approved.

## 3. Technical details
- Dependencies: `three`, `@types/three`, and `@gltf-transform/*` as a dev tool for step 1.
- New folder `src/instrument3d/` with an `AGENTS.md` rule: the 3D surface is a view only, the model is the single MIT-licensed third-party asset, no Tape Looper code.
- Route stays server-rendered; the canvas mounts after hydration with the SVG as the server-rendered and loading state.
- Expected budget: GLB under about 600 KB after compression, about 25 draw calls, idle GPU cost zero.

## 4. Not in scope
- The ST84 parity gaps from the previous audit (transitions, tempo matching, track tap, rocker pitch, FX intensity). The 3D surface exposes whatever the gesture layer does today; closing those gaps is separate work.
- Frame rate, touch feel and real-GPU appearance on your MacBook and phone cannot be measured in the sandbox (software renderer); those need your hands-on check in preview.

## 5. Decisions taken, change if you disagree
- TE logo and rear prints removed from our copy.
- Rotation behind an explicit inspect toggle rather than free drag.
- SVG surface kept as fallback rather than deleted.
