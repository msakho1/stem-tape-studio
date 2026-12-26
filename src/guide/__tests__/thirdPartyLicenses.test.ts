import { describe, expect, it } from "vitest";
import { readFileSync } from "node:fs";
import {
  SP1_TAPE_LOOPER_ATTRIBUTION,
  SP1_MODEL_ATTRIBUTION,
  SP1_TAPE_LOOPER_LICENSE,
  SP1_TAPE_LOOPER_REPO_URL,
} from "@/guide/thirdPartyLicenses";

/**
 * The firmware page prints this text as the upstream project's own license, so
 * it has to be the upstream file byte-for-byte. The numbers below are the
 * measured contents of the root LICENSE at
 * https://github.com/chattock/sp1-tape-looper (1065 bytes on disk including
 * its trailing newline).
 */
describe("third-party license text", () => {
  it("is the upstream LICENSE byte-for-byte apart from its trailing newline", () => {
    expect(SP1_TAPE_LOOPER_LICENSE.length).toBe(1064);
    expect(SP1_TAPE_LOOPER_LICENSE).toBe(SP1_TAPE_LOOPER_LICENSE.trim());
    expect(SP1_TAPE_LOOPER_LICENSE.split("\n")).toHaveLength(21);
    expect(SP1_TAPE_LOOPER_LICENSE).not.toContain("\r");
    expect(SP1_TAPE_LOOPER_LICENSE.startsWith("MIT License\n\nCopyright (c) 2026 chattock\n\n")).toBe(true);
    expect(SP1_TAPE_LOOPER_LICENSE.endsWith("SOFTWARE.")).toBe(true);
  });

  it("carries both MIT condition sentences and the full warranty disclaimer", () => {
    expect(SP1_TAPE_LOOPER_LICENSE).toContain(
      'Permission is hereby granted, free of charge, to any person obtaining a copy\nof this software and associated documentation files (the "Software"), to deal\nin the Software without restriction, including without limitation the rights\nto use, copy, modify, merge, publish, distribute, sublicense, and/or sell\ncopies of the Software, and to permit persons to whom the Software is\nfurnished to do so, subject to the following conditions:',
    );
    expect(SP1_TAPE_LOOPER_LICENSE).toContain(
      "The above copyright notice and this permission notice shall be included in all\ncopies or substantial portions of the Software.",
    );
    expect(SP1_TAPE_LOOPER_LICENSE).toContain(
      'THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR\nIMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,\nFITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE\nAUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER\nLIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,\nOUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE\nSOFTWARE.',
    );
  });

  it("credits Chattock's SP-1 Tape Looper and links the original repository", () => {
    expect(SP1_TAPE_LOOPER_REPO_URL).toBe("https://github.com/chattock/sp1-tape-looper");
    expect(SP1_TAPE_LOOPER_ATTRIBUTION).toContain("Chattock");
    expect(SP1_TAPE_LOOPER_ATTRIBUTION).toContain("SP-1 Tape Looper");
  });

  it("retains the complete upstream notice with the model's copyright attribution", () => {
    const notice = readFileSync("public/licenses/sp1-model-MIT.txt", "utf8");
    expect(SP1_MODEL_ATTRIBUTION).toContain("web/assets/sp1.glb");
    expect(SP1_MODEL_ATTRIBUTION).toContain("Copyright (c) 2026 chattock");
    expect(SP1_MODEL_ATTRIBUTION).toContain("MIT License");
    expect(notice).toContain(SP1_TAPE_LOOPER_LICENSE);
  });
});
