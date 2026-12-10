import glue from "onnxruntime-web/ort-wasm-simd-threaded.mjs?raw";
import wasmUrl from "onnxruntime-web/ort-wasm-simd-threaded.wasm?url";

let moduleUrl: string | undefined;

/** Keep the installed glue unbundled: pthreads must load its default factory. */
export function threadedRuntimePaths(): { mjs: string; wasm: string } {
  moduleUrl ??= URL.createObjectURL(new Blob([glue], { type: "text/javascript" }));
  return { mjs: moduleUrl, wasm: new URL(wasmUrl, self.location.origin).href };
}