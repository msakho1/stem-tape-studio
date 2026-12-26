import * as THREE from "three";
import { chapterState, signalAt, transitionMix, effectSignal, smooth } from "./waveformTimeline";
import { showcaseSample } from "./showcaseTimeline";
const BARS = 128;
const NAMES = ["Vocals", "Drums", "Bass", "Instruments"];
/** Distinct chapter compositions, pooled geometry, real scene depth. Never a second canvas renderer. */
export class ShowcaseWaveforms {
  readonly group = new THREE.Group();
  private readonly rows: THREE.LineSegments<THREE.BufferGeometry, THREE.LineBasicMaterial>[] = [];
  private readonly labels: THREE.Sprite[] = [];
  private readonly textures: THREE.CanvasTexture[] = [];
  private readonly marks: THREE.LineSegments<THREE.BufferGeometry, THREE.LineBasicMaterial>;
  private readonly right = new THREE.Vector3();
  private readonly up = new THREE.Vector3();
  private readonly normal = new THREE.Vector3();
  private readonly centre = new THREE.Vector3();
  private readonly point = new THREE.Vector3();
  private readonly colors: THREE.Color[];
  private labelText: string[] = [];
  /** Chapter 01 ripples wait for the opening transformation to resolve. */
  introGate = 1;
  constructor(colors: readonly string[]) {
    this.colors = colors.map(c => new THREE.Color(c));
    for (let i = 0; i < 8; i++) {
      const g = new THREE.BufferGeometry();
      g.setAttribute("position", new THREE.BufferAttribute(new Float32Array(BARS * 6), 3).setUsage(THREE.DynamicDrawUsage));
      const row = new THREE.LineSegments(g, new THREE.LineBasicMaterial({ color: this.colors[i % 4] ?? 0x737373, transparent: true, depthWrite: false, toneMapped: false }));
      row.frustumCulled = false;
      this.group.add(row); this.rows.push(row);
    }
    const g = new THREE.BufferGeometry();
    g.setAttribute("position", new THREE.BufferAttribute(new Float32Array(1200 * 3), 3).setUsage(THREE.DynamicDrawUsage));
    this.marks = new THREE.LineSegments(g, new THREE.LineBasicMaterial({ color: 0x777777, transparent: true, depthWrite: false, toneMapped: false }));
    this.marks.frustumCulled = false; this.group.add(this.marks);
    for (let i = 0; i < 10; i++) {
      const canvas = document.createElement("canvas"); canvas.width = 512; canvas.height = 64;
      const texture = new THREE.CanvasTexture(canvas); texture.colorSpace = THREE.SRGBColorSpace;
      const sprite = new THREE.Sprite(new THREE.SpriteMaterial({ map: texture, transparent: true, depthWrite: false, toneMapped: false }));
      this.textures.push(texture); this.labels.push(sprite); this.group.add(sprite);
    }
  }
  private text(i: number, value: string) {
    if (this.labelText[i] === value) return;
    this.labelText[i] = value;
    const texture = this.textures[i]!;
    const context = (texture.image as HTMLCanvasElement).getContext("2d")!;
    context.clearRect(0, 0, 512, 64); context.fillStyle = "#666666";
    context.font = "24px monospace";
    if (context.measureText(value).width > 490) context.font = `${Math.floor(24 * 490 / context.measureText(value).width)}px monospace`;
    context.textAlign = "center"; context.fillText(value, 256, 43);
    texture.needsUpdate = true;
  }
  update(progress: number, reduced: boolean, camera: THREE.PerspectiveCamera, target: THREE.Vector3): void {
    const s = chapterState(progress, reduced);
    const demonstration = showcaseSample(progress, reduced);
    this.group.userData["chapter"] = s.chapter;
    this.group.userData["sequence"] = { t: s.t, split: s.split, playback: s.playback, effect: s.effect, loopLength: s.loopLength, mixes: [0,1,2,3].map(l => transitionMix(progress,l,reduced)) };
    this.right.setFromMatrixColumn(camera.matrixWorld, 0); this.up.setFromMatrixColumn(camera.matrixWorld, 1); this.normal.setFromMatrixColumn(camera.matrixWorld, 2);
    const distance = camera.position.distanceTo(target);
    this.centre.copy(target).addScaledVector(this.normal, distance * 0.12);
    const height = distance * 0.88 * Math.tan(THREE.MathUtils.degToRad(camera.fov / 2));
    const width = height * camera.aspect;
    const pos = (x: number, y: number, z = 0) => this.point.copy(this.centre).addScaledVector(this.right, x * width).addScaledVector(this.up, y * height).addScaledVector(this.normal, z);
    const put = (a: THREE.BufferAttribute, i: number, x: number, y: number, z = 0) => { const p = pos(x,y,z); a.setXYZ(i,p.x,p.y,p.z); };
    this.labels.forEach(l => { l.visible = false; });
    const label = (i: number, text: string, x: number, y: number, size = 0.7) => {
      this.text(i,text); const l=this.labels[i]!; l.visible=true; l.position.copy(pos(x,y,3)); l.scale.set(width*size,width*size/8,1); (l.material as THREE.SpriteMaterial).opacity=s.edge;
    };
    let markCount = 0;
    const marks = this.marks.geometry.getAttribute("position") as THREE.BufferAttribute;
    const line = (x: number,y: number,x2: number,y2: number,z=0) => { put(marks,markCount++,x,y,z); put(marks,markCount++,x2,y2,z); };
    const box = (x: number,y: number,w: number,h: number,z=0) => { line(x,y,x+w,y,z);line(x+w,y,x+w,y+h,z);line(x+w,y+h,x,y+h,z);line(x,y+h,x,y,z); };
    this.rows.forEach((row, index) => {
      const lane=index%4, incoming=index>=4;
      const a=row.geometry.getAttribute("position") as THREE.BufferAttribute;
      row.visible=false;
      let left=-0.88, span=1.76, y=0.55, gain=1, depth=0;
      if(s.chapter===0) return;
      if(s.chapter===1) {
        if(incoming || (s.split===0 && lane>0)) return;
        y=0.55+(0.3-lane*0.2)*s.split; gain=(1-s.split)+(demonstration.frame.faders[lane] ?? 0.65)*s.split; depth=-lane*3*s.split;
        if(s.split>0.5) label(lane,NAMES[lane]!,0.55,y+0.095,0.65);
      } else if(s.chapter===2 || s.chapter===3) {
        if(index>0 && !(s.chapter===3 && s.effect==="echo" && index===4)) return;
        y=0.58-(incoming?0.19:0); gain=incoming?0.38:1; depth=incoming?-10:2;
      } else if(s.chapter===4) {
        const blend=transitionMix(progress,lane,reduced);
        left=incoming?0.1:-0.88;span=0.78;y=0.81-lane*0.17;depth=incoming?-10:3;
        const merge=smooth((s.t-0.8)/0.18);
        left=left*(1-merge)-0.88*merge;span=span*(1-merge)+1.76*merge;
        gain=incoming?1-blend:1;
        if(incoming && gain<0.01) return;
        if(!incoming) label(lane,NAMES[lane]!,0,y+0.075,0.52);
      } else {
        if(incoming || (s.browserSplit===0 && lane>0)) return;
        left=-0.68;span=1.36;y=0.65+(0.19-lane*0.14)*s.browserSplit-s.browserPlay*0.25;depth=-lane*4;
        gain=1-s.browserSplit+s.browserSplit*0.7;
        if(s.browserSplit>0.8) label(lane,NAMES[lane]!,-0.6,y+0.075,0.5);
      }
      row.visible=true; row.material.opacity=s.edge*gain*0.85;
      row.material.color.copy(s.chapter===2 || s.chapter===3 || ((s.chapter===1?s.split:s.browserSplit)<0.1 && s.chapter!==4) ? new THREE.Color(0x737373) : this.colors[lane]!);
      if(s.chapter===4 && incoming) row.material.color.offsetHSL(0, -0.15,0.16);
      for(let k=0;k<BARS;k++) {
        const u=k/(BARS-1),x=left+u*span;
        let value=signalAt(u*6,lane,incoming?1:0);
        if(s.chapter===1) value=(signalAt(u*6,0)+signalAt(u*6,1)+signalAt(u*6,2)+signalAt(u*6,3))/4*(1-s.split)+value*s.split;
        if(s.chapter===2) value=signalAt(u*6+s.phase,0);
        if(s.chapter===3) value=effectSignal(u*6-(incoming?0.35:0),s);
        if(s.chapter===4 && !incoming) { const mix=transitionMix(progress,lane,reduced); value=value*(1-mix)+signalAt(u*6,lane,1)*mix; }
        if(s.chapter===5) value=signalAt(u*6+s.browserPlay*2,lane)*s.browserSplit+(signalAt(u*6,0)+signalAt(u*6,1))/2*(1-s.browserSplit);
        const amp=value*0.12*(s.chapter===1?gain:1);
        const arc=Math.sin(u*Math.PI)*0.025;
        put(a,k*2,x,y+arc-amp,depth+Math.sin(u*Math.PI)*4);put(a,k*2+1,x,y+arc+amp,depth+Math.sin(u*Math.PI)*4);
      }
      a.needsUpdate=true;
    });
    if(s.chapter===0) {
      // Concentric acoustic ripples around, not across, the product.
      for(let ring=0;ring<3;ring++) { const radius=0.3+((s.t*1.7+ring/3)%1)*0.55;
        for(let k=0;k<64;k++) {const a=k/64*Math.PI*2,b=(k+1)/64*Math.PI*2;line(Math.cos(a)*radius,Math.sin(a)*radius*0.33-0.18,Math.cos(b)*radius,Math.sin(b)*radius*0.33-0.18,-18-ring*4);} }
    }
    if(s.chapter===1 && s.split<0.6) label(8,"ONE RECORDING",0,0.85);
    if(s.chapter===2) {
      const playhead=-0.75+((s.phase%1+1)%1)*1.5;line(playhead,0.41,playhead,0.77,8);label(8,s.playback,0,0.87);
      line(-0.78,0.37,0.78,0.37); for(let k=0;k<9;k++) line(-0.78+k*0.195,0.35,-0.78+k*0.195,0.39);
    }
    if(s.chapter===3) {
      const w=1.6*s.loopLength;box(-0.8,0.43,w,0.3,6);
      for(let i=0;i<Math.min(8,Math.floor(1/s.loopLength));i++) line(-0.8+w*i,0.37,-0.8+w*(i+0.8),0.37,4);
      label(8,s.effect.toUpperCase(),0,0.86); label(9,s.loopLength<0.14?"1/8 NOTE ↻":s.loopLength<0.3?"1/4 BAR ↻":s.loopLength<0.6?"1/2 BAR ↻":"1 BAR ↻",0,0.24);
    }
    if(s.chapter===4) {
      label(8,s.t>0.83?"SONG B · TRANSITION COMPLETE":"SONG A → MASHUP → SONG B",0,0.94,1.55);
      for(let lane=0;lane<4;lane++) {const y=0.81-lane*0.17;line(-0.07,y,0.07,y,-3);line(0.07,y,0.03,y+0.025,-3);}
    }
    if(s.chapter===5) {
      box(-0.88,0.22-s.browserPlay*0.18,1.76,0.75+s.browserPlay*0.18,-16);
      line(-0.88,0.86,0.88,0.86,-16);
      label(8,s.t<0.3?"AUDIO FILE → BROWSER":s.t<0.7?"ONE SONG → FOUR STEMS":"PLAY ON THE VIRTUAL SP-1",0,0.93,1.6);
      if(s.browserPlay>0) for(let lane=0;lane<4;lane++) {const x=-0.3+lane*0.2;line(x,0.2,x,-0.07, -6-lane*2);line(x,-0.07,x-0.025,-0.035,-6-lane*2);}
    }
    this.marks.material.opacity=s.edge*(s.chapter===0?0.16*this.introGate:0.55);
    marks.needsUpdate=true;this.marks.geometry.setDrawRange(0,markCount);
  }
  dispose(): void {
    for(const row of this.rows) {row.geometry.dispose();row.material.dispose();}
    this.marks.geometry.dispose();this.marks.material.dispose();
    this.labels.forEach(l => (l.material as THREE.SpriteMaterial).dispose());this.textures.forEach(t=>t.dispose());this.group.removeFromParent();
  }
}
