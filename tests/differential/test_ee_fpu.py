#!/usr/bin/env python3
"""Oraculo da FPU (COP1) do EE: C++ levantado x PCSX2 interpretador.

Divergencias sao separadas em duas classes: "normal" (operandos e resultado esperado normais ou zero, sem
saturacao) e "special" (denormais, expoente 255, saturacao). Na segunda o PCSX2 e' referencia fraca: ele
satura expoente 255. O bit de condicao conta como resultado; os demais bits do FCR31 sao contados a parte.
`trunc` como argumento roda o C++ levantado com arredondamento para zero (experimento, nao e' o runtime).
NAO COBERTO: LWC1/SWC1/MTC1/MFC1/CTC1/CFC1 isolados e desvios BC1. Saida 0/1/2 como os demais.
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
from test_ee_integer import ROOT, build  # noqa: E402

load_oracle = pcsx2_oracle.run
C_BIT = 0x800000
BINARY = {"add": 0x00, "sub": 0x01, "mul": 0x02, "div": 0x03, "rsqrt": 0x16, "adda": 0x18, "suba": 0x19,
          "mula": 0x1A, "madd": 0x1C, "msub": 0x1D, "madda": 0x1E, "msuba": 0x1F, "max": 0x28, "min": 0x29,
          "c.f": 0x30, "c.eq": 0x32, "c.lt": 0x34, "c.le": 0x36}
NO_DEST = {"adda", "suba", "mula", "madda", "msuba", "c.f", "c.eq", "c.lt", "c.le"}
UNARY_FS = {"abs": 0x05, "mov": 0x06, "neg": 0x07, "cvt.w": 0x24}


def instructions() -> list[tuple[str, int]]:
    word = pcsx2_oracle._fpu_s
    out = [(name, word(funct, 2, 1, 0 if name in NO_DEST else 3)) for name, funct in BINARY.items()]
    out += [(name, word(funct, 0, 1, 3)) for name, funct in UNARY_FS.items()]
    out.append(("sqrt", word(0x04, 2, 0, 3)))  # no R5900 o operando de SQRT.S e' ft
    out.append(("cvt.s.w", (0x11 << 26) | (0x14 << 21) | (1 << 11) | (3 << 6) | 0x20))
    return out


def special(bits: int) -> bool:
    exponent = bits >> 23 & 0xFF
    return exponent == 0xFF or (exponent == 0 and bits & 0x7FFFFF != 0) or bits & 0x7FFFFFFF == 0x7F7FFFFF


def vectors(seed: int) -> list[tuple[int, ...]]:
    edges = [0, 0x80000000, 0x3F800000, 0xBF800000, 0x40000000, 0x3F000000, 0x40490FDB, 0x3DCCCCCD,
             0x00800000, 0x7F000000, 0x7F7FFFFF, 0x7F800000, 0x7FFFFFFF, 0x00000001, 0xCF000000, 0x4F000000]
    rng = random.Random(seed)  # semente fixa

    def moderate() -> int:
        return rng.getrandbits(1) << 31 | rng.randrange(100, 155) << 23 | rng.getrandbits(23)

    pairs = [(a, b) for a in edges for b in edges]
    pairs += [(moderate(), moderate()) for _ in range(300)]
    pairs += [(rng.getrandbits(32), rng.getrandbits(32)) for _ in range(100)]
    return [(a, b, moderate(), moderate(), rng.choice((0, C_BIT))) for a, b in pairs]


def main() -> int:
    if not pcsx2_oracle.available():
        print("SKIP: defina GHOST_PCSX2 e GHOST_BIOS")
        return 2
    cases = instructions()
    runner = build([word for _, word in cases], "ee_fpu_run")
    rows = [(index, *v) for index in range(len(cases)) for v in vectors(index)]
    stdin = "".join("{} {:x} {:x} {:x} {:x} {:x}\n".format(*row) for row in rows)
    done = subprocess.run([str(runner), *sys.argv[1:]], input=stdin, capture_output=True, text=True, check=True, timeout=600)
    got = [tuple(int(x, 16) for x in line.split()) for line in done.stdout.splitlines()]

    groups = [(word, len(vectors(index))) for index, (_, word) in enumerate(cases)]
    inputs = b"".join(struct.pack("<5I", *row[1:]) for row in rows)
    inputs += bytes(-len(inputs) % 8)
    out = load_oracle(ROOT, groups, inputs, build_program=pcsx2_oracle.fpu_program,
                      out_stride=pcsx2_oracle.FPU_OUT_STRIDE)
    expected = [record[:3] for record in struct.iter_unpack("<4I", out)]

    report: dict[str, dict] = {}
    for (index, fs, ft, fd, acc, fcr), (rfd, racc, rfcr), (wfd, wacc, wfcr) in zip(rows, got, expected, strict=True):
        name = cases[index][0]
        if racc & 0x7F800000 == 0:
            racc = 0  # a leitura por MADD.S nao preserva um ACC sem expoente
        operands = () if name == "cvt.s.w" else (fs, ft, acc)
        kind = "special" if any(map(special, operands + (wfd, wacc))) else "normal"
        entry = report.setdefault(name, {"normal": 0, "normal_1ulp": 0, "special": 0, "flags_only": 0})
        if (rfd, racc, rfcr & C_BIT) != (wfd, wacc, wfcr & C_BIT):
            entry[kind] += 1
            if kind == "normal" and (rfcr & C_BIT) == (wfcr & C_BIT) and abs(rfd - wfd) <= 1 and abs(racc - wacc) <= 1:
                entry["normal_1ulp"] += 1
            entry.setdefault("first_" + kind, {
                "fs": f"{fs:08x}", "ft": f"{ft:08x}", "acc": f"{acc:08x}",
                "lifted_fd_acc_c": [f"{rfd:08x}", f"{racc:08x}", bool(rfcr & C_BIT)],
                "oracle_fd_acc_c": [f"{wfd:08x}", f"{wacc:08x}", bool(wfcr & C_BIT)]})
        elif rfcr != wfcr:
            entry["flags_only"] += 1
    totals = {key: sum(e[key] for e in report.values()) for key in ("normal", "normal_1ulp", "special", "flags_only")}
    full = {"oracle": "PCSX2 interpretador", "encodings": len(cases), "vectors": len(rows), "totals": totals,
            "by_instruction": report}
    (ROOT / f"logs/differential_ee_fpu{'_trunc' if sys.argv[1:] else ''}.json").write_text(json.dumps(full, indent=2), encoding="utf-8")
    print(f"encodings={len(cases)} vetores={len(rows)} totais={totals}")
    for name, e in report.items():
        print(name, {k: v for k, v in e.items() if not k.startswith("first")}, e.get("first_normal", ""))
    return 1 if totals["normal"] or totals["special"] else 2


if __name__ == "__main__":
    sys.exit(main())
