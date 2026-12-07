import { describe, expect, it } from "vitest";
import { formatSize } from "@/device/formatSize";
describe("formatSize (decimal units)", () => {
  it("KB below 1 MB", () => { expect(formatSize(512)).toBe("0.51 KB"); expect(formatSize(8192)).toBe("8.19 KB"); expect(formatSize(999_000)).toBe("999 KB"); });
  it("MB between 1 MB and 1 GB", () => { expect(formatSize(1_000_000)).toBe("1 MB"); expect(formatSize(89_300_992)).toBe("89.3 MB"); expect(formatSize(1_048_576)).toBe("1.05 MB"); });
  it("GB at 1 GB or more", () => { expect(formatSize(1e9)).toBe("1 GB"); expect(formatSize(3_800_000_000)).toBe("3.8 GB"); expect(formatSize(3_865_470_566)).toBe("3.87 GB"); });
  it("trims trailing zeros and promotes on rounding", () => { expect(formatSize(2_500_000)).toBe("2.5 MB"); expect(formatSize(999_999)).toBe("1 MB"); });
});
