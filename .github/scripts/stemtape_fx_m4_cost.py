#!/usr/bin/env python3
"""
stemtape_fx_m4_cost.py -- what the FX rack costs the audio thread, measured on
the code the firmware actually links (st69).

It loads an ELF -- in CI, the linked firmware image itself -- into a Cortex-M4
emulator, calls st_fx_prepare() and st_fx_process_block() at their linked
addresses the way stem_audio_block() and stem_render_run() do, and counts
what executes. No driver is linked and nothing is subtracted: every counted
instruction is the firmware's own, compiled by the firmware's own compiler
with the firmware's own flags.

WHAT THE NUMBER IS. An instruction-level CYCLE MODEL (Cortex-M4 TRM table
3-1): data processing and multiplies 1, MLA/MLS 2, a load or store 2, LDRD/
STRD 3, PUSH/POP/LDM/STM 1 + N, a taken branch 3, an untaken one 1, a divide
8. It is deterministic and it compares builds exactly.

WHAT IT IS NOT. It is not a measurement on the device. It does not model
flash wait states, the cache-less bus, interrupts, or the rest of the audio
block (decode, resample, mix), and it says nothing about how many cycles the
streamer needs -- so it cannot say whether a given total fits. It bounds the
FX share and catches a regression in it; the device decides the rest.

The budget (stemtape_fx_m4_budget.json) is a ratchet over the scenarios
below. 1333 cycles per output frame is the whole core: 64 MHz / 48 kHz.

Usage: stemtape_fx_m4_cost.py <elf> [--budget budget.json] [--report out.md]
"""

import json
import struct
import sys

try:
    from unicorn import Uc, UcError, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_HOOK_CODE
    from unicorn.arm_const import (UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_R0, UC_ARM_REG_R1,
                                   UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_PC)
    from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB, CS_MODE_MCLASS
except ImportError as exc:  # pragma: no cover
    print(f"FATAL: needs the unicorn and capstone Python packages ({exc})", file=sys.stderr)
    sys.exit(2)

CYCLES_PER_FRAME = 64_000_000 / 48_000
BLOCK = 256
FPB = 30735            # the reference song, 93.7 BPM
RATE_ONE = 65536

FILTER, ECHO, DIRT, STUTTER = 1, 2, 4, 8
DEFAULT_MACRO = bytes([10, 10, 7, 7])       # button order: filter, echo, dirt, stutter

FLASH_BASE, FLASH_SIZE = 0x00000000, 0x00200000
RAM_BASE, RAM_SIZE = 0x20000000, 0x00040000
# Scratch the emulated calls use. The image's own .data/.bss are not touched:
# nothing of the firmware runs except the two FX functions.
STACK_TOP = RAM_BASE + RAM_SIZE - 0x100
FX_ADDR = RAM_BASE + 0x20000            # the st_fx_t under test (49,364 B)
IO_ADDR = RAM_BASE + 0x30000            # one block of interleaved Q23
MACRO_ADDR = RAM_BASE + 0x31000
VIS_ADDR = RAM_BASE + 0x31100          # st_fx_vis_t, the lights' three peak holds
RETURN_ADDR = 0x001FF000


def load_elf(path):
    data = open(path, "rb").read()
    if data[:4] != b"\x7fELF" or data[4] != 1:
        raise SystemExit(f"FATAL: {path} is not a 32-bit ELF")
    e_phoff, e_shoff = struct.unpack_from("<II", data, 0x1C)
    e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<5H", data, 0x2A)
    segments = []
    for i in range(e_phnum):
        (p_type, p_off, p_vaddr, _p_paddr, p_filesz, _p_memsz, _p_flags,
         _p_align) = struct.unpack_from("<8I", data, e_phoff + i * e_phentsize)
        if p_type == 1 and p_filesz:
            segments.append((p_vaddr, data[p_off:p_off + p_filesz]))
    symbols = {}
    sections = [struct.unpack_from("<10I", data, e_shoff + i * e_shentsize)
                for i in range(e_shnum)]
    for (_name, sh_type, _flags, _addr, sh_off, sh_size, sh_link, _info, _align,
         sh_entsize) in sections:
        if sh_type != 2 or sh_entsize == 0:           # SHT_SYMTAB
            continue
        str_off = sections[sh_link][4]
        for j in range(sh_size // sh_entsize):
            st_name, st_value, _st_size, _info2, _other, _shndx = struct.unpack_from(
                "<IIIBBH", data, sh_off + j * sh_entsize)
            end = data.index(b"\0", str_off + st_name)
            name = data[str_off + st_name:end].decode("ascii", "replace")
            if name:
                symbols[name] = st_value
    return segments, symbols


class M4:
    """A Cortex-M4 that runs one function call at a time and prices it."""

    def __init__(self, elf):
        segments, self.sym = load_elf(elf)
        for need in ("st_fx_prepare", "st_fx_process_block"):
            if need not in self.sym:
                raise SystemExit(f"FATAL: {elf} has no symbol {need}")
        self.uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        self.uc.mem_map(FLASH_BASE, FLASH_SIZE)
        self.uc.mem_map(RAM_BASE, RAM_SIZE)
        for vaddr, blob in segments:
            if FLASH_BASE <= vaddr < FLASH_BASE + FLASH_SIZE or RAM_BASE <= vaddr < RAM_BASE + RAM_SIZE:
                self.uc.mem_write(vaddr, blob)
        self.uc.mem_write(RETURN_ADDR, b"\xfe\xe7")          # b .
        self.md = Cs(CS_ARCH_ARM, CS_MODE_THUMB | CS_MODE_MCLASS)
        self.cache = {}
        self.insns = 0
        self.cycles = 0
        self.prev = None
        self.uc.hook_add(UC_HOOK_CODE, self._hook)

    @staticmethod
    def _price(mn, ops):
        if mn.startswith(("ldrd", "strd")):
            return 3, False
        if mn.startswith(("push", "pop", "ldm", "stm")):
            return 1 + ops.count(",") + 1, "pc" in ops
        if mn.startswith(("ldr", "str")):
            return 2, ops.startswith("pc")
        if mn.startswith(("udiv", "sdiv")):
            return 8, False
        if mn.startswith(("mla", "mls")):
            return 2, False
        if mn.startswith(("bl", "bx", "cbz", "cbnz", "tbb", "tbh")) or mn.split(".")[0] in (
                "b", "beq", "bne", "bhs", "bcs", "blo", "bcc", "bmi", "bpl", "bvs", "bvc",
                "bhi", "bls", "bge", "blt", "bgt", "ble"):
            return 1, True
        return 1, False

    def _hook(self, uc, addr, size, _user):
        prev = self.prev
        if prev is not None and prev[2] and addr != prev[0] + prev[1]:
            self.cycles += 2                    # the refill of a taken branch
        entry = self.cache.get(addr)
        if entry is None:
            ins = next(self.md.disasm(bytes(uc.mem_read(addr, size)), addr))
            entry = self.cache[addr] = self._price(ins.mnemonic, ins.op_str)
        self.insns += 1
        self.cycles += entry[0]
        self.prev = (addr, size, entry[1])

    def call(self, name, *args):
        """Call a function per AAPCS (up to 4 register args + stack args)."""
        regs = (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_PC)
        sp = STACK_TOP
        extra = args[4:]
        if extra:
            sp -= 4 * len(extra)
            sp &= ~7
            self.uc.mem_write(sp, b"".join(struct.pack("<I", a & 0xFFFFFFFF) for a in extra))
        for reg, val in zip(regs, args[:4]):
            self.uc.reg_write(reg, val & 0xFFFFFFFF)
        self.uc.reg_write(UC_ARM_REG_SP, sp)
        self.uc.reg_write(UC_ARM_REG_LR, RETURN_ADDR | 1)
        before = self.cycles
        self.prev = None
        try:
            self.uc.emu_start(self.sym[name] | 1, RETURN_ADDR)
        except UcError as exc:
            raise SystemExit(f"FATAL: emulating {name}: {exc} at pc="
                             f"{self.uc.reg_read(UC_ARM_REG_PC):#x}") from exc
        return self.cycles - before, self.uc.reg_read(UC_ARM_REG_R0)


class Noise:
    def __init__(self):
        self.state = 12345

    def block(self, quiet=False):
        out = bytearray()
        for _ in range(2 * BLOCK):
            self.state = (self.state * 1664525 + 1013904223) & 0xFFFFFFFF
            v = (self.state >> 16) & 0xFFFF
            v = v - 65536 if v & 0x8000 else v
            v >>= 5 if quiet else 2                # about -30 or -12 dBFS
            out += struct.pack("<i", v * 256)
        return bytes(out)


def run_scenario(m4, plan):
    """plan: list of (mask, macro bytes, rate) per block. Returns per-block
    cycles of st_fx_process_block and of st_fx_prepare, and -- into m4.vis --
    of st_fx_visual, the once-a-block read the LEDs are drawn from (st70)."""
    noise = Noise()
    m4.uc.mem_write(FX_ADDR, b"\0" * 0xC400)
    m4.uc.mem_write(VIS_ADDR, b"\0" * 16)
    proc, prep = [], []
    m4.vis = []
    for mask, macro, rate in plan:
        m4.uc.mem_write(MACRO_ADDR, macro)
        m4.uc.mem_write(IO_ADDR, noise.block())
        c, _ = m4.call("st_fx_prepare", FX_ADDR, FPB, rate, mask, MACRO_ADDR)
        prep.append(c)
        c, _ = m4.call("st_fx_process_block", FX_ADDR, IO_ADDR, BLOCK)
        proc.append(c)
        if "st_fx_visual" in m4.sym:
            c, _ = m4.call("st_fx_visual", FX_ADDR, VIS_ADDR)
            m4.vis.append(c)
    return proc, prep


def steady(m4, mask, macro=DEFAULT_MACRO, warm=44, measure=6):
    proc, _prep = run_scenario(m4, [(mask, macro, RATE_ONE)] * (warm + measure))
    return sum(proc[warm:]) / (measure * BLOCK)


def main():
    args = sys.argv[1:]
    if not args:
        print(__doc__)
        return 2
    elf = args[0]
    budget_path = args[args.index("--budget") + 1] if "--budget" in args else None
    report_path = args[args.index("--report") + 1] if "--report" in args else None

    m4 = M4(elf)
    hard = bytes([10, 10, 20, 7])             # distortion at its hardest position
    results = {}
    results["filter"] = steady(m4, FILTER)
    results["echo"] = steady(m4, ECHO)
    results["dirt"] = steady(m4, DIRT)
    results["dirt_hardest"] = steady(m4, DIRT, hard)
    results["stutter"] = steady(m4, STUTTER)
    results["dirt_echo"] = steady(m4, DIRT | ECHO)
    results["all_four"] = steady(m4, FILTER | ECHO | DIRT | STUTTER)
    results["all_four_dirt_hardest"] = steady(m4, FILTER | ECHO | DIRT | STUTTER, hard)

    # THE WORST BLOCK. Deadlines are missed by a block, not by an average:
    # everything pressed at once (four engage ramps), then every parameter
    # stepped on every block (three glides, the echo tap crossfading), a
    # pitch change, and the release (four ramps down, the echo's tail).
    plan = [(0, DEFAULT_MACRO, RATE_ONE)] * 2
    plan += [(15, DEFAULT_MACRO, RATE_ONE)] * 40
    for i in range(40):
        plan.append((15, bytes([(i * 3) % 21, (i * 7) % 21, 9 + (i * 5) % 12, (i * 2) % 21]),
                     RATE_ONE if i < 20 else 82570))
    plan += [(0, hard, RATE_ONE)] * 8
    proc, prep = run_scenario(m4, plan)
    results["worst_block"] = max(proc) / BLOCK
    results["worst_prepare_per_frame"] = max(prep) / BLOCK
    # st70: the lights. One call per BLOCK, so this is its worst call spread
    # over the block's 256 frames -- and the whole of what the audio thread
    # pays for audio-reactive LEDs.
    if not m4.vis:
        raise SystemExit("FATAL: the image has no st_fx_visual symbol")
    results["worst_visual_per_frame"] = max(m4.vis) / BLOCK
    results["worst_visual_call"] = float(max(m4.vis))

    budget = json.load(open(budget_path, encoding="utf-8"))["cycles_per_frame"] if budget_path else {}

    lines = ["# FX rack: Cortex-M4 cycle model, on the linked image", "",
             f"Image: `{elf}`. 1333.3 cycles per output frame is the whole core.", "",
             "| Scenario | cycles / frame | of the core | budget |",
             "|---|---:|---:|---:|"]
    names = [("filter", "filter, held"), ("echo", "echo, held"), ("dirt", "distortion, default"),
             ("dirt_hardest", "distortion, hardest"), ("stutter", "stutter, repeating"),
             ("dirt_echo", "distortion + echo"), ("all_four", "all four"),
             ("all_four_dirt_hardest", "all four, distortion hardest"),
             ("worst_block", "worst single block (ramps, glides, retime)"),
             ("worst_prepare_per_frame", "st_fx_prepare, worst block, per frame"),
             ("worst_visual_per_frame", "st_fx_visual (LED state), worst block, per frame"),
             ("worst_visual_call", "st_fx_visual, worst call, cycles per BLOCK")]
    over = []
    for key, label in names:
        val = results[key]
        lim = budget.get(key)
        mark = ""
        if lim is not None and val > lim:
            over.append((label, val, lim))
            mark = " **OVER**"
        if key == "worst_visual_call":
            lines.append(f"| {label} | {val:.0f} | - | {lim if lim is not None else '-'}{mark} |")
            continue
        lines.append(f"| {label} | {val:.2f} | {100.0 * val / CYCLES_PER_FRAME:.2f} % | "
                     f"{lim if lim is not None else '-'}{mark} |")
    lines += ["",
              "A cycle MODEL of the firmware's own code: instruction counts priced from the "
              "Cortex-M4 TRM. It is not a measurement on the device, it excludes the rest of "
              "the audio block, and it cannot say whether the total fits beside the streamer.",
              ""]
    if over:
        lines.append(f"**{len(over)} scenario(s) over budget.**")
    elif budget:
        lines.append("FX M4 COST WITHIN BUDGET")
    text = "\n".join(lines)
    print(text)
    print("FXCOST " + " ".join(f"{k}={results[k]:.2f}" if "visual_per" in k else
                               f"{k}={results[k]:.1f}" for k, _ in names))
    if report_path:
        with open(report_path, "w", encoding="utf-8") as fh:
            fh.write(text + "\n")
    return 1 if over else 0


if __name__ == "__main__":
    sys.exit(main())
