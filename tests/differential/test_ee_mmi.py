#!/usr/bin/env python3
"""Oraculo das instrucoes MMI (128 bits) e do segundo pipeline: C++ levantado x PCSX2 interpretador.

Compara rd, HI e LO inteiros (128 bits). Nas instrucoes que o R5900 define so' para palavras estendidas em
sinal (*1, MADD*, multiplicacao e divisao paralelas) as entradas respeitam essa precondicao.
NAO COBERTO: QFSRV (depende de SA), SA em geral. O PCSX2 e' um emulador. Saida 0/1/2 como os demais.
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
from test_ee_integer import ROOT, build, sext  # noqa: E402

load_oracle = pcsx2_oracle.run
MMI = 0x1C << 26
GROUPS = {  # funct: {sa: nome}
    0x08: {0: "paddw", 1: "psubw", 2: "pcgtw", 3: "pmaxw", 4: "paddh", 5: "psubh", 6: "pcgth", 7: "pmaxh",
           8: "paddb", 9: "psubb", 10: "pcgtb", 16: "paddsw", 17: "psubsw", 18: "pextlw", 19: "ppacw",
           20: "paddsh", 21: "psubsh", 22: "pextlh", 23: "ppach", 24: "paddsb", 25: "psubsb", 26: "pextlb",
           27: "ppacb", 30: "pext5", 31: "ppac5"},
    0x28: {1: "pabsw", 2: "pceqw", 3: "pminw", 4: "padsbh", 5: "pabsh", 6: "pceqh", 7: "pminh", 10: "pceqb",
           16: "padduw", 17: "psubuw", 18: "pextuw", 20: "padduh", 21: "psubuh", 22: "pextuh", 24: "paddub",
           25: "psubub", 26: "pextub"},
    0x09: {0: "pmaddw", 2: "psllvw", 3: "psrlvw", 4: "pmsubw", 8: "pmfhi", 9: "pmflo", 10: "pinth",
           12: "pmultw", 13: "pdivw", 14: "pcpyld", 16: "pmaddh", 17: "phmadh", 18: "pand", 19: "pxor",
           20: "pmsubh", 21: "phmsbh", 26: "pexeh", 27: "prevh", 28: "pmulth", 29: "pdivbw", 30: "pexew",
           31: "prot3w"},
    0x29: {0: "pmadduw", 3: "psravw", 8: "pmthi", 9: "pmtlo", 10: "pinteh", 12: "pmultuw", 13: "pdivuw",
           14: "pcpyud", 18: "por", 19: "pnor", 26: "pexch", 27: "pcpyh", 30: "pexcw"},
}
SCALAR = {"madd": 0x00, "maddu": 0x01, "plzcw": 0x04, "mfhi1": 0x10, "mthi1": 0x11, "mflo1": 0x12,
          "mtlo1": 0x13, "mult1": 0x18, "multu1": 0x19, "div1": 0x1A, "divu1": 0x1B, "madd1": 0x20,
          "maddu1": 0x21}
SHIFTS = {"psllh": 0x34, "psrlh": 0x36, "psrah": 0x37, "psllw": 0x3C, "psrlw": 0x3E, "psraw": 0x3F}
WORDS_ONLY = {"madd", "maddu", "mult1", "multu1", "div1", "divu1", "madd1", "maddu1", "pmaddw", "pmsubw",
              "pmultw", "pdivw", "pmadduw", "pmultuw", "pdivuw"}


def word(funct: int, sa: int = 0, rs: int = 4, rt: int = 5, rd: int = 6) -> int:
    return MMI | (rs << 21) | (rt << 16) | (rd << 11) | (sa << 6) | funct


def instructions() -> list[tuple[str, int]]:
    out = []
    for funct, names in GROUPS.items():
        for sa, name in names.items():
            rs, rt, rd = 4, 5, 6
            if name in ("pmfhi", "pmflo"):
                rs, rt = 0, 0
            elif name in ("pmthi", "pmtlo"):
                rt, rd = 0, 0
            elif name in ("pabsw", "pabsh", "pext5", "ppac5", "pexeh", "prevh", "pexew", "prot3w", "pexch",
                          "pcpyh", "pexcw"):
                rs = 0
            elif name in ("pdivw", "pdivbw", "pdivuw"):
                rd = 0
            out.append((name, word(funct, sa, rs, rt, rd)))
    for name, funct in SCALAR.items():
        rs, rt, rd = 4, 5, 6
        if name == "plzcw":
            rt = 0
        elif name in ("mfhi1", "mflo1"):
            rs, rt = 0, 0
        elif name in ("mthi1", "mtlo1"):
            rt, rd = 0, 0
        elif name in ("div1", "divu1"):
            rd = 0
        out.append((name, word(funct, 0, rs, rt, rd)))
    out += [(f"{name} {sa}", word(funct, sa, rs=0)) for name, funct in SHIFTS.items() for sa in (0, 1, 7, 15, 31)]
    out += [(f"pmfhl {sa}", word(0x30, sa, rs=0, rt=0)) for sa in range(5)]
    out.append(("pmthl.lw", word(0x31, 0, rt=0, rd=0)))
    return out


def vectors(name: str, seed: int) -> list[list[int]]:
    """Listas de 10 palavras de 64 bits: rs, rt, rd, hi, lo."""
    rng = random.Random(seed)  # semente fixa
    lanes = [0, 1, 2, 0x7F, 0x80, 0xFF, 0x7FFF, 0x8000, 0xFFFF, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF]

    def quad() -> int:
        pick = rng.random()
        if pick < 0.4:
            return rng.getrandbits(64)
        a, b = rng.choice(lanes), rng.choice(lanes)
        if pick < 0.7:
            return a | b << 32
        return rng.choice((0x0001000100010001, 0x0101010101010101)) * rng.choice((0, 0x7F, 0x80, 0xFF))

    rows = [[quad() for _ in range(10)] for _ in range(100)]
    if name.split()[0] in WORDS_ONLY:
        rows = [[sext(value, 32) for value in row] for row in rows]
    return rows


def key(w: int) -> tuple[int, int]:
    """Identifica a operacao MMI de uma palavra: funct e sa (que seleciona a operacao ou o deslocamento)."""
    funct = w & 0x3F
    return funct, (w >> 6 & 0x1F) if funct in (0x08, 0x09, 0x28, 0x29, 0x30, 0x31) or funct >= 0x34 else 0


def text_words(elf: bytes) -> list[int]:
    shoff, = struct.unpack_from("<I", elf, 0x20)
    entsize, count, names = struct.unpack_from("<3H", elf, 0x2E)
    table, = struct.unpack_from("<I", elf, shoff + names * entsize + 16)
    for i in range(count):
        name, _, _, _, offset, size = struct.unpack_from("<6I", elf, shoff + i * entsize)
        if elf[table + name:table + name + 6] == b".text" + bytes(1):
            return list(struct.unpack_from(f"<{size // 4}I", elf, offset))
    raise ValueError("ELF sem .text")


def uses_in_game(cases: list[tuple[str, int]]) -> dict[str, int] | None:
    """Ocorrencias de cada codificacao no .text do jogo (varredura linear; None sem o ELF extraido).
    Nos deslocamentos so' contam os valores de sa testados."""
    path = ROOT / "work/SLES_530.20"
    if not path.is_file():
        return None
    seen: dict[tuple[int, int], int] = {}
    for w in text_words(path.read_bytes()):
        if w >> 26 == 0x1C:
            seen[key(w)] = seen.get(key(w), 0) + 1
    return {name: seen.get(key(w), 0) for name, w in cases}


def main() -> int:
    if not pcsx2_oracle.available():
        print("SKIP: defina GHOST_PCSX2 e GHOST_BIOS")
        return 2
    cases = instructions()
    runner = build([w for _, w in cases], "ee_mmi_run")
    rows = [(index, values) for index, (name, _) in enumerate(cases) for values in vectors(name, index)]
    stdin = "".join(f"{i} " + " ".join(f"{v:x}" for v in values) + "\n" for i, values in rows)
    done = subprocess.run([str(runner)], input=stdin, capture_output=True, text=True, check=True, timeout=600)
    got = [tuple(int(x, 16) for x in line.split()) for line in done.stdout.splitlines()]

    groups = [(w, len(vectors(name, index))) for index, (name, w) in enumerate(cases)]
    inputs = b"".join(struct.pack("<10Q", *values) for _, values in rows)
    out = load_oracle(ROOT, groups, inputs, build_program=pcsx2_oracle.mmi_program,
                      out_stride=pcsx2_oracle.MMI_OUT_STRIDE)
    expected = list(struct.iter_unpack("<6Q", out))
    divergences: dict[str, dict] = {}
    for (index, values), actual, wanted in zip(rows, got, expected, strict=True):
        if actual != wanted:
            name, w = cases[index]
            parts = [label for label, i in (("rd", 0), ("hi", 2), ("lo", 4)) if actual[i:i + 2] != wanted[i:i + 2]]
            entry = divergences.setdefault(name, {"count": 0, "fields": [], "first": {
                "word": f"{w:08x}", "rs_rt_rd_hi_lo": [f"{v:x}" for v in values],
                "lifted": [f"{v:x}" for v in actual], "oracle": [f"{v:x}" for v in wanted]}})
            entry["count"] += 1
            entry["fields"] = sorted(set(entry["fields"]) | set(parts))
    report = {"oracle": "PCSX2 interpretador", "encodings": len(cases), "vectors": len(rows),
              "divergent_instructions": len(divergences),
              "divergent_vectors": sum(e["count"] for e in divergences.values()), "divergences": divergences}
    used = uses_in_game(cases)
    if used is not None:
        report["divergent_in_game_text"] = {n: used[n] for n in sorted(divergences) if used[n]}
    (ROOT / "logs/differential_ee_mmi.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"encodings={len(cases)} vetores={len(rows)} instrucoes divergentes={len(divergences)} "
          f"vetores divergentes={report['divergent_vectors']}")
    print("divergentes presentes no .text do jogo:", report.get("divergent_in_game_text", "sem o ELF"))
    return 1 if divergences else 2


if __name__ == "__main__":
    sys.exit(main())
