// Rebuilds the STEM TAPE copy of the SP-1 model from the upstream GLB.
// Usage: bun scripts/build-sp1-model.mjs <upstream sp1.glb> <output.glb>
// Upstream: chattock/sp1-tape-looper web/assets/sp1.glb (MIT).
// Removes Teenage Engineering marks, compresses geometry, and writes
// src/instrument3d/modelManifest.json (part names and positions) for tests.
import { NodeIO } from "@gltf-transform/core";
import { ALL_EXTENSIONS } from "@gltf-transform/extensions";
import { dedup, prune, weld, meshopt, getBounds } from "@gltf-transform/functions";
import { MeshoptEncoder, MeshoptDecoder } from "meshoptimizer";
import { readFileSync, writeFileSync } from "node:fs";

const [src, out] = process.argv.slice(2);
if (!src || !out) throw new Error("usage: build-sp1-model.mjs <in.glb> <out.glb>");
const REMOVED = ["Print.RearTELogo0", "Print.RearTELogo1", "Print.RearCredits", "Print.RearModel"];

await MeshoptEncoder.ready;
await MeshoptDecoder.ready;
const io = new NodeIO()
  .registerExtensions(ALL_EXTENSIONS)
  .registerDependencies({ "meshopt.encoder": MeshoptEncoder, "meshopt.decoder": MeshoptDecoder });
const doc = await io.read(src);
const root = doc.getRoot();
// Self-contained distribution: retain the complete copyright, permission and
// warranty notice inside the GLB itself, not only on the website.
root.getAsset().copyright = readFileSync("public/licenses/sp1-model-MIT.txt", "utf8").trim();
for (const node of root.listNodes()) if (REMOVED.includes(node.getName())) node.dispose();
// No textures exist, so texture coordinates are dead weight.
for (const mesh of root.listMeshes())
  for (const prim of mesh.listPrimitives()) prim.setAttribute("TEXCOORD_0", null);

const r = (n) => Math.round(n * 1e6) / 1e6;
const parts = {};
for (const node of root.listNodes()) {
  const name = node.getName();
  if (!/^(Button\.|Fader\d$|Rocker$|Rocker\.Paddle$|LED\.|Housing\.)/.test(name)) continue;
  const b = getBounds(node);
  parts[name] = { min: b.min.map(r), max: b.max.map(r), extras: node.getExtras() };
}
const names = root.listNodes().map((n) => n.getName()).sort();

await doc.transform(dedup(), prune(), weld(), meshopt({ encoder: MeshoptEncoder, level: "medium" }));
await io.write(out, doc);
writeFileSync(
  "src/instrument3d/modelManifest.json",
  JSON.stringify({ source: "chattock/sp1-tape-looper web/assets/sp1.glb", removed: REMOVED, names, parts }, null, 1) + "\n",
);
console.log("nodes", names.length, "parts", Object.keys(parts).length);
