import { describe, expect, it } from "vitest";
import { validStems } from "../validate";

const stems = () => Object.fromEntries(["vocals", "drums", "bass", "other"].map(k => [k, [new Float32Array([0, 1]), new Float32Array([0, 1])]]));
describe("provider output validity", () => {
  it("requires four finite, stereo, full-length stems", () => {
    expect(validStems(stems(), 2)).toBe(true);
    const bad = stems(); bad["vocals"] = [new Float32Array([NaN, 1]), new Float32Array(2)];
    expect(validStems(bad, 2)).toBe(false);
    expect(validStems({ ...stems(), drums: [new Float32Array(1), new Float32Array(1)] }, 2)).toBe(false);
    const missing = stems(); delete missing["bass"];
    expect(validStems(missing, 2)).toBe(false);
  });
  it("does not reject a legitimate silent stem", () => {
    const quiet = stems(); quiet["bass"] = [new Float32Array(2), new Float32Array(2)];
    expect(validStems(quiet, 2)).toBe(true);
  });
});