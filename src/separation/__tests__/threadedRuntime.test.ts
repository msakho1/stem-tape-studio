import { afterEach, describe, expect, it, vi } from "vitest";
import { threadedRuntimePaths } from "../threadedRuntime";

vi.mock("onnxruntime-web/ort-wasm-simd-threaded.mjs?raw", () => ({ default: "export default function factory() {}" }));
vi.mock("onnxruntime-web/ort-wasm-simd-threaded.wasm?url", () => ({ default: "/assets/ort.wasm" }));
afterEach(() => { vi.restoreAllMocks(); vi.unstubAllGlobals(); });

describe("isolated WASM pthread runtime", () => {
  it("reuses one unchanged glue blob and resolves its matching same-origin WASM", async () => {
    let code = "";
    const create = vi.spyOn(URL, "createObjectURL").mockImplementation(blob => {
      if (!(blob instanceof Blob)) throw new Error("Expected runtime glue blob");
      void blob.text().then(text => { code = text; });
      return "blob:runtime";
    });
    vi.stubGlobal("self", { location: { origin: "https://stemtape.com" } });
    const paths = threadedRuntimePaths();
    expect(threadedRuntimePaths()).toEqual(paths);
    expect(paths).toEqual({ mjs: "blob:runtime", wasm: "https://stemtape.com/assets/ort.wasm" });
    await vi.waitFor(() => expect(code).toBe("export default function factory() {}"));
    expect(create).toHaveBeenCalledOnce();
  });
});
