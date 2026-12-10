import glue from "onnxruntime-web/ort-wasm-simd-threaded.mjs?raw";

// URL from public/wasm/ort-runtime-1.31.1.asset.json. Public JSON is served as
// JSON, not a JavaScript module; the regression test keeps this URL in sync.
const wasmUrl = "/__l5e/assets-v1/b42e3149-bc2d-4ba5-892a-cf5fe91a4121/ort-wasm-simd-threaded-1.31.1.wasm";

let moduleUrl: string | undefined;

/** Keep the installed glue unbundled: pthreads must load its default factory. */
export function threadedRuntimePaths(): { mjs: string; wasm: string } {
  moduleUrl ??= URL.createObjectURL(new Blob([glue], { type: "text/javascript" }));
  return { mjs: moduleUrl, wasm: new URL(wasmUrl, self.location.origin).href };
}