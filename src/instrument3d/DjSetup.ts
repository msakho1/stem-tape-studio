import * as THREE from "three";
import { mergeGeometries } from "three/examples/jsm/utils/BufferGeometryUtils.js";
import {
  DJ_CENTRE, DJ_HALF_D, DJ_HALF_W, DJ_LAG, DJ_LIFT, DJ_SCALE, DJ_SINK_XZ, DJ_SINK_Y, DJ_SWIRL, DJ_TOP,
  djWarp, type IntroState,
} from "./djIntroTimeline";
import { signalAt } from "./waveformTimeline";

const f = (n: number) => n.toFixed(5);
/** Same function as djWarp in djIntroTimeline.ts. */
const HEAD = `
uniform float uPull;
uniform float uSink;
vec3 djWarp(vec3 p) {
  vec2 o = p.xz - vec2(${f(DJ_CENTRE[0])}, ${f(DJ_CENTRE[2])});
  float d = length(o / vec2(${f(DJ_HALF_W)}, ${f(DJ_HALF_D)})) / 1.41421356;
  float w = smoothstep(0.0, 1.0, uPull * ${f(1 + DJ_LAG)} - d * ${f(DJ_LAG)});
  float a = w * 1.57079633 + sin(w * 3.14159265) * ${f(DJ_SWIRL)} * d;
  o *= mix(vec2(1.0), vec2(${f(DJ_SCALE[0])}, ${f(DJ_SCALE[2])}), w);
  float ca = cos(a), sa = sin(a);
  o = vec2(ca * o.x - sa * o.y, sa * o.x + ca * o.y);
  float h = (p.y - (${f(DJ_CENTRE[1])})) * mix(1.0, ${f(DJ_SCALE[1])}, w);
  h += sin(w * 3.14159265) * ${f(DJ_LIFT)} * d;
  o *= 1.0 - ${f(DJ_SINK_XZ)} * uSink;
  h *= 1.0 - ${f(DJ_SINK_Y)} * uSink;
  return vec3(${f(DJ_CENTRE[0])} + o.x, ${f(DJ_CENTRE[1])} + h, ${f(DJ_CENTRE[2])} + o.y);
}`;
const PROJECT = `
vec4 mvPosition = vec4( transformed, 1.0 );
#ifdef USE_INSTANCING
  mvPosition = instanceMatrix * mvPosition;
#endif
mvPosition = modelMatrix * mvPosition;
mvPosition.xyz = djWarp( mvPosition.xyz );
mvPosition = viewMatrix * mvPosition;
gl_Position = projectionMatrix * mvPosition;`;
const WORLD = `
#if defined( USE_ENVMAP ) || defined( DISTANCE ) || defined ( USE_SHADOWMAP ) || defined ( USE_TRANSMISSION ) || NUM_SPOT_LIGHT_COORDS > 0
  worldPosition.xyz = djWarp( worldPosition.xyz );
#endif`;

const SILVER = 0xb6b8ba, BLACK = 0x141414, RUBBER = 0x0b0b0b, CHROME = 0xdcdcdc, CAP = 0xcfcfcf;
const DECK_X = 66, DECK_W = 86, DEPTH = 68, MIXER_W = 46, FOOT = 3;
const BARS = 64, TRAILS = 8;

function tint<T extends THREE.BufferGeometry>(g: T, hex: number): T {
  const c = new THREE.Color(hex);
  const n = g.getAttribute("position").count;
  const a = new Float32Array(n * 3);
  for (let i = 0; i < n; i++) a.set([c.r, c.g, c.b], i * 3);
  g.setAttribute("color", new THREE.BufferAttribute(a, 3));
  return g;
}
/** Tessellated so the vacuum can bend the body rather than slide it. */
const box = (w: number, h: number, d: number, x: number, y: number, z: number, hex: number) =>
  tint(new THREE.BoxGeometry(w, h, d, Math.max(1, Math.ceil(w / 6)), 1, Math.max(1, Math.ceil(d / 6))).translate(x, y + h / 2, z), hex);
const cyl = (r: number, h: number, x: number, y: number, z: number, hex: number, radial = 28) =>
  tint(new THREE.CylinderGeometry(r, r, h, radial).translate(x, y + h / 2, z), hex);
const rod = (r: number, length: number, y: number, z: number, hex: number) =>
  tint(new THREE.CylinderGeometry(r, r, length, 14).rotateX(Math.PI / 2).translate(0, y, z), hex);

function canvasTexture(w: number, h: number, paint: (c: CanvasRenderingContext2D) => void): THREE.CanvasTexture {
  const canvas = document.createElement("canvas");
  canvas.width = w; canvas.height = h;
  const c = canvas.getContext("2d");
  if (c) paint(c);
  const t = new THREE.CanvasTexture(canvas);
  t.colorSpace = THREE.SRGBColorSpace;
  t.anisotropy = 4;
  return t;
}
/** Deterministic grain: no Math.random, so every visit draws the same surface. */
function grain(c: CanvasRenderingContext2D, w: number, h: number, light: string, dark: string, count: number): void {
  let seed = 7;
  const next = () => (seed = (seed * 16807) % 2147483647) / 2147483647;
  for (let i = 0; i < count; i++) {
    c.strokeStyle = i % 2 ? light : dark;
    c.globalAlpha = 0.04 + next() * 0.07;
    const y = next() * h, x = next() * w;
    c.beginPath(); c.moveTo(x, y); c.lineTo(x + 40 + next() * 220, y); c.stroke();
  }
  c.globalAlpha = 1;
}
const PX = 8;
function deckPlate(): THREE.CanvasTexture {
  const w = DECK_W * PX, h = DEPTH * PX;
  return canvasTexture(w, h, (c) => {
    c.fillStyle = "#b9bbbd"; c.fillRect(0, 0, w, h);
    grain(c, w, h, "#ffffff", "#6a6c6e", 900);
    const px = (DECK_W / 2 - 8) * PX, py = (DEPTH / 2 - 1) * PX;
    c.strokeStyle = "#5f6163"; c.lineWidth = 10; c.beginPath(); c.arc(px, py, 33 * PX, 0, Math.PI * 2); c.stroke();
    c.strokeStyle = "#e6e7e8"; c.lineWidth = 2; c.beginPath(); c.arc(px, py, 34 * PX, 0, Math.PI * 2); c.stroke();
    // Pitch slot and scale.
    const sx = (DECK_W / 2 + 36) * PX, top = (DEPTH / 2 + 1) * PX, bottom = (DEPTH / 2 + 27) * PX;
    c.fillStyle = "#0d0d0d"; c.fillRect(sx - 9, top, 18, bottom - top);
    c.strokeStyle = "#2c2d2e"; c.lineWidth = 2;
    for (let i = 0; i <= 16; i++) { const y = top + 8 + (bottom - top - 16) * i / 16; c.beginPath(); c.moveTo(sx - (i % 4 ? 24 : 34), y); c.lineTo(sx - 14, y); c.stroke(); }
    c.fillStyle = "#2c2d2e"; c.font = "600 13px monospace"; c.textAlign = "center";
    c.fillText("PITCH", sx - 6, top - 12);
    c.fillText("START · STOP", (DECK_W / 2 - 34) * PX + 6, (DEPTH / 2 + 24) * PX - 8);
    c.fillText("33     45", (DECK_W / 2 - 20) * PX, (DEPTH / 2 + 26.5) * PX);
    c.strokeStyle = "#8f9193"; c.lineWidth = 3; c.strokeRect(6, 6, w - 12, h - 12);
  });
}
function mixerFace(): THREE.CanvasTexture {
  const w = MIXER_W * PX, h = DEPTH * PX, cx = w / 2, cy = h / 2;
  return canvasTexture(w, h, (c) => {
    c.fillStyle = "#151515"; c.fillRect(0, 0, w, h);
    grain(c, w, h, "#3a3a3a", "#000000", 500);
    c.strokeStyle = "#8d8d8d"; c.fillStyle = "#9a9a9a"; c.font = "600 10px monospace"; c.textAlign = "center";
    const names = ["TRIM", "HI", "MID", "LOW"];
    for (const s of [-1, 1]) {
      const x = cx + s * 9 * PX;
      names.forEach((name, i) => {
        const y = cy + (-27 + i * 8) * PX;
        c.lineWidth = 1.5; c.setLineDash([2, 4]); c.beginPath(); c.arc(x, y, 3.1 * PX, Math.PI * 0.75, Math.PI * 2.25); c.stroke(); c.setLineDash([]);
        c.fillText(name, x, y + 4.4 * PX);
      });
      c.fillStyle = "#050505"; c.fillRect(x - 5, cy + 5 * PX, 10, 18 * PX); c.fillStyle = "#9a9a9a";
      c.lineWidth = 1.5;
      for (let i = 0; i <= 10; i++) { const y = cy + (6 + i * 1.6) * PX; c.beginPath(); c.moveTo(x + 22, y); c.lineTo(x + (i % 5 ? 30 : 36), y); c.stroke(); }
      c.fillText(s < 0 ? "CH 1" : "CH 2", x, cy + 1.8 * PX);
      for (const k of [-27, -17]) { c.setLineDash([2, 4]); c.beginPath(); c.arc(cx + s * 18 * PX, cy + k * PX, 3.1 * PX, Math.PI * 0.75, Math.PI * 2.25); c.stroke(); c.setLineDash([]); }
    }
    c.fillStyle = "#050505"; c.fillRect(cx - 9 * PX, cy + 29.5 * PX - 5, 18 * PX, 10);
    c.fillRect(cx - 3.4 * PX, cy - 29 * PX, 6.8 * PX, 26.5 * PX);
    c.fillStyle = "#d9534f"; c.fillRect(cx - 9 * PX, cy + 26.4 * PX, 18 * PX, 2);
    c.strokeStyle = "#4a4a4a"; c.lineWidth = 3; c.strokeRect(6, 6, w - 12, h - 12);
  });
}
function recordTexture(): THREE.CanvasTexture {
  const n = 512, m = n / 2;
  return canvasTexture(n, n, (c) => {
    c.fillStyle = "#0a0a0a"; c.fillRect(0, 0, n, n);
    for (let r = 92; r < 250; r += 2) {
      c.strokeStyle = r % 38 < 4 ? "#000000" : r % 4 ? "#161616" : "#222222";
      c.lineWidth = 1; c.beginPath(); c.arc(m, m, r, 0, Math.PI * 2); c.stroke();
    }
    // Light wedges across the grooves: what makes a turning record read as turning.
    for (const angle of [0.5, 0.5 + Math.PI]) {
      const g = c.createLinearGradient(m, m, m + Math.cos(angle) * 250, m + Math.sin(angle) * 250);
      g.addColorStop(0.3, "rgba(255,255,255,0)"); g.addColorStop(1, "rgba(255,255,255,0.3)");
      c.fillStyle = g; c.beginPath(); c.moveTo(m, m); c.arc(m, m, 250, angle - 0.16, angle + 0.16); c.closePath(); c.fill();
    }
    c.fillStyle = "#c8423f"; c.beginPath(); c.arc(m, m, 84, 0, Math.PI * 2); c.fill();
    c.fillStyle = "#f2efe9"; c.fillRect(m - 60, m - 30, 120, 3);
    c.font = "600 17px monospace"; c.textAlign = "center"; c.fillText("STEM TAPE", m, m - 40);
    c.font = "11px monospace"; c.fillText("SIDE A · 33⅓", m, m + 46);
    c.fillStyle = "#b9bbbd"; c.beginPath(); c.arc(m, m, 7, 0, Math.PI * 2); c.fill();
  });
}

/**
 * Two turntables and a mixer that are drawn into the SP-1. Display only: one vertex
 * warp shared by every part, its shadows and the audio trails. No instrument state.
 */
export class DjSetup {
  readonly group = new THREE.Group();
  private readonly pull = { value: 0 };
  private readonly sink = { value: 0 };
  private readonly owned: { dispose(): void }[] = [];
  private readonly depth: THREE.MeshDepthMaterial;
  private readonly platters: THREE.Group[] = [];
  private readonly arms: THREE.Mesh[] = [];
  private readonly pitch: THREE.Mesh[] = [];
  private readonly channel: THREE.Mesh[] = [];
  private readonly knobs: THREE.Mesh[] = [];
  private readonly cross: THREE.Mesh;
  private readonly vu: THREE.InstancedMesh;
  private readonly trails: THREE.Mesh<THREE.BufferGeometry, THREE.MeshBasicMaterial>;
  private readonly lit: THREE.Color[];
  private readonly scratch = new THREE.Color();

  constructor(colors: readonly string[]) {
    this.group.position.set(DJ_CENTRE[0], DJ_CENTRE[1], DJ_CENTRE[2]);
    this.depth = this.warp(new THREE.MeshDepthMaterial({ depthPacking: THREE.RGBADepthPacking }));
    const metal = this.warp(new THREE.MeshStandardMaterial({ vertexColors: true, metalness: 0.88, roughness: 0.36 }));
    const matte = this.warp(new THREE.MeshStandardMaterial({ vertexColors: true, metalness: 0.15, roughness: 0.6 }));
    const overlay = (map: THREE.Texture, metalness: number, roughness: number) => {
      this.owned.push(map);
      return this.warp(new THREE.MeshStandardMaterial({ map, metalness, roughness, polygonOffset: true, polygonOffsetFactor: -2, polygonOffsetUnits: -2 }));
    };
    const plate = overlay(deckPlate(), 0.7, 0.42);
    const face = overlay(mixerFace(), 0.2, 0.55);
    const vinyl = overlay(recordTexture(), 0.25, 0.3);
    const add = <T extends THREE.Object3D>(o: T, parent: THREE.Object3D = this.group): T => {
      const mesh = o as unknown as THREE.Mesh;
      if (mesh.isMesh) { mesh.castShadow = true; mesh.receiveShadow = true; mesh.frustumCulled = false; mesh.customDepthMaterial = this.depth; this.owned.push(mesh.geometry); }
      parent.add(o);
      return o;
    };
    const flat = (w: number, d: number) => new THREE.PlaneGeometry(w, d, Math.ceil(w / 6), Math.ceil(d / 6)).rotateX(-Math.PI / 2);

    const still: THREE.BufferGeometry[] = [];
    const shiny: THREE.BufferGeometry[] = [];
    const TOP = DJ_TOP, BODY = DJ_TOP - FOOT;
    for (const s of [-1, 1]) {
      const dx = s * DECK_X;
      for (const fx of [-36, 36]) for (const fz of [-27, 27]) still.push(cyl(4.5, FOOT, dx + fx, 0, fz, RUBBER));
      shiny.push(box(DECK_W, BODY, DEPTH, dx, FOOT, 0, SILVER));
      add(new THREE.Mesh(flat(DECK_W, DEPTH), plate)).position.set(dx, TOP + 0.03, 0);
      // Platter, record and spindle turn together.
      const platter = add(new THREE.Group());
      platter.position.set(dx - 8, 0, -1);
      const profile = [[31.5, TOP + 0.1], [31.5, TOP + 2.5], [30.6, TOP + 3.2], [24, TOP + 3.2], [16, TOP + 3.2], [8, TOP + 3.2], [0.01, TOP + 3.2]].map(([r, y]) => new THREE.Vector2(r, y));
      add(new THREE.Mesh(mergeGeometries([tint(new THREE.LatheGeometry(profile, 64), SILVER), cyl(0.9, 2.2, 0, TOP + 3.2, 0, CHROME, 12)]), metal), platter);
      add(new THREE.Mesh(new THREE.RingGeometry(0.9, 29.6, 64, 6).rotateX(-Math.PI / 2), vinyl), platter).position.y = TOP + 3.5;
      this.platters.push(platter);
      // Tonearm on its pivot at the rear right.
      still.push(cyl(5.6, 3, dx + 33, TOP, -20, BLACK));
      const arm = add(new THREE.Mesh(mergeGeometries([
        cyl(2.6, 6.5, 0, 3, 0, CHROME, 18), rod(0.62, 40, 8.2, 16, CHROME), rod(2.7, 7, 8.2, -7.5, 0x2a2a2a),
        tint(new THREE.BoxGeometry(3.2, 1, 6.4).translate(0, 7.5, 37.5), BLACK), tint(new THREE.BoxGeometry(1, 1.8, 1).translate(0, 6.3, 39), CHROME),
      ]), metal));
      arm.position.set(dx + 33, TOP, -20);
      this.arms.push(arm);
      shiny.push(box(11, 1.3, 7, dx - 35, TOP, 27, SILVER), box(4.6, 0.9, 3, dx - 23.5, TOP, 29.5, SILVER), box(4.6, 0.9, 3, dx - 17.5, TOP, 29.5, SILVER), cyl(3.4, 1.7, dx - 35, TOP, -26, SILVER));
      still.push(cyl(3.2, 2.6, dx - 37, TOP, 16, BLACK));
      const cap = add(new THREE.Mesh(box(6.2, 2.3, 3.2, 0, 0, 0, 0x202020), matte));
      cap.position.set(dx + 36, TOP, 14);
      this.pitch.push(cap);
    }
    for (const fx of [-18, 18]) for (const fz of [-27, 27]) still.push(cyl(3.6, FOOT, fx, 0, fz, RUBBER));
    still.push(box(MIXER_W, BODY, DEPTH, 0, FOOT, 0, BLACK));
    add(new THREE.Mesh(flat(MIXER_W, DEPTH), face)).position.set(0, TOP + 0.03, 0);
    add(new THREE.Mesh(mergeGeometries(still), matte));
    add(new THREE.Mesh(mergeGeometries(shiny), metal));

    const knob = mergeGeometries([cyl(2.1, 3.4, 0, 0, 0, 0x2b2b2b, 20), tint(new THREE.BoxGeometry(0.5, 0.3, 2).translate(0, 3.5, 1), 0xf2f2f2)]);
    this.owned.push(knob);
    for (const [x, z] of [[-9, -27], [-9, -19], [-9, -11], [-9, -3], [9, -27], [9, -19], [9, -11], [9, -3], [-18, -27], [-18, -17], [18, -27], [18, -17]] as const) {
      const k = add(new THREE.Mesh(knob, matte));
      k.position.set(x, TOP, z);
      this.knobs.push(k);
    }
    const fader = mergeGeometries([tint(new THREE.BoxGeometry(5.2, 2.4, 2.8).translate(0, 1.2, 0), CAP), tint(new THREE.BoxGeometry(5.3, 2.5, 0.4).translate(0, 1.2, 0), 0x202020)]);
    this.owned.push(fader);
    for (const x of [-9, 9]) { const c = add(new THREE.Mesh(fader, matte)); c.position.set(x, TOP, 14); this.channel.push(c); }
    this.cross = add(new THREE.Mesh(fader, matte));
    this.cross.rotation.y = Math.PI / 2;
    this.cross.position.set(0, TOP, 29.5);

    // Level meters and the two pilot lights: lit segments are unlit colour, like LEDs.
    this.vu = add(new THREE.InstancedMesh(new THREE.BoxGeometry(1.7, 0.4, 1.3), this.warp(new THREE.MeshBasicMaterial({ toneMapped: false })), 22));
    this.vu.castShadow = false;
    const m = new THREE.Matrix4();
    for (let i = 0; i < 20; i++) this.vu.setMatrixAt(i, m.makeTranslation((i < 10 ? -1.4 : 1.4), TOP + 0.25, -5.5 - (i % 10) * 2.4));
    this.vu.setMatrixAt(20, m.makeTranslation(-DECK_X - 37, TOP + 2.7, 16));
    this.vu.setMatrixAt(21, m.makeTranslation(DECK_X - 37, TOP + 2.7, 16));
    this.lit = [new THREE.Color(0x35d07f), new THREE.Color(0xf2b63c), new THREE.Color(0xe5484d)];
    for (let i = 0; i < 22; i++) this.vu.setColorAt(i, this.lit[2]!);

    // Stem-coloured sound over each deck, later the trails of the vacuum.
    const g = new THREE.BufferGeometry();
    const quads = TRAILS * BARS;
    g.setAttribute("position", new THREE.BufferAttribute(new Float32Array(quads * 12), 3).setUsage(THREE.DynamicDrawUsage));
    const tones = new Float32Array(quads * 12);
    colors.forEach((value, lane) => {
      const c = new THREE.Color(value);
      for (const side of [0, 1]) for (let k = 0; k < BARS * 4; k++) tones.set([c.r, c.g, c.b], ((side * 4 + lane) * BARS * 4 + k) * 3);
    });
    g.setAttribute("color", new THREE.BufferAttribute(tones, 3));
    const index = new Uint16Array(quads * 6);
    for (let q = 0; q < quads; q++) index.set([q * 4, q * 4 + 1, q * 4 + 2, q * 4 + 2, q * 4 + 1, q * 4 + 3], q * 6);
    g.setIndex(new THREE.BufferAttribute(index, 1));
    this.trails = new THREE.Mesh(g, new THREE.MeshBasicMaterial({ vertexColors: true, transparent: true, depthWrite: false, toneMapped: false, side: THREE.DoubleSide }));
    this.trails.frustumCulled = false;
    this.owned.push(g, this.trails.material);
    // World-space positions: the trail is warped on the CPU with the same function.
    this.trails.matrixAutoUpdate = false;
    this.owned.push(metal, matte, plate, face, vinyl, this.depth, this.vu.material as THREE.Material);
  }

  /** The trails are a scene child of their own: their vertices are already in world space. */
  get overlay(): THREE.Object3D { return this.trails; }

  private warp<T extends THREE.Material>(material: T): T {
    material.onBeforeCompile = (shader) => {
      shader.uniforms["uPull"] = this.pull;
      shader.uniforms["uSink"] = this.sink;
      shader.vertexShader = shader.vertexShader
        .replace("#include <common>", `#include <common>\n${HEAD}`)
        .replace("#include <project_vertex>", PROJECT)
        .replace("#include <worldpos_vertex>", `#include <worldpos_vertex>\n${WORLD}`);
    };
    material.customProgramCacheKey = () => "dj-vacuum";
    return material;
  }

  update(s: IntroState): void {
    this.group.visible = s.setup;
    this.trails.visible = s.setup && s.sink < 1;
    if (!s.setup) return;
    this.pull.value = s.pull;
    this.sink.value = s.sink;
    this.platters.forEach((p, i) => { p.rotation.y = -s.spin * (i ? 0.92 : 1); });
    this.arms.forEach((a, i) => { a.rotation.y = -0.6 - s.arm * (i ? 0.8 : 1); });
    this.pitch.forEach((p, i) => { p.position.z = 3 + 22 * (i ? 1 - s.pitch : s.pitch); });
    this.channel.forEach((c, i) => { c.position.z = 7 + 15 * (1 - (s.faders[i] ?? 0.5)); });
    this.cross.position.x = s.cross * 7.5;
    this.knobs.forEach((k, i) => { k.rotation.y = Math.sin(s.intro * (5 + (i % 4) * 1.7) + i) * 1.9; });
    for (let i = 0; i < 20; i++) {
      const side = i < 10 ? 0 : 1, step = i % 10;
      const level = (0.25 + signalAt(s.intro * 9, 1 + side, side) * 1.5) * (s.faders[side] ?? 0.5) * 1.6;
      const on = step / 10 < level;
      this.vu.setColorAt(i, this.scratch.copy(this.lit[step < 6 ? 0 : step < 8 ? 1 : 2]!).multiplyScalar(on ? 1 : 0.1));
    }
    if (this.vu.instanceColor) this.vu.instanceColor.needsUpdate = true;

    const a = this.trails.geometry.getAttribute("position") as THREE.BufferAttribute;
    // The sound is lighter than the hardware: it trails behind, then dives into the SP-1.
    const pull = Math.min(1, s.pull * 0.9 + s.sink * 0.1);
    const dive = 0.9 * s.sink;
    for (let row = 0; row < TRAILS; row++) {
      const side = row < 4 ? -1 : 1, lane = row % 4;
      for (let k = 0; k < BARS; k++) {
        const u = k / (BARS - 1);
        const arc = Math.sin(u * Math.PI);
        const x = DJ_CENTRE[0] + side * (104 - u * 100);
        const z = DJ_CENTRE[2] + (lane - 1.5) * 8 - 2;
        const y = DJ_CENTRE[1] + 31 + arc * 9 + lane * 1.2;
        // The signal runs from each deck toward the mixer as the page scrolls.
        const amp = signalAt(u * 5 - s.intro * 7, lane, side > 0 ? 1 : 0) * (0.25 + 0.75 * Math.sqrt(arc)) * 8;
        const i = (row * BARS + k) * 4;
        for (let v = 0; v < 4; v++) {
          const p = djWarp([x + (v < 2 ? -0.42 : 0.42), y + (v % 2 ? amp : -amp), z], pull, s.sink, dive);
          a.setXYZ(i + v, p[0], p[1], p[2]);
        }
      }
    }
    a.needsUpdate = true;
    this.trails.material.opacity = 0.9 * (1 - s.sink * s.sink);
  }

  dispose(): void {
    for (const o of this.owned) o.dispose();
    (this.vu.geometry as THREE.BufferGeometry).dispose();
    this.trails.removeFromParent();
    this.group.removeFromParent();
  }
}
