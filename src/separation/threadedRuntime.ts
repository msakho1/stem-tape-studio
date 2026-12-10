import glue from "onnxruntime-web/ort-wasm-simd-threaded.mjs?raw";
import runtimeAsset from "../../public/wasm/ort-runtime-1.31.1.asset.json";

let moduleUrl: string | undefined;

/** Keep the installed glue unbundled: pthreads must load its default factory. */
export function threadedRuntimePaths(): { mjs: string; wasm: string } {
  moduleUrl ??= URL.createObjectURL(new Blob([glue], { type: "text/javascript" }));
  return { mjs: moduleUrl, wasm: new URL(runtimeAsset.url, self.location.origin).href };
}