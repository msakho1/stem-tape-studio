import { afterEach, describe, expect, it, vi } from "vitest";
import { threadedRuntimePaths } from "../threadedRuntime";
import runtimeAsset from "../../../public/wasm/ort-runtime-1.31.1.asset.json";

vi.mock("onnxruntime-web/ort-wasm-simd-threaded.mjs?raw", () => ({ default: "export default function factory() {}" }));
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
    expect(paths).toEqual({ mjs: "blob:runtime", wasm: new URL(runtimeAsset.url, "https://stemtape.com").href });
    await vi.waitFor(() => expect(code).toBe("export default function factory() {}"));
    expect(create).toHaveBeenCalledOnce();
  });
  it("references the matching runtime through a public asset pointer, never a source binary import", async () => {
    const { readFileSync } = await import("node:fs");
    const { createHash } = await import("node:crypto");
    const hash = (path: string) => createHash("sha256").update(readFileSync(path)).digest("hex");
    expect(hash("node_modules/onnxruntime-web/dist/ort-wasm-simd-threaded.wasm")).toBe("4b884c203b0fa48d057be3332c65513ff85aa3c5bddd6946acc0fab7ecda001d");
    expect(runtimeAsset.size).toBe(14848852);
    expect(runtimeAsset.content_type).toBe("application/wasm");
    expect(runtimeAsset.url).toMatch(/^\/__l5e\/assets-v1\/.+\/ort-wasm-simd-threaded-1\.31\.1\.wasm$/);
    expect(readFileSync("src/separation/threadedRuntime.ts", "utf8")).not.toMatch(/import\s+.*["'][^"']*\.wasm/);
    expect(readFileSync("src/separation/threadedRuntime.ts", "utf8")).not.toMatch(/^\s*import.*public\/wasm/m);
  });
});
