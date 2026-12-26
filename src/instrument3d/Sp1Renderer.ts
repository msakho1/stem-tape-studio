/**
 * The 3D SP-1: a view only. It draws the model, moves its parts and lights its
 * LEDs from values it is given, and answers "which control is under this
 * point". It holds no gesture, audio or firmware logic.
 *
 * Model: STEM TAPE's copy of the MIT-licensed SP-1 Tape Looper model
 * (see public/licenses/sp1-model-MIT.txt). No other Tape Looper code is used.
 */
import * as THREE from "three";
import { GLTFLoader } from "three/examples/jsm/loaders/GLTFLoader.js";
import { MeshoptDecoder } from "three/examples/jsm/libs/meshopt_decoder.module.js";
import { RoomEnvironment } from "three/examples/jsm/environments/RoomEnvironment.js";
import { OrbitControls } from "three/examples/jsm/controls/OrbitControls.js";
import { mergeGeometries } from "three/examples/jsm/utils/BufferGeometryUtils.js";
import type { Control } from "@/device/geometry";
import { ShowcaseWaveforms } from "./ShowcaseWaveforms";
import { DjSetup } from "./DjSetup";
import { DJ_CENTRE, DJ_HALF_D, DJ_HALF_W, introState } from "./djIntroTimeline";
import {
  CONTROL_NODE,
  FADER_X_MM,
  FRAME_MAX,
  FRAME_MIN,
  HIT_BOXES,
  LED_NODE,
  LED_NORMAL,
  PRESS,
  PRESS_GAIN,
  ROCKER_DRAG_GAIN,
  ROCKER_MAX_RAD,
  TOUCH_PLANE_Y_MM,
  faderValueToZmm,
  ledLevel,
  planeToUserSpace,
  springStep,
  type TutorialFrame,
  type Vec3,
} from "./modelMap";

export interface LedSample {
  values: readonly number[];
  animated: boolean;
}

export interface Sp1RendererOptions {
  /**
   * "instrument": the playable surface, fixed playing view, rotation on request.
   * "tutorial": a demonstration driven by frames, always rotatable, no zoom.
   */
  mode?: "instrument" | "tutorial" | "showcase";
  coarsePointer: boolean;
  reducedMotion: boolean;
  onContextLost: () => void;
}

const LED_IDS = Object.keys(LED_NODE);
const HIGHLIGHT_GAIN = 0.62;

/** One download of the model, shared by the instrument and every tutorial. */
const modelBytes = new Map<string, Promise<ArrayBuffer>>();
function fetchModel(url: string): Promise<ArrayBuffer> {
  let p = modelBytes.get(url);
  if (!p) {
    p = fetch(url).then((r) => {
      if (!r.ok) throw new Error(`SP-1 model download failed (${r.status})`);
      return r.arrayBuffer();
    });
    p.catch(() => modelBytes.delete(url));
    modelBytes.set(url, p);
  }
  return p;
}
const BUTTONS = Object.keys(PRESS) as Control[];
/**
 * Looking down at the desk, leaning toward the VOL edge and the PLAY rail so the
 * edge-mounted buttons and the side LEDs face the player.
 */
const VIEW_DIR = new THREE.Vector3(0.06, 1, -0.2).normalize();
const FILL = 0.92;
const FOV = 40;

function floatAttribute(attr: THREE.BufferAttribute | THREE.InterleavedBufferAttribute): THREE.BufferAttribute {
  const out = new Float32Array(attr.count * 3);
  for (let i = 0; i < attr.count; i++) {
    out[i * 3] = attr.getX(i);
    out[i * 3 + 1] = attr.getY(i);
    out[i * 3 + 2] = attr.getZ(i);
  }
  return new THREE.BufferAttribute(out, 3);
}

function glowTexture(): THREE.Texture {
  const c = document.createElement("canvas");
  c.width = c.height = 128;
  const g = c.getContext("2d");
  if (g) {
    const grad = g.createRadialGradient(64, 64, 0, 64, 64, 64);
    grad.addColorStop(0, "rgba(255,250,232,1)");
    grad.addColorStop(0.18, "rgba(255,246,216,0.75)");
    grad.addColorStop(0.5, "rgba(255,240,200,0.18)");
    grad.addColorStop(1, "rgba(255,240,200,0)");
    g.fillStyle = grad;
    g.fillRect(0, 0, 128, 128);
  }
  const t = new THREE.CanvasTexture(c);
  t.colorSpace = THREE.SRGBColorSpace;
  return t;
}

const POOL_MARGIN = 9;

/** Soft ambient-occlusion pool under the body: where it meets the desk. */
function contactTexture(): THREE.Texture {
  const W = 256;
  const H = 320;
  const c = document.createElement("canvas");
  c.width = W;
  c.height = H;
  const g = c.getContext("2d");
  if (g) {
    // The texture spans the footprint plus POOL_MARGIN on every side; darkness
    // builds from nothing at the outer edge to its deepest under the body.
    const steps = 40;
    const reach = (POOL_MARGIN / (50 + POOL_MARGIN * 2)) * W;
    for (let i = 0; i < steps; i++) {
      const k = (i + 1) / steps;
      const inset = 3 + reach * Math.pow(k, 0.6);
      g.fillStyle = `rgba(0,0,0,${0.012 + k * 0.03})`;
      g.beginPath();
      g.roundRect(inset, inset, W - inset * 2, H - inset * 2, 6 + (1 - k) * reach);
      g.fill();
    }
  }
  const t = new THREE.CanvasTexture(c);
  t.colorSpace = THREE.SRGBColorSpace;
  return t;
}

export class Sp1Renderer {
  readonly canvas: HTMLCanvasElement;
  private readonly renderer: THREE.WebGLRenderer;
  private readonly scene = new THREE.Scene();
  private readonly camera = new THREE.PerspectiveCamera(FOV, 1, 10, 900);
  private readonly rig = new THREE.Group();
  private readonly key = new THREE.DirectionalLight(0xffffff, 1.55);
  private readonly raycaster = new THREE.Raycaster();
  private readonly ndc = new THREE.Vector2();
  private readonly hit = new THREE.Vector3();
  private readonly plane = new THREE.Plane(new THREE.Vector3(0, 1, 0), -TOUCH_PLANE_Y_MM);
  private readonly boxes = HIT_BOXES.map((b) => ({
    control: b.control,
    box: new THREE.Box3(new THREE.Vector3(...b.min), new THREE.Vector3(...b.max)),
  }));
  private readonly zones = new THREE.Group();
  private readonly resize: ResizeObserver;
  private readonly disposables: { dispose(): void }[] = [];

  private nodes = new Map<string, THREE.Object3D>();
  private base = new Map<string, THREE.Vector3>();
  private press = new Map<Control, { x: number; v: number; target: number }>();
  private rocker = { x: 0, v: 0, target: 0, drag: null as number | null };
  private leds: { material: THREE.MeshStandardMaterial; glow: THREE.SpriteMaterial; level: number }[] = [];
  private ledSample: (() => LedSample) | null = null;
  private lights: "full" | "dim" = "full";
  private orbit: OrbitControls | null = null;
  private readonly viewDir = VIEW_DIR.clone();
  private readonly target = new THREE.Vector3();
  private showcasePose: { direction: Vec3; target: Vec3; zoom: number } | null = null;
  private showcaseWaves: ShowcaseWaveforms | null = null;
  private dj: DjSetup | null = null;
  private intro = introState(1);
  private introApplied = -1;
  private pool: THREE.Mesh<THREE.PlaneGeometry, THREE.MeshBasicMaterial> | null = null;
  private warmed = false;
  private waveProgress = 0;
  private waveReduced = false;
  private userMoved = false;
  private source: ((now: number) => TutorialFrame) | null = null;
  private running = true;
  private tutorialLeds: readonly number[] | null = null;
  private tint = new Map<string, { materials: THREE.MeshStandardMaterial[]; x: number; target: number }>();
  private ghost: THREE.Mesh | null = null;
  private raf = 0;
  private last = 0;
  private shadowDirty = true;
  private disposed = false;

  constructor(
    private readonly host: HTMLElement,
    private readonly opts: Sp1RendererOptions,
  ) {
    if (opts.mode === "showcase") this.camera.near = 2.5;
    this.renderer = new THREE.WebGLRenderer({ antialias: true, alpha: true, powerPreference: "high-performance" });
    this.canvas = this.renderer.domElement;
    this.canvas.style.cssText = "display:block;width:100%;height:100%;touch-action:none;outline:none";
    this.canvas.setAttribute("aria-hidden", "true");
    this.renderer.setClearColor(0x000000, 0);
    this.renderer.outputColorSpace = THREE.SRGBColorSpace;
    this.renderer.toneMapping = THREE.NeutralToneMapping;
    this.renderer.toneMappingExposure = 0.95;
    this.renderer.shadowMap.enabled = true;
    this.renderer.shadowMap.type = THREE.PCFSoftShadowMap;
    this.renderer.shadowMap.autoUpdate = false;
    host.append(this.canvas);
    this.canvas.addEventListener("webglcontextlost", this.onLost);

    const pmrem = new THREE.PMREMGenerator(this.renderer);
    const room = new RoomEnvironment();
    const env = pmrem.fromScene(room, 0.03);
    this.scene.environment = env.texture;
    this.scene.environmentIntensity = 0.5;
    room.dispose();
    pmrem.dispose();
    this.disposables.push(env);

    // Key light from the top-left, as a desk lamp behind the left shoulder.
    this.key.position.set(-62, 150, -44);
    this.key.castShadow = true;
    const s = this.key.shadow;
    const map = opts.mode === "tutorial" ? 1024 : 2048;
    s.mapSize.set(map, map);
    s.camera.left = -52;
    s.camera.right = 52;
    s.camera.top = 56;
    s.camera.bottom = -56;
    s.camera.near = 60;
    s.camera.far = 280;
    s.bias = -0.0006;
    s.normalBias = 0.06;
    s.radius = 3;
    this.scene.add(this.key, this.key.target);
    const fill = new THREE.DirectionalLight(0xfff4e6, 0.22);
    fill.position.set(90, 70, 100);
    this.scene.add(fill);

    // Desk: a shadow catcher plus a baked contact pool. The page shows through.
    const desk = new THREE.Mesh(new THREE.PlaneGeometry(600, 600), new THREE.ShadowMaterial({ opacity: 0.3 }));
    desk.rotation.x = -Math.PI / 2;
    desk.position.y = FRAME_MIN[1] - 0.02;
    desk.receiveShadow = true;
    const poolTex = contactTexture();
    const pool = new THREE.Mesh(
      new THREE.PlaneGeometry(50 + POOL_MARGIN * 2, 64 + POOL_MARGIN * 2),
      new THREE.MeshBasicMaterial({ map: poolTex, transparent: true, opacity: 0.85, depthWrite: false, toneMapped: false,
        polygonOffset: opts.mode === "showcase", polygonOffsetFactor: -1, polygonOffsetUnits: -1 }),
    );
    pool.rotation.x = -Math.PI / 2;
    pool.position.set(0.4, FRAME_MIN[1] - 0.01, 0.2);
    this.scene.add(desk, pool);
    this.pool = pool;
    this.disposables.push(desk.geometry, desk.material as THREE.Material, pool.geometry, pool.material as THREE.Material, poolTex);

    this.rig.scale.setScalar(1000);
    this.scene.add(this.rig);

    for (const { box } of this.boxes) {
      const helper = new THREE.Box3Helper(box, new THREE.Color(0xe5484d));
      this.zones.add(helper);
    }
    this.zones.visible = false;
    this.scene.add(this.zones);

    this.camera.up.set(0, 0, -1);
    this.resize = new ResizeObserver(() => this.fit());
    this.resize.observe(host);
    this.fit();
  }

  async load(url: string): Promise<void> {
    const loader = new GLTFLoader();
    loader.setMeshoptDecoder(MeshoptDecoder);
    const gltf = await loader.parseAsync(await fetchModel(url), "");
    if (this.disposed) return;
    const root = gltf.scene;
    root.updateMatrixWorld(true);
    const json = gltf.parser.json as { nodes: { name?: string }[] };
    const nameOf = (o: THREE.Object3D): string | undefined => {
      const a = gltf.parser.associations.get(o) as { nodes?: number } | undefined;
      return a?.nodes !== undefined ? json.nodes[a.nodes]?.name : undefined;
    };

    const moving = new Set([...Object.values(CONTROL_NODE), ...Object.values(LED_NODE)]);
    const isMoving = (o: THREE.Object3D): boolean => {
      for (let p: THREE.Object3D | null = o; p; p = p.parent) {
        const n = nameOf(p);
        if (n && moving.has(n)) return true;
      }
      return false;
    };

    const fixed = new Map<THREE.Material, THREE.BufferGeometry[]>();
    const drop: THREE.Mesh[] = [];
    const materials = new Set<THREE.Material>();
    root.traverse((o) => {
      const n = nameOf(o);
      if (n) this.nodes.set(n, o);
      const mesh = o as THREE.Mesh;
      if (!mesh.isMesh) return;
      const mat = mesh.material as THREE.Material;
      materials.add(mat);
      mesh.castShadow = true;
      mesh.receiveShadow = true;
      if (isMoving(mesh)) return;
      const src = mesh.geometry;
      const pos = src.getAttribute("position");
      const nor = src.getAttribute("normal");
      if (!pos || !nor) return;
      const g = new THREE.BufferGeometry();
      g.setAttribute("position", floatAttribute(pos));
      g.setAttribute("normal", floatAttribute(nor));
      if (src.index) g.setIndex(Array.from(src.index.array));
      g.applyMatrix4(mesh.matrixWorld);
      const list = fixed.get(mat) ?? [];
      list.push(g);
      fixed.set(mat, list);
      drop.push(mesh);
    });
    // The body, ports and prints never move: one mesh per material.
    for (const [mat, list] of fixed) {
      const merged = mergeGeometries(list, false);
      for (const g of list) g.dispose();
      if (!merged) continue;
      const mesh = new THREE.Mesh(merged, mat);
      mesh.castShadow = true;
      mesh.receiveShadow = true;
      root.add(mesh);
    }
    for (const m of drop) {
      m.removeFromParent();
      m.geometry.dispose();
    }

    for (const mat of materials) this.finish(mat as THREE.MeshStandardMaterial);

    for (const name of new Set(Object.values(CONTROL_NODE))) {
      const node = this.nodes.get(name);
      if (!node) throw new Error(`SP-1 model is missing ${name}`);
      this.base.set(name, node.position.clone());
    }
    for (const c of BUTTONS) this.press.set(c, { x: 0, v: 0, target: 0 });
    // Each control owns its materials so a tutorial can tint just that part.
    for (const name of new Set(Object.values(CONTROL_NODE))) {
      const materials: THREE.MeshStandardMaterial[] = [];
      this.nodes.get(name)?.traverse((o) => {
        const mesh = o as THREE.Mesh;
        if (!mesh.isMesh) return;
        const own = (mesh.material as THREE.MeshStandardMaterial).clone();
        mesh.material = own;
        materials.push(own);
      });
      this.tint.set(name, { materials, x: 0, target: 0 });
    }

    this.rig.add(root);
    this.rig.updateMatrixWorld(true);

    const glowTex = glowTexture();
    this.disposables.push(glowTex);
    const bounds = new THREE.Box3();
    const centre = new THREE.Vector3();
    for (const id of LED_IDS) {
      const node = this.nodes.get(LED_NODE[id] ?? "") as THREE.Mesh | undefined;
      if (!node?.isMesh) throw new Error(`SP-1 model is missing ${id}`);
      const src = node.material as THREE.MeshStandardMaterial;
      const material = src.clone();
      material.emissive = new THREE.Color(1, 0.955, 0.84);
      material.emissiveIntensity = 0;
      material.roughness = 0.35;
      // LED faces share the shell's plane: win the depth test without moving
      // any geometry or changing the shared finish/lighting.
      material.polygonOffset = true;
      material.polygonOffsetFactor = -1;
      material.polygonOffsetUnits = -1;
      node.material = material;
      node.castShadow = false;
      bounds.setFromObject(node).getCenter(centre);
      const n = LED_NORMAL[id] ?? [0, 1, 0];
      const glow = new THREE.SpriteMaterial({
        map: glowTex,
        blending: THREE.AdditiveBlending,
        depthWrite: false,
        transparent: true,
        opacity: 0,
        toneMapped: false,
      });
      const sprite = new THREE.Sprite(glow);
      const top = n[1] === 1;
      sprite.scale.setScalar(top ? 2.6 : 2.4);
      sprite.position.set(centre.x + n[0] * 0.5, centre.y + n[1] * 0.5, centre.z + n[2] * 0.5);
      this.scene.add(sprite);
      this.leds.push({ material, glow, level: -1 });
      this.disposables.push(material, glow);
    }

    if (this.opts.mode === "tutorial") this.makeOrbit(false);
    this.shadowDirty = true;
    this.invalidate();
  }

  private makeOrbit(zoom: boolean): void {
    const o = new OrbitControls(this.camera, this.canvas);
    o.enablePan = false;
    o.enableZoom = zoom;
    o.enableDamping = true;
    o.dampingFactor = 0.09;
    o.minDistance = 70;
    o.maxDistance = 420;
    o.target.copy(this.target);
    o.addEventListener("change", () => this.invalidate());
    o.addEventListener("start", () => {
      this.userMoved = true;
    });
    // In a scrolling list a vertical swipe must still scroll the page.
    if (!zoom && this.opts.coarsePointer) this.canvas.style.touchAction = "pan-y";
    o.update();
    this.orbit = o;
  }

  /** Real-world finishes: bead-blasted anodised shell, matte moulded rail. */
  private finish(m: THREE.MeshStandardMaterial): void {
    if (!m.isMeshStandardMaterial) return;
    m.envMapIntensity = 1;
    switch (m.name) {
      case "Satin aluminium":
        m.roughness = 0.5;
        m.metalness = 0.86;
        break;
      case "Machined aluminium":
        m.roughness = 0.3;
        m.metalness = 0.92;
        break;
      case "Warm grey polymer":
        m.roughness = 0.58;
        break;
      case "Printed charcoal":
      case "Printed play red":
        m.roughness = 0.7;
        break;
      default:
        break;
    }
    // Liners and wells are seen from inside; everything else is a closed solid.
    m.shadowSide = THREE.FrontSide;
  }

  // ------------------------------------------------------------ inputs ----

  setPressed(pressed: readonly Control[]): void {
    for (const [c, s] of this.press) s.target = pressed.includes(c) ? 1 : 0;
    this.rocker.target = pressed.includes("rocker-fwd") ? -1 : pressed.includes("rocker-rwd") ? 1 : 0;
    this.invalidate();
  }

  setFader(index: number, value: number): void {
    const node = this.nodes.get(`Fader${index + 1}`);
    if (!node) return;
    const z = faderValueToZmm(value) / 1000;
    if (node.position.z === z) return;
    node.position.z = z;
    this.shadowDirty = true;
    this.invalidate();
  }

  /** displacement is -1..1, positive toward VOL (forward). */
  setRocker(displacement: number, dragging: boolean): void {
    this.rocker.drag = dragging ? Math.max(-1, Math.min(1, displacement)) : null;
    this.invalidate();
  }

  setLedSource(sample: () => LedSample): void {
    this.ledSample = sample;
    this.invalidate();
  }

  setLights(lights: "full" | "dim"): void {
    this.lights = lights;
    this.invalidate();
  }

  setShowHitZones(on: boolean): void {
    this.zones.visible = on;
    this.invalidate();
  }

  /** Free rotation for looking at the hardware; playing is off while it is on. */
  setInspect(on: boolean): void {
    if (this.opts.mode === "tutorial") return;
    if (on && !this.orbit) {
      this.makeOrbit(true);
    } else if (!on && this.orbit) {
      this.orbit.dispose();
      this.orbit = null;
      this.userMoved = false;
      this.camera.up.set(0, 0, -1);
      this.fit();
    }
    this.invalidate();
  }

  // --------------------------------------------------------- tutorials ----

  /** Default camera direction (from the body toward the camera). */
  setViewDirection(dir: Vec3): void {
    this.viewDir.set(dir[0], dir[1], dir[2]).normalize();
    this.resetView();
  }

  /** Back to the default angle after the user has rotated the model. */
  resetView(): void {
    this.userMoved = false;
    this.camera.up.set(0, 0, -1);
    this.fit();
  }

  /** Frames for a looping demonstration; called once per drawn frame. */
  setFrameSource(source: ((now: number) => TutorialFrame) | null): void {
    this.source = source;
    this.invalidate();
  }

  /** Scroll-driven display only; no orbit listeners, gestures or audio dispatch. */
  setShowcasePose(direction: Vec3, target: Vec3, zoom: number): void {
    if (this.opts.mode !== "showcase") return;
    this.showcasePose = { direction, target, zoom };
    this.placeShowcase();
    this.invalidate();
  }

  setDemonstrationFrame(frame: TutorialFrame): void {
    if (this.opts.mode !== "showcase") return;
    this.applyTutorial(frame);
    this.invalidate();
  }

  private stemColors(): string[] {
    const style = getComputedStyle(this.host);
    const colors = ["vocals", "drums", "bass", "instruments"].map((stem) => style.getPropertyValue(`--wave-${stem}`).trim());
    // Convert CSS oklch tokens through the browser's color parser for three.js.
    const context = document.createElement("canvas").getContext("2d");
    return colors.map((color) => { if (!context) return "#e5484d"; context.fillStyle = color; context.fillRect(0, 0, 1, 1); const pixel = context.getImageData(0, 0, 1, 1).data; return `rgb(${pixel[0]},${pixel[1]},${pixel[2]})`; });
  }

  /**
   * Chapter 01 opening, 0 a full DJ setup to 1 the SP-1 alone. Scroll-driven and
   * display only: it moves the camera, the shadow area and what is visible.
   */
  setShowcaseIntro(value: number): void {
    if (this.opts.mode !== "showcase") return;
    const state = introState(value);
    if (state.intro === this.introApplied) return;
    if (!this.dj) {
      this.dj = new DjSetup(this.stemColors());
      this.scene.add(this.dj.group, this.dj.overlay);
    }
    this.introApplied = state.intro;
    this.intro = state;
    this.dj.update(state);
    this.rig.visible = state.product;
    if (this.pool) this.pool.material.opacity = 0.85 * state.sink;
    // The shadow area follows the setup as it contracts onto the SP-1.
    const cam = this.key.shadow.camera;
    cam.left = -52 * state.shadow; cam.right = 52 * state.shadow;
    cam.top = 56 * state.shadow; cam.bottom = -56 * state.shadow;
    cam.updateProjectionMatrix();
    this.shadowDirty = true;
    this.placeShowcase();
    this.invalidate();
  }

  setShowcaseWaveforms(progress: number, reduced: boolean): void {
    if (this.opts.mode !== "showcase") return;
    if (!this.showcaseWaves) {
      const rgb = this.stemColors();
      this.showcaseWaves = new ShowcaseWaveforms(rgb);
      this.scene.add(this.showcaseWaves.group);
    }
    this.waveProgress = progress;
    this.waveReduced = reduced;
    this.invalidate();
  }

  private placeShowcase(): void {
    const pose = this.showcasePose;
    if (!pose) return;
    const halfFov = THREE.MathUtils.degToRad(FOV / 2);
    // The full hardware stays in frame; reserve a separate upper volume for audio.
    const zoom = Math.min(0.76, pose.zoom * 0.72);
    let distance = 43 / (Math.tan(halfFov) * Math.min(1, this.camera.aspect) * 0.9 * zoom);
    const direction = new THREE.Vector3(...pose.direction).normalize();
    this.target.set(...pose.target).multiplyScalar(0.15);
    let rise = 12;
    const e = this.intro.camera;
    if (e < 1) {
      // Open on the whole DJ setup from the DJ's side, then crane over into the product view.
      const from = new THREE.Vector3(-0.38, 0.56, 1).normalize();
      const right = new THREE.Vector3().crossVectors(from, new THREE.Vector3(0, 1, 0)).normalize();
      const up = new THREE.Vector3().crossVectors(right, from).normalize();
      const reach = (v: THREE.Vector3) => Math.abs(v.x) * (DJ_HALF_W + 4) + Math.abs(v.y) * 20 + Math.abs(v.z) * (DJ_HALF_D + 4);
      const wide = Math.max(reach(right) / (Math.tan(halfFov) * this.camera.aspect), reach(up) / Math.tan(halfFov)) * 1.08 + reach(from) * 0.6;
      direction.lerpVectors(from, direction, e).normalize();
      distance = wide * Math.pow(distance / wide, e);
      this.target.lerpVectors(new THREE.Vector3(DJ_CENTRE[0], DJ_CENTRE[1] + 16, DJ_CENTRE[2]), this.target, e);
      rise *= e;
    }
    // Level horizon for the setup, rolling into the product view's desk-plan orientation.
    this.camera.up.set(0, 1 - e, -e).normalize();
    this.camera.position.copy(this.target).addScaledVector(direction, distance);
    this.camera.lookAt(this.target);
    this.camera.updateMatrixWorld(true);
    const lift = new THREE.Vector3().setFromMatrixColumn(this.camera.matrixWorld, 1).multiplyScalar(rise);
    this.target.add(lift);
    this.camera.position.add(lift);
    this.camera.updateMatrixWorld(true);
  }

  /** Suspend or resume drawing (collapsed, off-screen). */
  setRunning(running: boolean): void {
    this.running = running;
    if (running) this.invalidate();
  }

  /** A still of the current frame, shown while the live model is suspended. */
  snapshot(): string | null {
    try {
      this.renderer.render(this.scene, this.camera);
      return this.canvas.toDataURL("image/webp", 0.9);
    } catch {
      return null;
    }
  }

  private applyTutorial(f: TutorialFrame): void {
    for (const [c, st] of this.press) st.target = f.pressed.includes(c) ? 1 : 0;
    this.rocker.target = f.pressed.includes("rocker-fwd") ? -1 : f.pressed.includes("rocker-rwd") ? 1 : 0;
    for (let i = 0; i < 4; i++) {
      const v = f.faders[i];
      if (v !== undefined) this.setFader(i, v);
    }
    for (const t of this.tint.values()) t.target = 0;
    for (const c of f.highlight) {
      const t = this.tint.get(CONTROL_NODE[c]);
      if (t) t.target = 1;
    }
    this.tutorialLeds = f.leds;
    const g = f.ghost;
    if (!g) {
      if (this.ghost) this.ghost.visible = false;
    } else {
      if (!this.ghost) {
        this.ghost = new THREE.Mesh(
          new THREE.BoxGeometry(6.4, 0.1, 0.42),
          new THREE.MeshBasicMaterial({ color: 0xe5484d, toneMapped: false }),
        );
        this.scene.add(this.ghost);
      }
      this.ghost.visible = true;
      this.ghost.position.set(FADER_X_MM[g.i] ?? 0, 4.62, faderValueToZmm(g.pos));
    }
  }

  private light(i: number, level: number): void {
    const led = this.leds[i];
    if (!led || level === led.level) return;
    led.level = level;
    led.material.emissiveIntensity = Math.pow(level, 1.5) * 6;
    led.glow.opacity = Math.pow(level, 1.4) * 0.9;
  }

  // ----------------------------------------------------------- queries ----

  private ray(clientX: number, clientY: number): THREE.Ray {
    const r = this.canvas.getBoundingClientRect();
    this.ndc.set(((clientX - r.left) / r.width) * 2 - 1, -(((clientY - r.top) / r.height) * 2 - 1));
    this.raycaster.setFromCamera(this.ndc, this.camera);
    return this.raycaster.ray;
  }

  /** The control under a screen point, tested against 14 boxes only. */
  pick(clientX: number, clientY: number): Control | null {
    const ray = this.ray(clientX, clientY);
    let best: Control | null = null;
    let bestD = Infinity;
    for (const { control, box } of this.boxes) {
      if (!ray.intersectBox(box, this.hit)) continue;
      const d = this.hit.distanceToSquared(ray.origin);
      if (d < bestD) {
        bestD = d;
        best = control;
      }
    }
    return best;
  }

  toUserSpace(clientX: number, clientY: number): { x: number; y: number } | null {
    const p = this.ray(clientX, clientY).intersectPlane(this.plane, this.hit);
    return p ? planeToUserSpace(p.x, p.z) : null;
  }

  /** Screen position of a control's touch volume (acceptance checks). */
  screenPoint(control: Control): { x: number; y: number } | null {
    const b = this.boxes.find((z) => z.control === control);
    if (!b) return null;
    const p = b.box.getCenter(new THREE.Vector3());
    p.y = TOUCH_PLANE_Y_MM;
    p.project(this.camera);
    const r = this.canvas.getBoundingClientRect();
    return { x: r.left + ((p.x + 1) / 2) * r.width, y: r.top + ((1 - p.y) / 2) * r.height };
  }

  // ------------------------------------------------------------ camera ----

  private fit(): void {
    if (this.disposed) return;
    const w = Math.max(1, this.host.clientWidth);
    const h = Math.max(1, this.host.clientHeight);
    const cap = this.opts.mode === "showcase" ? (this.opts.coarsePointer ? 1.5 : 2) : (this.opts.coarsePointer ? 2 : 2.5);
    const dpr = Math.min(window.devicePixelRatio || 1, cap);
    this.renderer.setPixelRatio(dpr);
    this.renderer.setSize(w, h, false);
    this.camera.aspect = w / h;
    this.camera.updateProjectionMatrix();
    if (this.opts.mode === "showcase" && this.showcasePose) {
      this.placeShowcase();
      this.invalidate();
      return;
    }
    // A model the user has turned keeps its angle through a resize.
    if (this.orbit && (this.opts.mode !== "tutorial" || this.userMoved)) {
      this.invalidate();
      return;
    }

    const corners: THREE.Vector3[] = [];
    for (const x of [FRAME_MIN[0], FRAME_MAX[0]])
      for (const y of [FRAME_MIN[1], FRAME_MAX[1]])
        for (const z of [FRAME_MIN[2], FRAME_MAX[2]]) corners.push(new THREE.Vector3(x, y, z));
    const target = new THREE.Vector3(0.3, 0, -0.4);
    const v = new THREE.Vector3();
    const extent = () => {
      let minX = Infinity;
      let maxX = -Infinity;
      let minY = Infinity;
      let maxY = -Infinity;
      for (const c of corners) {
        v.copy(c).project(this.camera);
        minX = Math.min(minX, v.x);
        maxX = Math.max(maxX, v.x);
        minY = Math.min(minY, v.y);
        maxY = Math.max(maxY, v.y);
      }
      return { minX, maxX, minY, maxY };
    };
    const place = (d: number) => {
      this.camera.position.copy(target).addScaledVector(this.viewDir, d);
      this.camera.lookAt(target);
      this.camera.updateMatrixWorld(true);
    };
    const right = new THREE.Vector3();
    const up = new THREE.Vector3();
    let d = 200;
    for (let round = 0; round < 4; round++) {
      let lo = 40;
      let hi = 900;
      for (let i = 0; i < 22; i++) {
        const mid = (lo + hi) / 2;
        place(mid);
        const e = extent();
        const worst = Math.max(e.maxX - e.minX, e.maxY - e.minY) / 2;
        if (worst > FILL) lo = mid;
        else hi = mid;
      }
      d = hi;
      place(d);
      const e = extent();
      const half = d * Math.tan(THREE.MathUtils.degToRad(FOV / 2));
      right.setFromMatrixColumn(this.camera.matrixWorld, 0);
      up.setFromMatrixColumn(this.camera.matrixWorld, 1);
      target.addScaledVector(right, ((e.minX + e.maxX) / 2) * half * this.camera.aspect);
      target.addScaledVector(up, ((e.minY + e.maxY) / 2) * half);
    }
    place(d);
    this.target.copy(target);
    if (this.orbit) {
      this.orbit.target.copy(target);
      this.orbit.update();
    }
    this.invalidate();
  }

  // -------------------------------------------------------------- loop ----

  invalidate(): void {
    if (!this.raf && !this.disposed) this.raf = requestAnimationFrame(this.frame);
  }

  private readonly frame = (t: number): void => {
    this.raf = 0;
    if (this.disposed) return;
    const dt = this.last ? (t - this.last) / 1000 : 1 / 60;
    this.last = t;
    let active = false;
    const snap = this.opts.reducedMotion;

    if (this.source && this.running) {
      this.applyTutorial(this.source(t));
      active = true;
    }

    for (const [control, s] of this.press) {
      const before = s.x;
      if (snap) {
        s.x = s.target;
        s.v = 0;
      } else if (s.x !== s.target || s.v !== 0) {
        if (springStep(s, s.target, dt)) active = true;
      }
      if (s.x === before) continue;
      const def = PRESS[control];
      const name = CONTROL_NODE[control];
      const node = this.nodes.get(name);
      const base = this.base.get(name);
      if (!def || !node || !base) continue;
      const k = (s.x * def.travelMm * PRESS_GAIN) / 1000;
      node.position.set(base.x + def.dir[0] * k, base.y + def.dir[1] * k, base.z + def.dir[2] * k);
      this.shadowDirty = true;
    }

    const rk = this.rocker;
    const rockerNode = this.nodes.get("Rocker");
    if (rockerNode) {
      const before = rk.x;
      if (rk.drag != null) {
        rk.x = -rk.drag * ROCKER_DRAG_GAIN;
        rk.v = 0;
      } else if (snap) {
        rk.x = rk.target;
      } else if (rk.x !== rk.target || rk.v !== 0) {
        if (springStep(rk, rk.target, dt, 70, 0.7)) active = true;
      }
      if (rk.x !== before) {
        rockerNode.rotation.y = rk.x * ROCKER_MAX_RAD;
        this.shadowDirty = true;
      }
    }

    const sample = this.ledSample?.();
    if (sample) {
      for (let i = 0; i < this.leds.length; i++) this.light(i, ledLevel(sample.values[i] ?? 0, this.lights));
      if (sample.animated) active = true;
    } else if (this.tutorialLeds) {
      for (let i = 0; i < this.leds.length; i++) this.light(i, Math.max(0, Math.min(1, this.tutorialLeds[i] ?? 0)));
    }

    for (const tn of this.tint.values()) {
      if (tn.x === tn.target) continue;
      const next = snap ? tn.target : tn.x + (tn.target - tn.x) * Math.min(1, dt * 22);
      tn.x = Math.abs(tn.target - next) < 0.01 ? tn.target : next;
      if (tn.x !== tn.target) active = true;
      const k = tn.x * HIGHLIGHT_GAIN;
      for (const m of tn.materials) m.emissive.setRGB(0.92 * k, 0.1 * k, 0.14 * k);
    }

    if (this.orbit) {
      this.orbit.update();
    }
    if (this.shadowDirty) {
      this.renderer.shadowMap.needsUpdate = true;
      this.shadowDirty = false;
    }
    if (this.showcaseWaves) {
      this.showcaseWaves.introGate = this.intro.ripples;
      this.showcaseWaves.update(this.waveProgress, this.waveReduced, this.camera, this.target);
    }
    if (this.opts.mode === "showcase" && !this.warmed && this.nodes.size > 0) {
      // Compile the hidden SP-1 now, so its first appearance mid-scroll does not stall.
      const shown = this.rig.visible;
      this.rig.visible = true;
      this.renderer.compile(this.scene, this.camera);
      this.rig.visible = shown;
      this.warmed = true;
    }
    this.renderer.render(this.scene, this.camera);
    if (this.opts.mode === "showcase") {
      this.canvas.dataset["showcasePose"] = JSON.stringify(this.showcasePose);
      this.canvas.dataset["waveChapter"] = String(this.showcaseWaves?.group.userData["chapter"] ?? 0);
      this.canvas.dataset["waveSequence"] = JSON.stringify(this.showcaseWaves?.group.userData["sequence"] ?? {});
      this.canvas.dataset["waveProgress"] = this.waveProgress.toFixed(4);
      this.canvas.dataset["intro"] = JSON.stringify({ intro: this.intro.intro, pull: this.intro.pull, sink: this.intro.sink, camera: this.intro.camera, setup: this.intro.setup, product: this.intro.product, leds: this.intro.leds });
    }
    if (active && this.running) this.invalidate();
    else this.last = 0;
  };

  private readonly onLost = (e: Event): void => {
    e.preventDefault();
    this.opts.onContextLost();
  };

  dispose(): void {
    if (this.disposed) return;
    this.disposed = true;
    if (this.raf) cancelAnimationFrame(this.raf);
    this.resize.disconnect();
    this.showcaseWaves?.dispose();
    this.dj?.dispose();
    this.orbit?.dispose();
    this.canvas.removeEventListener("webglcontextlost", this.onLost);
    this.scene.traverse((o) => {
      const mesh = o as THREE.Mesh;
      if (!mesh.isMesh) return;
      mesh.geometry.dispose();
      const mat = mesh.material;
      for (const m of Array.isArray(mat) ? mat : [mat]) m.dispose();
    });
    for (const z of this.zones.children) (z as THREE.LineSegments).geometry.dispose();
    for (const d of this.disposables) d.dispose();
    this.renderer.dispose();
    this.canvas.remove();
  }
}
