#!/usr/bin/env python3
"""Oraculo de loads/stores do EE: C++ levantado x PCSX2 interpretador.

Compara os 64 bits baixos do destino e a janela de 16 bytes (SQ grava a metade alta zerada). NAO COBERTO: parte
alta de 128 bits, LQC2/SQC2 (usam o mesmo acesso de LQ/SQ), demais COP1/COP2, enderecos especiais. O PCSX2 e' um emulador, nao o hardware. Saida 0/1/2 como os demais.
"""
from __future__ import annotations

import json
import random
import struct
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import pcsx2_oracle  # noqa: E402
from test_ee_integer import M64, ROOT, build, immediate  # noqa: E402

load_oracle = pcsx2_oracle.run
# nome: (opcode, alinhamento, e' store)
OPS = {"lb": (0x20, 1, False), "lh": (0x21, 2, False), "lwl": (0x22, 1, False), "lw": (0x23, 4, False),
       "lbu": (0x24, 1, False), "lhu": (0x25, 2, False), "lwr": (0x26, 1, False), "lwu": (0x27, 4, False),
       "ld": (0x37, 8, False), "ldl": (0x1A, 1, False), "ldr": (0x1B, 1, False), "sb": (0x28, 1, True),
       "sh": (0x29, 2, True), "swl": (0x2A, 1, True), "sw": (0x2B, 4, True), "swr": (0x2E, 1, True),
       "sd": (0x3F, 8, True), "sdl": (0x2C, 1, True), "sdr": (0x2D, 1, True),
       # 128 bits: o endereco desalinhado vai a todos os deslocamentos (o EE ignora os 4 bits baixos)
       "lq": (0x1E, 1, False), "sq": (0x1F, 1, True)}


def instructions() -> list[tuple[str, int]]:
    out = []
    for name, (opcode, align, store) in OPS.items():
        for offset in range(-8, 8):  # base no meio da janela: o deslocamento 7 ainda cai dentro dela
            if offset % align == 0:
                out.append((f"{name} {offset}", immediate(opcode, offset, rs=4, rt=5 if store else 6)))
    return out


def main() -> int:
    if not pcsx2_oracle.available():
        print("SKIP: defina GHOST_PCSX2 e GHOST_BIOS")
        return 2
    cases = instructions()
    runner = build([word for _, word in cases], "ee_mem_run")
    rng = random.Random(2)  # semente fixa
    patterns = [bytes(16), bytes([0xFF]) * 16, bytes(range(16)), bytes(range(0x80, 0x90)), bytes([0x7F, 0x80] * 8)]
    patterns += [rng.randbytes(16) for _ in range(20)]
    rows = [(index, rng.getrandbits(64) & M64, rng.getrandbits(64), window)
            for index in range(len(cases)) for window in patterns]
    # ee_mem_run: "caso base rt rd janela"; a base e' o meio da janela do executor (0x2008)
    stdin = "".join(f"{i} 2008 {rt:x} {rd:x} {w.hex()}\n" for i, rt, rd, w in rows)
    done = subprocess.run([str(runner)], input=stdin, capture_output=True, text=True, check=True, timeout=600)
    got = [(int(r, 16), bytes.fromhex(w)) for r, w in (line.split() for line in done.stdout.splitlines())]

    groups = [(word, len(patterns)) for _, word in cases]
    inputs = b"".join(struct.pack("<2Q", rt, rd) + window for _, rt, rd, window in rows)
    out = load_oracle(ROOT, groups, inputs, build_program=pcsx2_oracle.memory_program)
    expected = [(struct.unpack_from("<Q", out, i)[0], out[i + 8:i + 24]) for i in range(0, len(out), 24)]
    divergences: dict[str, dict] = {}
    for (index, rt, rd, window), actual, wanted in zip(rows, got, expected, strict=True):
        if actual != wanted:
            name = cases[index][0]
            entry = divergences.setdefault(name, {"count": 0, "first": {
                "rt": f"{rt:x}", "rd": f"{rd:x}", "window": window.hex(),
                "lifted": [f"{actual[0]:x}", actual[1].hex()], "oracle": [f"{wanted[0]:x}", wanted[1].hex()]}})
            entry["count"] += 1
    report = {"oracle": "PCSX2 interpretador", "encodings": len(cases), "vectors": len(rows),
              "not_covered": ["parte alta de 128 bits", "cop1/cop2", "enderecos especiais"],
              "divergent_vectors": sum(e["count"] for e in divergences.values()), "divergences": divergences}
    (ROOT / "logs/differential_ee_pcsx2_memory.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report, indent=2)[:5000])
    return 1 if divergences else 2


if __name__ == "__main__":
    sys.exit(main())
