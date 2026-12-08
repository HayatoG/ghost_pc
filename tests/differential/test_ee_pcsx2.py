#!/usr/bin/env python3
"""Oraculo da ULA inteira do EE em 64 bits: C++ levantado x PCSX2 interpretador (ver pcsx2_oracle.py).

Inclui o que o MIPS padrao nao define mas o R5900 sim (divisao por zero, INT_MIN/-1). O PCSX2 e' um
emulador, nao o hardware: concordancia aqui nao prova paridade com um PS2. NAO COBERTO: estouro de
ADD/SUB/ADDI, SUB com rt = INT_MIN, MULT com rd, *1, parte alta de 128 bits, desvios, FPU, MMI, VU. Saida 0/1/2 como os demais.
"""
from __future__ import annotations

import hashlib
import json
import os
import random
import struct
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import pcsx2_oracle  # noqa: E402
from test_ee_integer import M64, ROOT, build, defined, instructions, sext  # noqa: E402

load_oracle = pcsx2_oracle.run


def vectors(kind: str, seed: int) -> list[tuple[int, int]]:
    edges = [0, 1, 2, 31, 32, 63, 64, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0x100000000,
             0x7FFFFFFFFFFFFFFF, 0x8000000000000000, M64]
    rng = random.Random(seed)  # semente fixa
    pairs = [(a, b) for a in edges for b in edges]
    pairs += [(rng.getrandbits(64), rng.getrandbits(64)) for _ in range(120)]
    if kind == "w":  # operacoes de 32 bits exigem entradas estendidas em sinal
        pairs = [(sext(a, 32), sext(b, 32)) for a, b in pairs]
    return sorted(set(pairs))


def overflows(name: str, word: int, rs: int, rt: int) -> bool:
    # U5: o PCSX2 2.8.2 para em SUB com rt = INT_MIN mesmo sem estouro matematico (0x80000000 - 0x80000000);
    # sem hardware para desempatar, o operando fica fora deste oraculo.
    if name == "sub" and rt & 0xFFFFFFFF == 0x80000000:
        return True
    return name.split()[0] in ("add", "sub", "addi") and not defined(name, word, rs, rt)


def main() -> int:
    if not pcsx2_oracle.available():
        print("SKIP: defina GHOST_PCSX2 e GHOST_BIOS")
        return 2
    cases = instructions()
    runner = build([word for _, word, _ in cases])
    rows, groups = [], []
    for index, (name, word, kind) in enumerate(cases):
        mine = [(index, rs, rt, 0x1111, 0x2222, 0x3333) for rs, rt in vectors(kind, index)
                if not overflows(name, word, rs, rt)]
        rows += mine
        groups.append((word, len(mine)))
    stdin = "".join(f"{i} {a:x} {b:x} {d:x} {h:x} {l:x}\n" for i, a, b, d, h, l in rows)
    done = subprocess.run([str(runner)], input=stdin, capture_output=True, text=True, check=True, timeout=600)
    got = [tuple(int(x, 16) for x in line.split()) for line in done.stdout.splitlines()]
    if len(got) != len(rows):
        raise RuntimeError(f"{len(got)} resultados para {len(rows)} vetores")

    inputs = b"".join(struct.pack("<5Q", *row[1:]) for row in rows)
    expected = list(struct.iter_unpack("<3Q", load_oracle(ROOT, groups, inputs)))
    divergences: dict[str, dict] = {}
    for (index, rs, rt, *_), actual, wanted in zip(rows, got, expected, strict=True):
        if actual != wanted:
            name, word, _ = cases[index]
            entry = divergences.setdefault(name, {"count": 0, "first": {
                "word": f"{word:08x}", "rs": f"{rs:x}", "rt": f"{rt:x}",
                "lifted_rd_hi_lo": [f"{v:x}" for v in actual], "oracle_rd_hi_lo": [f"{v:x}" for v in wanted]}})
            entry["count"] += 1
    emulator = Path(os.environ["GHOST_PCSX2"]) / "pcsx2-qt.exe"
    report = {"oracle": "PCSX2 interpretador", "pcsx2_sha256": hashlib.sha256(emulator.read_bytes()).hexdigest(),
              "encodings": len(cases), "vectors": len(rows),
              "divergent_vectors": sum(e["count"] for e in divergences.values()), "divergences": divergences}
    (ROOT / "logs/differential_ee_pcsx2.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report, indent=2)[:6000])
    return 1 if divergences else 2


if __name__ == "__main__":
    sys.exit(main())
