#!/usr/bin/env python3
"""Q11: oraculo de fluxo de controle: funcoes levantadas pelo gerador do lifter x PCSX2 interpretador.

Cobre desvios condicionais (inclusive likely), BC1x, J para frente, lacos para tras, JR $ra e delay slots que
alteram os operandos do desvio ou o $ra.
NAO COBERTO: chamadas com ligacao (JAL, JALR, B..AL), JR indireto, BC0x/BC2x e a saida no meio de um laco
quando o escalonador pede (eeCheckpointDue). Saida 0 = sem divergencia, 1 = divergiu, 2 = SKIP.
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
from test_ee_integer import OUT, ROOT, build  # noqa: E402

load_oracle = pcsx2_oracle.run
BASE, SPACING = 0x00200000, 0x100  # o mesmo endereco no lifter e no PCSX2 (J e' absoluto)
V0, A0, A1, RA = 2, 4, 5, 31
JR_RA, NOP = 0x03E00008, 0


def addiu(rt: int, rs: int, imm: int) -> int:
    return (0x09 << 26) | (rs << 21) | (rt << 16) | (imm & 0xFFFF)


def branch(op: int, rs: int, rt: int, offset: int) -> int:
    return (op << 26) | (rs << 21) | (rt << 16) | (offset & 0xFFFF)


# nome: (opcode, rs, rt)
CONDITIONAL = {"beq": (4, A0, A1), "bne": (5, A0, A1), "beql": (20, A0, A1), "bnel": (21, A0, A1),
               "blez": (6, A0, 0), "bgtz": (7, A0, 0), "blezl": (22, A0, 0), "bgtzl": (23, A0, 0),
               "bltz": (1, A0, 0), "bgez": (1, A0, 1), "bltzl": (1, A0, 2), "bgezl": (1, A0, 3),
               "b": (4, 0, 0)}
LOOPS = {"bgtz": (7, 0), "bgtzl": (23, 0), "bgez": (1, 1), "bgezl": (1, 3)}  # (opcode, campo rt)
BC1 = {"bc1f": 0x45000000, "bc1t": 0x45010000, "bc1fl": 0x45020000, "bc1tl": 0x45030000}


def cases() -> list[tuple[str, str, list[int]]]:
    """(nome, tipo de entrada, palavras)."""
    tail = [addiu(V0, V0, 2), JR_RA, addiu(V0, V0, 4)]
    slots = {"slot-v0": addiu(V0, V0, 1), "slot-a0": addiu(A0, A0, 1), "slot-a1": addiu(A1, A1, 1), "slot-nop": NOP}
    out = [(f"{name}.{label}", "int", [branch(*encoding, 2), word] + tail)
           for name, encoding in CONDITIONAL.items() for label, word in slots.items()]
    compare = [0x44840000, 0x44850800, 0x46010034, NOP]  # mtc1 a0,f0; mtc1 a1,f1; c.lt.s f0,f1 (R5900: funct 0x34); nop
    out += [(f"{name}.{label}", "float", compare + [word | 2, slots[label]] + tail)
            for name, word in BC1.items() for label in ("slot-v0", "slot-nop")]
    out += [(f"loop.{name}", "loop", [addiu(V0, V0, 1), addiu(A1, A1, -1), branch(op, A1, rt, -3),
                                      addiu(V0, V0, 16), JR_RA, NOP]) for name, (op, rt) in LOOPS.items()]
    target = BASE + len(out) * SPACING + 12
    out += [("j", "int", [(0x02 << 26) | (target >> 2), addiu(V0, V0, 1), addiu(V0, V0, 2), JR_RA, addiu(V0, V0, 4)])]
    out += [("jr.slot-ra", "int", [addiu(V0, V0, 1), JR_RA, addiu(RA, RA, 4)])]
    return out


def vectors(kind: str, seed: int) -> list[tuple[int, int, int]]:
    rng = random.Random(seed)  # semente fixa
    wide = 0xFFFFFFFFFFFFFFFF

    def extend(value: int) -> int:
        return (value | 0xFFFFFFFF00000000) if value & 0x80000000 else value

    edges = [0, 1, wide, 0x7FFFFFFF, extend(0x80000000), 0x100000000, 0x80000000, 0x8000000000000000]
    rows = []
    for number in range(40):
        start = extend(rng.getrandbits(32))
        if kind == "loop":
            a0, a1 = rng.getrandbits(8), rng.randrange(-3, 7) & wide
        elif kind == "float":
            floats = [0x00000000, 0x3F800000, 0xBF800000, 0x40000000, 0xC0490FDB, 0x3DCCCCCD]
            a0, a1 = extend(rng.choice(floats)), extend(rng.choice(floats))
        else:
            a0 = rng.choice(edges)
            a1 = a0 if number % 3 == 0 else rng.choice(edges)
        rows.append((start, a0, a1))
    return rows


def flow_program(groups: list[tuple[int, int]]) -> list[int]:
    """Um laco por funcao de teste: carrega v0/a0/a1, chama com JAL e grava os tres."""
    li, i = pcsx2_oracle._li, pcsx2_oracle._i
    s0, s1, s2 = 16, 17, 18
    code = li(s0, pcsx2_oracle.INPUT) + li(s1, pcsx2_oracle.OUTPUT)
    for address, count in groups:
        code += li(s2, count)
        loop = len(code)
        code += [i(0x37, s0, V0, 0), i(0x37, s0, A0, 8), i(0x37, s0, A1, 16),
                 (0x03 << 26) | (address >> 2), NOP,
                 i(0x3F, s1, V0, 0), i(0x3F, s1, A0, 8), i(0x3F, s1, A1, 16),
                 i(0x09, s0, s0, 24), i(0x09, s1, s1, 24), i(0x09, s2, s2, -1)]
        code += [i(0x05, s2, 0, loop - (len(code) + 1)), NOP]
    return code + pcsx2_oracle._epilogue()


def main() -> int:
    if not pcsx2_oracle.available():
        print("SKIP: defina GHOST_PCSX2 e GHOST_BIOS")
        return 2
    flows = cases()
    text = "".join(" ".join(f"{w:08x}" for w in words) + "\n" for _, _, words in flows)
    runner = build([], "ee_flow_run", emitter="ee_flow_emit", text=text, include="flow.inc")
    rows = [(index, row) for index, (_, kind, _) in enumerate(flows) for row in vectors(kind, index)]
    stdin = "".join(f"{index} {v:x} {a:x} {b:x}\n" for index, (v, a, b) in rows)
    done = subprocess.run([str(runner)], input=stdin, capture_output=True, text=True, check=True, timeout=600)
    got = [[int(x, 16) for x in line.split()] for line in done.stdout.splitlines()]

    image = bytearray(len(flows) * SPACING)
    for index, (_, _, words) in enumerate(flows):
        struct.pack_into(f"<{len(words)}I", image, index * SPACING, *words)
    groups = [(BASE + index * SPACING, len(vectors(kind, index))) for index, (_, kind, _) in enumerate(flows)]
    inputs = b"".join(struct.pack("<3Q", *row) for _, row in rows)
    out = load_oracle(ROOT, groups, inputs, build_program=flow_program, out_stride=24,
                           extra=[(BASE, bytes(image))])
    report: dict[str, dict] = {}
    for (index, row), actual, expected in zip(rows, got, struct.iter_unpack("<3Q", out), strict=True):
        if actual != [*expected, 1]:
            entry = report.setdefault(flows[index][0], {"count": 0, "first": {
                "in": [f"{v:x}" for v in row], "lifted_v0_a0_a1_returned": [f"{v:x}" for v in actual],
                "oracle_v0_a0_a1": [f"{v:x}" for v in expected]}})
            entry["count"] += 1
    total = sum(entry["count"] for entry in report.values())
    (ROOT / "logs/differential_ee_flow.json").write_text(json.dumps(
        {"oracle": "PCSX2 interpretador", "functions": len(flows), "vectors": len(rows), "divergences": total,
         "by_case": report}, indent=2), encoding="utf-8")
    print(f"funcoes={len(flows)} vetores={len(rows)} divergencias={total}")
    print({name: entry["count"] for name, entry in report.items()})
    return 1 if total else 0


if __name__ == "__main__":
    sys.exit(main())
