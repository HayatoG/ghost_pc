#!/usr/bin/env python3
"""Oraculo da metade alta dos registradores de 128 bits: instrucoes comuns nao a alteram no R5900.

Compara os 128 bits do destino, C++ levantado x PCSX2 interpretador. NAO COBERTO: cargas, ligacao de
saltos, CFC2/MFC0 e as instrucoes MMI (estas em test_ee_mmi.py). Saida 0 = igual, 1 = divergiu, 2 = SKIP.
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
from test_ee_integer import ROOT, build, defined, instructions, sext  # noqa: E402

load_oracle = pcsx2_oracle.run
STRIDE_IN, STRIDE_OUT = 48, 16


def cases() -> list[tuple[str, int, str]]:
    # ADD/SUB/ADDI ficam de fora (estouro e U5); MULT/DIV nao escrevem registrador geral aqui
    out = [c for c in instructions() if c[0].split()[0] not in ("add", "sub", "addi", "mult", "multu", "div", "divu")]
    rd = 6
    out += [("mfhi", (rd << 11) | 0x10, "d"), ("mflo", (rd << 11) | 0x12, "d"),
            ("mfhi1", 0x70000010 | (rd << 11), "d"), ("mflo1", 0x70000012 | (rd << 11), "d"),
            ("mfsa", (rd << 11) | 0x28, "d"), ("mfc1", 0x44000000 | (rd << 16), "d"),
            ("cfc1", 0x44400000 | (rd << 16) | (31 << 11), "d")]
    return out


def vectors(kind: str, seed: int) -> list[tuple[int, int, int, int, int, int]]:
    """rs, rt, rd (baixo, alto); um terco com rt = 0 para MOVZ/MOVN."""
    rng = random.Random(seed)  # semente fixa
    rows = []
    for number in range(30):
        low = [rng.getrandbits(64) for _ in range(3)]
        if number % 3 == 0:
            low[1] = 0
        if kind == "w":
            low = [sext(v, 32) for v in low]
        rows.append(tuple(x for v in low for x in (v, rng.getrandbits(64))))
    return rows


def upper_program(groups: list[tuple[int, int]]) -> list[int]:
    li, i = pcsx2_oracle._li, pcsx2_oracle._i
    s0, s1, s2 = 16, 17, 18
    code = li(s0, pcsx2_oracle.INPUT) + li(s1, pcsx2_oracle.OUTPUT)
    code += [0x11, 0x13, 0x70000011, 0x70000013, 0x29,     # mthi/mtlo/mthi1/mtlo1/mtsa $0
             0x44800000, 0x44C0F800, 0x48C00800, 0]        # mtc1 $0,f0; ctc1 $0,fcr31; ctc2 $0,vi1
    for word, count in groups:
        code += li(s2, count)
        loop = len(code)
        code += [i(0x1E, s0, 4, 0), i(0x1E, s0, 5, 16), i(0x1E, s0, 6, 32), word, i(0x1F, s1, 6, 0),
                 i(0x09, s0, s0, STRIDE_IN), i(0x09, s1, s1, STRIDE_OUT), i(0x09, s2, s2, -1)]
        code += [i(0x05, s2, 0, loop - (len(code) + 1)), 0]
    return code + pcsx2_oracle._epilogue()


def main() -> int:
    if not pcsx2_oracle.available():
        print("SKIP: defina GHOST_PCSX2 e GHOST_BIOS")
        return 2
    selected = cases()
    runner = build([word for _, word, _ in selected], "ee_upper_run")
    rows = [(index, row) for index, (_, _, kind) in enumerate(selected) for row in vectors(kind, index)]
    stdin = "".join(f"{index} " + " ".join(f"{v:x}" for v in row) + "\n" for index, row in rows)
    done = subprocess.run([str(runner)], input=stdin, capture_output=True, text=True, check=True, timeout=600)
    got = [tuple(int(x, 16) for x in line.split()) for line in done.stdout.splitlines()]
    groups = [(word, len(vectors(kind, index))) for index, (_, word, kind) in enumerate(selected)]
    inputs = b"".join(struct.pack("<6Q", *row) for _, row in rows)
    expected = struct.iter_unpack("<2Q", load_oracle(ROOT, groups, inputs, build_program=upper_program,
                                                     out_stride=STRIDE_OUT))
    report: dict[str, dict] = {}
    for (index, row), actual, wanted in zip(rows, got, expected, strict=True):
        if actual != wanted:
            entry = report.setdefault(selected[index][0], {"count": 0, "first": {
                "in_rs_rt_rd": [f"{v:x}" for v in row], "lifted": [f"{v:x}" for v in actual],
                "oracle": [f"{v:x}" for v in wanted]}})
            entry["count"] += 1
    (ROOT / "logs/differential_ee_upper.json").write_text(json.dumps(
        {"oracle": "PCSX2 interpretador", "encodings": len(selected), "vectors": len(rows),
         "divergent": report}, indent=2), encoding="utf-8")
    print(f"codificacoes={len(selected)} vetores={len(rows)} instrucoes divergentes={len(report)}")
    print({name: entry["count"] for name, entry in report.items()})
    return 1 if report else 0


if __name__ == "__main__":
    sys.exit(main())
