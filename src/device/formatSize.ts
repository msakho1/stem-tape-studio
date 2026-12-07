/** Decimal (SI) display of a byte count: KB below 1 MB, MB below 1 GB, else GB; ≤2 decimals, no trailing zeros. Display only. */
export function formatSize(bytes: number): string {
  const b = Math.max(0, bytes);
  const [div, unit] = b >= 1e9 ? [1e9, "GB"] : b >= 1e6 ? [1e6, "MB"] : [1e3, "KB"];
  let v = Math.round((b / div) * 100) / 100;
  // Rounding can reach the next unit (999,999 B → "1000 KB"); promote it.
  if (v >= 1000 && unit !== "GB") return formatSize(unit === "KB" ? 1e6 : 1e9);
  return `${Number(v.toFixed(2))} ${unit}`;
}
