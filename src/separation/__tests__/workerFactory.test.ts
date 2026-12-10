import { afterEach, describe, expect, it, vi } from "vitest";
import { createSeparationWorker } from "../workerFactory";

vi.mock("../separation.worker.ts?worker&url", () => ({ default: "/assets/separation-worker.js" }));
afterEach(() => { vi.restoreAllMocks(); vi.unstubAllGlobals(); });

describe("isolated separation worker bootstrap", () => {
  it("imports the same-origin graph from a local blob and releases its URL on cancellation", async () => {
    let bootstrap: Blob | null = null;
    const create = vi.spyOn(URL, "createObjectURL").mockImplementation(blob => {
      if (!(blob instanceof Blob)) throw new Error("Expected a local worker blob");
      bootstrap = blob;
      return "blob:local";
    });
    const revoke = vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
    const stop = vi.fn();
    vi.stubGlobal("location", { origin: "https://stemtape.com" });
    vi.stubGlobal("Worker", class {
      constructor(url: string, options: WorkerOptions) {
        expect(url).toBe("blob:local");
        expect(options.type).toBe("module");
      }
      terminate = stop;
    });
    const worker = createSeparationWorker();
    expect(create).toHaveBeenCalledOnce();
    expect(await (bootstrap as unknown as Blob).text()).toBe('import "https://stemtape.com/assets/separation-worker.js";');
    worker.terminate();
    expect(revoke).toHaveBeenCalledWith("blob:local");
    expect(stop).toHaveBeenCalledOnce();
  });
  it("releases the bootstrap URL when worker creation fails", () => {
    vi.spyOn(URL, "createObjectURL").mockReturnValue("blob:failed");
    const revoke = vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
    vi.stubGlobal("location", { origin: "https://stemtape.com" });
    vi.stubGlobal("Worker", class { constructor() { throw new Error("blocked"); } });
    expect(createSeparationWorker).toThrow("blocked");
    expect(revoke).toHaveBeenCalledWith("blob:failed");
  });
});
