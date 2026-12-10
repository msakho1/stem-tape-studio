/** Sole approved model: MIT Open-Unmix HQ, four verified float32 ONNX graphs. */
import vocals from "@/assets/separation/umxhq-vocals.onnx.asset.json";
import drums from "@/assets/separation/umxhq-drums.onnx.asset.json";
import bass from "@/assets/separation/umxhq-bass.onnx.asset.json";
import other from "@/assets/separation/umxhq-other.onnx.asset.json";
export interface ModelFile { stem: string; url: string; sizeBytes: number; sha256: string; }
export interface SeparationModel {
  files: ModelFile[];
  label: string;
  preset: "umxhq";
  sizeBytes: number;
  /** Package-author desktop pipeline measurements; not a hardware guarantee. */
  rtf: { webgpu: number; wasm: number };
}
export const SEPARATION_MODEL: SeparationModel = {
  files: [
    { stem: "vocals", url: vocals.url, sizeBytes: vocals.size, sha256: "bf4aae473c455b6dfe6d07480886401c3c68c206d1d463ab6fe99a815730d438" },
    { stem: "drums", url: drums.url, sizeBytes: drums.size, sha256: "45c39d031fb86e8aaa15eadf5b14da40cea0bcf46c56dd8da310b0d4f9a2048a" },
    { stem: "bass", url: bass.url, sizeBytes: bass.size, sha256: "9065b08398898010b01a4882b55fad4223d29558f7711790257aaf774ef169e1" },
    { stem: "other", url: other.url, sizeBytes: other.size, sha256: "b1287759a26fca078df7e363228968dfcf71271054e8898a94060ed7adb35c3a" },
  ],
  label: "Stem separation", preset: "umxhq",
  sizeBytes: vocals.size + drums.size + bass.size + other.size,
  rtf: { webgpu: 0.29, wasm: 0.12 },
};

/** Model output order → SP-1 slot. "other" is the instrument stem. */
export const STEM_TO_SLOT = {
  vocals: "vocal",
  drums: "drums",
  bass: "bass",
  other: "instrument",
} as const;

export type ModelStem = keyof typeof STEM_TO_SLOT;
export const MODEL_STEMS: ModelStem[] = ["vocals", "drums", "bass", "other"];
export const STEM_DISPLAY: Record<ModelStem, string> = {
  vocals: "Vocals",
  drums: "Drums",
  bass: "Bass",
  other: "Instruments",
};

/** Cache API store the runtime writes fetched models into. */
export const MODEL_CACHE = "audio-neural";
