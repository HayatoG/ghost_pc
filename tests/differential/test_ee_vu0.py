#!/usr/bin/env python3
"""Oraculo do VU0 em modo macro (COP2): C++ levantado x PCSX2 interpretador.

Mesmas classes da FPU: "normal" (operandos e resultado esperado normais ou zero, sem saturacao) e "special".
Compara vf destino, ACC, Q e flags de clip; nas operacoes FMAC compara tambem MAC e status (Z S U O e sticky).
NAO COBERTO: inteiros VI, transferencias (inclusive CTC2/CFC2 do R), LQI/SQI, VCALLMS. Saida 0/1/2 como os demais.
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
from test_ee_fpu import special  # noqa: E402
from test_ee_integer import ROOT, build  # noqa: E402

load_oracle = pcsx2_oracle.run
XYZW, XYZ = 0xF, 0xE
UPPER = {"vadd": 0x28, "vmadd": 0x29, "vmul": 0x2A, "vmax": 0x2B, "vsub": 0x2C, "vmsub": 0x2D, "vmini": 0x2F,
         "vmulq": 0x1C, "vmaxi": 0x1D, "vmuli": 0x1E, "vminii": 0x1F, "vaddq": 0x20, "vmaddq": 0x21,
         "vaddi": 0x22, "vmaddi": 0x23, "vsubq": 0x24, "vmsubq": 0x25, "vsubi": 0x26, "vmsubi": 0x27}
BROADCAST = {"vadd": 0x00, "vsub": 0x04, "vmadd": 0x08, "vmsub": 0x0C, "vmax": 0x10, "vmini": 0x14,
             "vmul": 0x18}
ACC_BROADCAST = {"vadda": 0x00, "vsuba": 0x04, "vmadda": 0x08, "vmsuba": 0x0C, "vmula": 0x18}
ACC_OTHER = {"vmulaq": 0x1C, "vmulai": 0x1E, "vaddaq": 0x20, "vmaddaq": 0x21, "vaddai": 0x22,
             "vmaddai": 0x23, "vsubaq": 0x24, "vmsubaq": 0x25, "vsubai": 0x26, "vmsubai": 0x27,
             "vadda": 0x28, "vmadda": 0x29, "vmula": 0x2A, "vsuba": 0x2C, "vmsuba": 0x2D}
UNARY = {"vitof0": 0x10, "vitof4": 0x11, "vitof12": 0x12, "vitof15": 0x13, "vftoi0": 0x14, "vftoi4": 0x15,
         "vftoi12": 0x16, "vftoi15": 0x17, "vabs": 0x1D, "vmove": 0x30, "vmr32": 0x31}


def instructions() -> list[tuple[str, int]]:
    upper, extended = pcsx2_oracle.vu_upper, pcsx2_oracle.vu_special
    out = [(name, upper(funct, XYZW, 2, 1, 3)) for name, funct in UPPER.items()]
    out += [(f"{name}{'xyzw'[bc]}", upper(base + bc, XYZW, 2, 1, 3))
            for name, base in BROADCAST.items() for bc in range(4)]
    out += [(f"{name}{'xyzw'[bc]}", extended(base + bc, XYZW, 2, 1))
            for name, base in ACC_BROADCAST.items() for bc in range(4)]
    out += [(name, extended(index, XYZW, 2, 1)) for name, index in ACC_OTHER.items()]
    out += [(name, extended(index, XYZW, 3, 1)) for name, index in UNARY.items()]  # destino no campo ft
    out += [("vopmsub", upper(0x2E, XYZ, 2, 1, 3)), ("vopmula", extended(0x2E, XYZ, 2, 1)),
            ("vclip", extended(0x1F, XYZ, 2, 1))]
    # mascaras parciais de destino
    out += [(f"vadd.{mask:x}", upper(0x28, mask, 2, 1, 3)) for mask in (0x8, 0x5, 0x2, 0x1)]
    out += [(f"vmove.{mask:x}", extended(0x30, mask, 3, 1)) for mask in (0x8, 0x5, 0x2, 0x1)]
    # divisao: o campo dest escolhe os componentes (fsf nos bits baixos, ftf nos altos)
    for fields in (0x0, 0x6, 0xF):
        out += [(f"vdiv.{fields:x}", extended(0x38, fields, 2, 1)), (f"vrsqrt.{fields:x}", extended(0x3A, fields, 2, 1))]
    out += [(f"vsqrt.{ftf}", extended(0x39, ftf << 2, 2, 0)) for ftf in range(4)]
    # destino vf0: so' flags; o registrador constante nao pode mudar
    out += [("vsub>vf0", upper(0x2C, XYZW, 2, 1, 0)), ("vsubx>vf0", upper(0x04, XYZW, 2, 1, 0)),
            ("vadd.c>vf0", upper(0x28, 0xC, 2, 1, 0)), ("vmove>vf0", extended(0x30, XYZW, 0, 1))]
    # gerador aleatorio: o registrador R passa de um caso ao seguinte nos dois lados, nesta ordem
    out += [("vrinit", extended(0x42, 0, 0, 1)), ("vrnext", extended(0x40, XYZW, 3, 0)),
            ("vrxor", extended(0x43, 2, 0, 1)), ("vrget", extended(0x41, XYZW, 3, 0)),
            ("vrnext.5", extended(0x40, 0x5, 3, 0)), ("vrnext>vf0", extended(0x40, XYZW, 0, 0)),
            ("vrget.b", extended(0x41, XYZW, 3, 0))]
    return out


def is_fmac(word: int) -> bool:
    """Operacoes que escrevem as flags MAC, segundo o manual da VU (decodificadas aqui, a parte do C++)."""
    funct = word & 0x3F
    if funct >= 0x3C:
        funct = ((word >> 6) & 0x1F) << 2 | (word & 3)
    return funct <= 0x0F or 0x18 <= funct <= 0x1C or funct == 0x1E or 0x20 <= funct <= 0x2A or 0x2C <= funct <= 0x2E


def vectors(seed: int) -> list[list[int]]:
    """18 palavras: vf1, vf2, vf3, ACC, q, i."""
    edges = [0, 0x80000000, 0x3F800000, 0xBF800000, 0x40000000, 0x40490FDB, 0x3DCCCCCD, 0x00800000,
             0x7F000000, 0x7F7FFFFF, 0x7F800000, 0x7FFFFFFF, 0x00000001, 0x4F000000, 0xCF000000]
    rng = random.Random(seed)  # semente fixa

    def moderate() -> int:
        return rng.getrandbits(1) << 31 | rng.randrange(100, 155) << 23 | rng.getrandbits(23)

    rows = [[moderate() for _ in range(18)] for _ in range(80)]
    rows += [[rng.choice(edges) for _ in range(8)] + [moderate() for _ in range(10)] for _ in range(40)]
    return rows


def main() -> int:
    if not pcsx2_oracle.available():
        print("SKIP: defina GHOST_PCSX2 e GHOST_BIOS")
        return 2
    cases = instructions()
    runner = build([word for _, word in cases], "ee_vu0_run")
    rows = [(index, values) for index in range(len(cases)) for values in vectors(index)]
    stdin = "".join(f"{i} " + " ".join(f"{v:x}" for v in values) + "\n" for i, values in rows)
    done = subprocess.run([str(runner)], input=stdin, capture_output=True, text=True, check=True, timeout=600)
    got = [[int(x, 16) for x in line.split()] for line in done.stdout.splitlines()]

    groups = [(word, len(vectors(index))) for index, (_, word) in enumerate(cases)]
    inputs = b"".join(struct.pack("<18I8x", *values) for _, values in rows)
    out = load_oracle(ROOT, groups, inputs, build_program=pcsx2_oracle.vu_program,
                      out_stride=pcsx2_oracle.VU_OUT_STRIDE)
    expected = list(struct.iter_unpack("<12I", out))
    # VF00 e' constante na arquitetura: (0, 0, 0, 1.0)
    vf0_changed = sorted({cases[index][0] for (index, _), line in zip(rows, got, strict=True)
                          if line[12:16] != [0, 0, 0, 0x3F800000]})
    report: dict[str, dict] = {}
    for (index, values), actual, record in zip(rows, got, expected, strict=True):
        name = cases[index][0]
        vf, acc = actual[0:4], [0 if lane & 0x7F800000 == 0 else lane for lane in actual[4:8]]
        mine = vf + acc + [actual[8], actual[10]]
        wanted = list(record[0:8]) + [record[8], record[10]]
        entry = report.setdefault(name, {"normal": 0, "normal_1ulp": 0, "special": 0,
                                          "flags_normal": 0, "flags_special": 0})
        if mine != wanted:
            raw_operands = name.startswith(("vitof", "vmove", "vmr32", "vrinit", "vrnext", "vrget", "vrxor"))
            operands = [] if raw_operands else values[0:8] + values[12:18]
            raw_result = name.startswith(("vrinit", "vrnext", "vrget", "vrxor"))
            kind = "special" if not raw_result and any(map(special, operands + wanted[:9])) else "normal"
            entry[kind] += 1
            if kind == "normal" and all(abs(a - b) <= 1 for a, b in zip(mine, wanted)):
                entry["normal_1ulp"] += 1
            entry.setdefault("first_" + kind, {"in": [f"{v:08x}" for v in values],
                                               "lifted_vf_acc_q_clip": [f"{v:08x}" for v in mine],
                                               "oracle_vf_acc_q_clip": [f"{v:08x}" for v in wanted]})
        elif is_fmac(cases[index][1]) and (actual[9], actual[11] & 0x3CF) != (record[9], record[11] & 0x3CF):
            operands = values[0:8] + values[12:18]
            kind = "flags_special" if any(map(special, operands + wanted[:9])) else "flags_normal"
            entry[kind] += 1
            entry.setdefault("first_" + kind, {"in": [f"{v:08x}" for v in values], "out": [f"{v:08x}" for v in wanted],
                                               "lifted_mac_status": [f"{actual[9]:04x}", f"{actual[11]:03x}"],
                                               "oracle_mac_status": [f"{record[9]:04x}", f"{record[11]:03x}"]})
    totals = {key: sum(e[key] for e in report.values()) for key in ("normal", "normal_1ulp", "special",
                                                              "flags_normal", "flags_special")}
    full = {"oracle": "PCSX2 interpretador", "encodings": len(cases), "vectors": len(rows), "totals": totals,
            "by_instruction": report}
    (ROOT / "logs/differential_ee_vu0.json").write_text(json.dumps(full, indent=2), encoding="utf-8")
    print(f"encodings={len(cases)} vetores={len(rows)} totais={totals}")
    print("vf0 alterado por:", vf0_changed)
    print("divergem na faixa normal:", {n: (e["normal"], e["normal_1ulp"]) for n, e in report.items() if e["normal"]})
    return 1 if vf0_changed or totals["normal"] or totals["special"] or totals["flags_normal"] or totals["flags_special"] else 2


if __name__ == "__main__":
    sys.exit(main())
