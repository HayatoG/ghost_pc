#!/usr/bin/env python3
"""Oraculo diferencial de loads/stores de ate 32 bits do EE: C++ levantado x Unicorn MIPS32.

Compara o registrador de destino e a janela inteira de 16 bytes. Enderecos alinhados para LH/LW/SH/SW;
todos os deslocamentos para LWL/LWR/SWL/SWR. NAO COBERTO: LD/SD/LQ/SQ/LDL/LDR/SDL/SDR, COP1/COP2,
enderecos especiais (scratchpad, MMIO) e parte alta de 64 bits fora da extensao de sinal. Saida como em
test_ee_integer.py: 0 completo, 1 divergencia, 2 com lacunas.
"""
from __future__ import annotations

import json
import random
import subprocess
import sys
from pathlib import Path

from unicorn import UC_ARCH_MIPS, UC_MODE_LITTLE_ENDIAN, UC_MODE_MIPS32, Uc
from unicorn import mips_const as mips

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_ee_integer import ROOT, build, immediate, sext  # noqa: E402

WINDOW = 0x2000
BASE = WINDOW + 8
# nome: (opcode, alinhamento do endereco, e' store)
OPS = {"lb": (0x20, 1, False), "lh": (0x21, 2, False), "lwl": (0x22, 1, False), "lw": (0x23, 4, False),
       "lbu": (0x24, 1, False), "lhu": (0x25, 2, False), "lwr": (0x26, 1, False), "sb": (0x28, 1, True),
       "sh": (0x29, 2, True), "swl": (0x2A, 1, True), "sw": (0x2B, 4, True), "swr": (0x2E, 1, True)}


def instructions() -> list[tuple[str, int]]:
    out = []
    for name, (opcode, align, store) in OPS.items():
        for offset in range(-8, 5):
            if offset % align == 0:
                out.append((f"{name} {offset}", immediate(opcode, offset, rs=4, rt=5 if store else 6)))
    return out


def load_oracle():
    uc = Uc(UC_ARCH_MIPS, UC_MODE_MIPS32 | UC_MODE_LITTLE_ENDIAN)
    code = 0x100000
    uc.mem_map(code, 0x10000)
    uc.mem_map(WINDOW, 0x1000)
    slots: dict[int, int] = {}

    def run(word: int, rs: int, rt: int, rd: int, window: bytes) -> tuple[int, bytes]:
        address = slots.get(word)
        if address is None:
            address = slots[word] = code + 8 * len(slots)
            uc.mem_write(address, word.to_bytes(4, "little") + bytes(4))
        uc.mem_write(WINDOW, window)
        for register, value in ((mips.UC_MIPS_REG_4, rs), (mips.UC_MIPS_REG_5, rt), (mips.UC_MIPS_REG_6, rd)):
            uc.reg_write(register, value & 0xFFFFFFFF)
        uc.emu_start(address, address + 4, count=1)
        return sext(uc.reg_read(mips.UC_MIPS_REG_6), 32), bytes(uc.mem_read(WINDOW, 16))

    return run


def main() -> int:
    cases = instructions()
    runner = build([word for _, word in cases], "ee_mem_run")
    rng = random.Random(1)  # semente fixa
    patterns = [bytes(16), bytes([0xFF]) * 16, bytes(range(16)), bytes(range(0x80, 0x90)), bytes([0x7F, 0x80] * 8)]
    patterns += [rng.randbytes(16) for _ in range(40)]
    rows = []
    for index in range(len(cases)):
        for window in patterns:
            rows.append((index, BASE, sext(rng.getrandbits(32), 32), sext(rng.getrandbits(32), 32), window))
    stdin = "".join(f"{i} {a:x} {b:x} {d:x} {w.hex()}\n" for i, a, b, d, w in rows)
    done = subprocess.run([str(runner)], input=stdin, capture_output=True, text=True, check=True, timeout=600)
    got = [(int(r, 16), bytes.fromhex(w)) for r, w in (line.split() for line in done.stdout.splitlines())]
    if len(got) != len(rows):
        raise RuntimeError(f"{len(got)} resultados para {len(rows)} vetores")

    reference = load_oracle()
    divergences: dict[str, dict] = {}
    for (index, rs, rt, rd, window), actual in zip(rows, got):
        name, word = cases[index]
        expected = reference(word, rs, rt, rd, window)
        if actual != expected:
            entry = divergences.setdefault(name, {"count": 0, "first": {
                "rt": f"{rt:x}", "rd": f"{rd:x}", "window": window.hex(),
                "lifted": [f"{actual[0]:x}", actual[1].hex()], "oracle": [f"{expected[0]:x}", expected[1].hex()]}})
            entry["count"] += 1
    report = {"oracle": "unicorn 2.1.2 MIPS32", "encodings": len(cases), "vectors": len(rows),
              "not_covered": ["ld/sd/lq/sq/ldl/ldr/sdl/sdr", "cop1/cop2", "enderecos especiais"],
              "divergent_vectors": sum(e["count"] for e in divergences.values()), "divergences": divergences}
    (ROOT / "logs/differential_ee_memory.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report, indent=2)[:3000])
    return 1 if divergences else 2


if __name__ == "__main__":
    sys.exit(main())
