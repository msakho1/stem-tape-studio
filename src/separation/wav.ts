/** 24-bit PCM WAV encoder for separated stems. Pure; no I/O. */
export function encodeWav24(channels: Float32Array[], sampleRate: number): Uint8Array {
  const ch = channels.length;
  const frames = channels[0]?.length ?? 0;
  const dataBytes = frames * ch * 3;
  const out = new Uint8Array(44 + dataBytes);
  const v = new DataView(out.buffer);
  const str = (o: number, s: string) => { for (let i = 0; i < s.length; i++) out[o + i] = s.charCodeAt(i); };
  str(0, "RIFF"); v.setUint32(4, 36 + dataBytes, true); str(8, "WAVE");
  str(12, "fmt "); v.setUint32(16, 16, true); v.setUint16(20, 1, true); v.setUint16(22, ch, true);
  v.setUint32(24, sampleRate, true); v.setUint32(28, sampleRate * ch * 3, true);
  v.setUint16(32, ch * 3, true); v.setUint16(34, 24, true);
  str(36, "data"); v.setUint32(40, dataBytes, true);
  let o = 44;
  for (let i = 0; i < frames; i++) {
    for (let c = 0; c < ch; c++) {
      const s = Math.max(-1, Math.min(1, channels[c]![i] ?? 0));
      const n = Math.round(s < 0 ? s * 0x800000 : s * 0x7fffff);
      out[o++] = n & 0xff; out[o++] = (n >> 8) & 0xff; out[o++] = (n >> 16) & 0xff;
    }
  }
  return out;
}

/** Min/max peaks per bucket for waveform drawing (mono sum of channels). */
export function peaks(channels: Float32Array[], buckets: number): Float32Array {
  const n = channels[0]?.length ?? 0;
  const out = new Float32Array(buckets * 2);
  if (n === 0) return out;
  const step = n / buckets;
  for (let b = 0; b < buckets; b++) {
    let lo = 0, hi = 0;
    const end = Math.min(n, Math.floor((b + 1) * step));
    for (let i = Math.floor(b * step); i < end; i += 4) {
      let s = 0;
      for (const c of channels) s += c[i] ?? 0;
      s /= channels.length;
      if (s < lo) lo = s; if (s > hi) hi = s;
    }
    out[b * 2] = lo; out[b * 2 + 1] = hi;
  }
  return out;
}
