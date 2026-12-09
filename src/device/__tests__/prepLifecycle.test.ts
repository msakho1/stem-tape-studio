import { describe, expect, it } from "vitest";
import { PrepLifecycle, observeStorage } from "../prepLifecycle";

function clock() { let t = 0; return { now: () => t, adv: (ms: number) => { t += ms; } }; }

describe("prep lifecycle recorder", () => {
  it("records elapsed time and success", async () => {
    const c = clock(); const lc = new PrepLifecycle(c.now, () => 0);
    await lc.track("decode", "drums", () => { c.adv(42); return 1; });
    const r = lc.all()[0]!;
    expect(r.status).toBe("ok"); expect(r.elapsedMs).toBe(42);
  });
  it("records failure reason and rethrows", async () => {
    const lc = new PrepLifecycle(clock().now, () => 0);
    await expect(lc.track("decode", "bass", () => { throw new Error("bad header"); })).rejects.toThrow("bad header");
    expect(lc.all()[0]!.error).toBe("Error: bad header");
  });
  it("reports the stage that stalls past the threshold", () => {
    const c = clock(); const lc = new PrepLifecycle(c.now, () => 0);
    lc.begin("decode", "vocals").ok();
    lc.begin("resample", "song");
    c.adv(29_999); expect(lc.stalls()).toEqual([]);
    c.adv(1); expect(lc.stalls()).toEqual([{ id: 2, stage: "resample", subject: "song", pendingMs: 30_000 }]);
  });
  it("superseded stages are not stalls", () => {
    const c = clock(); const lc = new PrepLifecycle(c.now, () => 0);
    lc.begin("encode", "song"); lc.supersedePending("song"); c.adv(60_000);
    expect(lc.stalls()).toEqual([]);
  });
  it("records IndexedDB writes without altering them", async () => {
    const lc = new PrepLifecycle(clock().now, () => 0);
    const writes: number[] = [];
    const s = observeStorage({
      putChunk: async (_f: string, i: number, _b: Uint8Array) => { writes.push(i); },
      putManifest: async () => {}, prune: async () => {},
    }, lc, "song");
    await s.putChunk("fp", 3, new Uint8Array(8));
    expect(writes).toEqual([3]);
    expect(lc.all()[0]!.detail).toEqual({ chunk: 3, bytes: 8 });
  });
});
