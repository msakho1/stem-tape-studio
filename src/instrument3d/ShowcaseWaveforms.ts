import * as THREE from "three";
import { signalAt, transitionMix, waveState, waveformAmplitude } from "./waveformTimeline";

const BARS = 112;
const PARTICLES = 20;
/** Eight pooled waveform ribbons embedded in the existing scene and depth buffer. */
export class ShowcaseWaveforms {
  readonly group = new THREE.Group();
  private readonly rows: { bars: THREE.LineSegments<THREE.BufferGeometry, THREE.LineBasicMaterial>; halo: THREE.Points<THREE.BufferGeometry, THREE.PointsMaterial>; particles: THREE.Points<THREE.BufferGeometry, THREE.PointsMaterial> }[] = [];
  private readonly right = new THREE.Vector3();
  private readonly up = new THREE.Vector3();
  private readonly normal = new THREE.Vector3();
  private readonly centre = new THREE.Vector3();
  private readonly point = new THREE.Vector3();

  constructor(colors: readonly string[]) {
    for (let row = 0; row < 8; row++) {
      const color = new THREE.Color(colors[row % 4] ?? "#e5484d");
      const geometry = new THREE.BufferGeometry();
      geometry.setAttribute("position", new THREE.BufferAttribute(new Float32Array((BARS * 2 + 8) * 3), 3).setUsage(THREE.DynamicDrawUsage));
      const bars = new THREE.LineSegments(geometry, new THREE.LineBasicMaterial({ color, transparent: true, opacity: 0, depthWrite: false, toneMapped: false }));
      const glowGeometry = new THREE.BufferGeometry();
      glowGeometry.setAttribute("position", new THREE.BufferAttribute(new Float32Array(BARS * 3), 3).setUsage(THREE.DynamicDrawUsage));
      const halo = new THREE.Points(glowGeometry, new THREE.PointsMaterial({ color, size: 2.5, transparent: true, opacity: 0, depthWrite: false, toneMapped: false, alphaTest: 0.005 }));
      halo.material.onBeforeCompile = (shader) => { shader.fragmentShader = shader.fragmentShader.replace("#include <opaque_fragment>", "diffuseColor.a *= pow(max(0.0, 1.0 - length(gl_PointCoord - vec2(0.5)) * 2.0), 3.0);\n#include <opaque_fragment>"); };
      const particleGeometry = new THREE.BufferGeometry();
      particleGeometry.setAttribute("position", new THREE.BufferAttribute(new Float32Array(PARTICLES * 3), 3).setUsage(THREE.DynamicDrawUsage));
      const particles = new THREE.Points(particleGeometry, new THREE.PointsMaterial({ color, size: 0.6, transparent: true, opacity: 0, depthWrite: false, toneMapped: false }));
      for (const object of [bars, halo, particles]) { object.frustumCulled = false; object.renderOrder = 2; this.group.add(object); }
      this.rows.push({ bars, halo, particles });
    }
  }

  update(progress: number, reduced: boolean, camera: THREE.PerspectiveCamera, target: THREE.Vector3): void {
    const state = waveState(progress, reduced);
    this.right.setFromMatrixColumn(camera.matrixWorld, 0);
    this.up.setFromMatrixColumn(camera.matrixWorld, 1);
    this.normal.setFromMatrixColumn(camera.matrixWorld, 2);
    // Float above the desk/model depth; reserve the centre for the physical SP-1.
    const front = Math.min(35, camera.position.distanceTo(target) * 0.24);
    this.centre.copy(target).addScaledVector(this.normal, front);
    const height = (camera.position.distanceTo(target) - front) * Math.tan(THREE.MathUtils.degToRad(camera.fov / 2));
    const width = height * camera.aspect;
    const split = Math.max(state.split, state.browserSplit);
    const put = (buffer: THREE.BufferAttribute, i: number, x: number, y: number, depth: number) => {
      this.point.copy(this.centre).addScaledVector(this.right, x * width).addScaledVector(this.up, y * height).addScaledVector(this.normal, depth);
      buffer.setXYZ(i, this.point.x, this.point.y, this.point.z);
    };
    this.rows.forEach(({ bars, halo, particles }, row) => {
      const lane = row % 4;
      const song = row >= 4 ? 1 : 0;
      const blend = transitionMix(state.progress, lane);
      const opacity = state.opacity * (song ? state.second * (1 - blend) : 1);
      bars.material.opacity = opacity * 0.8;
      halo.material.opacity = opacity * 0.13;
      particles.material.opacity = opacity * 0.6;
      const barsPosition = bars.geometry.getAttribute("position") as THREE.BufferAttribute;
      const glowPosition = halo.geometry.getAttribute("position") as THREE.BufferAttribute;
      const particlePosition = particles.geometry.getAttribute("position") as THREE.BufferAttribute;
      const rowY = (0.72 - lane * 0.48) * split;
      for (let k = 0; k < BARS; k++) {
        const u = k / (BARS - 1);
        // Ribbons wrap around the device, with a clear central window for its controls.
        const x = (u * 1.88 - 0.94) * (song ? -1 : 1);
        const arch = Math.sin(u * Math.PI) * (lane < 2 ? 0.1 : -0.1) * split;
        const y = rowY + arch + song * (1 - blend) * 0.08;
        const combined = (signalAt(u * 7 + state.phase, 0) + signalAt(u * 7 + state.phase, 1)) / 2;
        const stemA = waveformAmplitude(u * 7, lane, 0, state);
        const stemB = waveformAmplitude(u * 7, lane, 1, state);
        const effect = 1 + state.loop * Math.sin(u * 27 + state.phase * 4) * 0.28;
        const amp = (combined * (1 - split) + (stemA * (1 - blend) + stemB * blend) * split) * 0.15 * effect;
        const centralFade = Math.abs(x) < 0.43 && Math.abs(y) < 0.72 ? 0.015 : 1;
        const depth = -4 - lane * 1.1 - song * 1.5;
        put(barsPosition, k * 2, x, y - amp * centralFade, depth);
        put(barsPosition, k * 2 + 1, x, y + amp * centralFade, depth);
        put(glowPosition, k, x, y, depth);
      }
      // Captured window brackets shrink with the loop, then collapse on release.
      const left = -0.92;
      const right = left + state.loopLength * 0.42 * state.loop;
      const y = rowY - 0.05;
      const h = 0.16 * state.loop;
      const corners = [[left, y - h], [left, y + h], [left, y + h], [right, y + h], [right, y + h], [right, y - h], [right, y - h], [left, y - h]];
      corners.forEach(([x, cy], k) => put(barsPosition, BARS * 2 + k, x ?? 0, cy ?? 0, -3 - lane));
      for (let k = 0; k < PARTICLES; k++) {
        const u = ((k / PARTICLES + state.phase * 0.09) % 1 + 1) % 1;
        const x = u * 1.88 - 0.94;
        put(particlePosition, k, x, rowY + Math.sin(u * Math.PI) * (lane < 2 ? 0.1 : -0.1) * split + Math.sin(k * 2.3) * 0.035, -3 - lane);
      }
      barsPosition.needsUpdate = glowPosition.needsUpdate = particlePosition.needsUpdate = true;
    });
  }

  dispose(): void {
    for (const row of this.rows) for (const object of [row.bars, row.halo, row.particles]) { object.geometry.dispose(); object.material.dispose(); }
    this.group.removeFromParent();
  }
}