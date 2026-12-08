#!/usr/bin/env python3
"""Oraculo diferencial da ULA inteira do EE: C++ levantado (lifter fixado, /fp:strict) x Unicorn MIPS32.

Rodar com o Python que tem unicorn==2.1.2, depois de `make.py lifter`. Relatorio em logs/.
Dominio coberto: operandos de 32 bits estendidos em sinal (o modo MIPS64 do Unicorn 2.1.2 neste host levanta
excecao em qualquer instrucao). Operacoes d* e operandos de 64 bits ficam NAO COBERTOS, e a saida e' 2.
Saida: 0 completo e sem divergencia; 1 divergencia; 2 sem divergencia, mas com lacunas.

Fora do escopo (indefinido no MIPS padrao ou especifico do R5900): divisao por zero, INT_MIN/-1,
estouro de ADD/ADDI/SUB, entradas nao estendidas em operacoes de 32 bits, MULT com rd, loads/stores.
"""
from __future__ import annotations

import json
import os
import random
import subprocess
import sys
from pathlib import Path

from unicorn import UC_ARCH_MIPS, UC_MODE_LITTLE_ENDIAN, UC_MODE_MIPS32, Uc
from unicorn import mips_const as mips

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "build/differential"
M64 = (1 << 64) - 1
RS, RT, RD = 4, 5, 6


def sext(value: int, bits: int) -> int:
    value &= (1 << bits) - 1
    return (value - (1 << bits) if value >> (bits - 1) else value) & M64


def special(funct: int, rs=RS, rt=RT, rd=RD, sa=0) -> int:
    return (rs << 21) | (rt << 16) | (rd << 11) | (sa << 6) | funct


def immediate(opcode: int, imm: int, rs=RS, rt=RD) -> int:
    return (opcode << 26) | (rs << 21) | (rt << 16) | (imm & 0xFFFF)


def instructions() -> list[tuple[str, int, str]]:
    """(nome, palavra, classe): classe 'w' exige entradas de 32 bits estendidas."""
    out = []
    for name, funct, kind in [
        ("add", 0x20, "w"), ("addu", 0x21, "w"), ("sub", 0x22, "w"), ("subu", 0x23, "w"),
        ("and", 0x24, "d"), ("or", 0x25, "d"), ("xor", 0x26, "d"), ("nor", 0x27, "d"),
        ("slt", 0x2A, "d"), ("sltu", 0x2B, "d"), ("daddu", 0x2D, "d"), ("dsubu", 0x2F, "d"),
        ("movz", 0x0A, "d"), ("movn", 0x0B, "d"),
        ("sllv", 0x04, "w"), ("srlv", 0x06, "w"), ("srav", 0x07, "w"),
        ("dsllv", 0x14, "d"), ("dsrlv", 0x16, "d"), ("dsrav", 0x17, "d"),
    ]:
        out.append((name, special(funct), kind))
    for name, funct, kind in [("sll", 0x00, "w"), ("srl", 0x02, "w"), ("sra", 0x03, "w"), ("dsll", 0x38, "d"),
                              ("dsrl", 0x3A, "d"), ("dsra", 0x3B, "d"), ("dsll32", 0x3C, "d"),
                              ("dsrl32", 0x3E, "d"), ("dsra32", 0x3F, "d")]:
        for shift in (0, 1, 15, 16, 31):
            out.append((f"{name} {shift}", special(funct, rs=0, sa=shift), kind))
    for name, funct in [("mult", 0x18), ("multu", 0x19), ("div", 0x1A), ("divu", 0x1B)]:
        out.append((name, special(funct, rd=0), "w"))
    for name, opcode, kind in [("addi", 0x08, "w"), ("addiu", 0x09, "w"), ("slti", 0x0A, "d"),
                               ("sltiu", 0x0B, "d"), ("andi", 0x0C, "d"), ("ori", 0x0D, "d"),
                               ("xori", 0x0E, "d"), ("lui", 0x0F, "w"), ("daddiu", 0x19, "d")]:
        for imm in (0, 1, 0x7FFF, 0x8000, 0xFFFF, 0x1234):
            out.append((f"{name} {imm:#x}", immediate(opcode, imm, rs=0 if name == "lui" else RS), kind))
    return out


def signed32(value: int) -> int:
    return ((value & 0xFFFFFFFF) ^ 0x80000000) - 0x80000000


def defined(name: str, word: int, rs: int, rt: int) -> bool:
    """False para entradas cujo resultado o MIPS padrao nao define (ou que geram excecao)."""
    if name in ("div", "divu") and rt & 0xFFFFFFFF == 0:
        return False
    if name == "div" and signed32(rs) == -(1 << 31) and signed32(rt) == -1:
        return False
    if name.split()[0] in ("add", "sub", "addi"):
        other = signed32(rt) if name in ("add", "sub") else signed32(sext(word, 16))
        total = signed32(rs) - other if name == "sub" else signed32(rs) + other
        return -(1 << 31) <= total < (1 << 31)
    return True


def vectors(seed: int) -> list[tuple[int, int]]:
    edges = [0, 1, 2, 31, 32, 63, 64, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0xFFFF8000,
             0x100000000, 0x7FFFFFFFFFFFFFFF, 0x8000000000000000, M64]
    rng = random.Random(seed)  # semente fixa: mesmos vetores em toda execucao
    pairs = [(a, b) for a in edges for b in edges]
    pairs += [(rng.getrandbits(64), rng.getrandbits(64)) for _ in range(200)]
    return sorted({(sext(a, 32), sext(b, 32)) for a, b in pairs})


def load_oracle():
    """Devolve a funcao de referencia: executa uma instrucao no Unicorn (implementacao independente)."""
    base = 0x100000
    uc = Uc(UC_ARCH_MIPS, UC_MODE_MIPS32 | UC_MODE_LITTLE_ENDIAN)
    uc.mem_map(base, 0x10000)
    slots: dict[int, int] = {}

    def run(word: int, rs: int, rt: int, rd: int, hi: int, lo: int) -> tuple[int, int, int]:
        address = slots.get(word)
        if address is None:  # um endereco por palavra: sem cache de traducao velha
            address = slots[word] = base + 8 * len(slots)
            uc.mem_write(address, word.to_bytes(4, "little") + bytes(4))
        for register, value in ((mips.UC_MIPS_REG_4, rs), (mips.UC_MIPS_REG_5, rt), (mips.UC_MIPS_REG_6, rd),
                                (mips.UC_MIPS_REG_HI, hi), (mips.UC_MIPS_REG_LO, lo)):
            uc.reg_write(register, value & 0xFFFFFFFF)
        uc.emu_start(address, address + 4, count=1)
        return tuple(sext(uc.reg_read(r), 32) for r in
                     (mips.UC_MIPS_REG_6, mips.UC_MIPS_REG_HI, mips.UC_MIPS_REG_LO))

    return run


def build(words: list[int], runner: str = "ee_run", emitter: str = "ee_emit", text: str | None = None,
          include: str = "cases.inc") -> Path:
    OUT.mkdir(parents=True, exist_ok=True)
    lifter = ROOT / "build/lifter"
    third = ROOT / "work/lifter-src"  # PS2Recomp com as nossas alteracoes (make.py lifter)
    libraries = " ".join(f'"{p}"' for p in lifter.rglob("*.lib"))
    includes = " ".join(f'/I"{p}"' for p in (
        third / "ps2xRecomp/include", third / "ps2xRuntime/include", third / "ps2xIOP/include",
        lifter / "_deps/toml11-src/include",
        lifter / "_deps/elfio-src", lifter / "_deps/fmt-src/include"))
    vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
    install = subprocess.run([str(vswhere), "-latest", "-products", "*", "-property", "installationPath"],
                             check=True, capture_output=True, text=True).stdout.strip()
    flags = "/nologo /std:c++20 /EHsc /O2 /MD /fp:strict /arch:AVX2"
    (OUT / "words.txt").write_text("".join(f"{w:08x}\n" for w in words) if text is None else text, encoding="ascii")
    script = OUT / "build.bat"
    script.write_text("\n".join([
        "@echo off",
        f'call "{install}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul || exit /b 1',
        f'cl {flags} {includes} "{ROOT / f"tests/differential/{emitter}.cpp"}" /Fe:{emitter}.exe /link {libraries} || exit /b 1',
        f".\\{emitter}.exe < words.txt > {include} || exit /b 1",
        f'cl {flags} {includes} /I. "{ROOT / f"tests/differential/{runner}.cpp"}" /Fe:{runner}.exe || exit /b 1',
    ]) + "\n", encoding="utf-8")
    done = subprocess.run(["cmd", "/c", str(script)], cwd=OUT, capture_output=True, text=True,
                          errors="replace", stdin=subprocess.DEVNULL, timeout=600)
    (ROOT / "logs/differential_build.log").write_text(done.stdout + done.stderr, encoding="utf-8")
    if done.returncode:
        raise RuntimeError("build do oraculo falhou; ver logs/differential_build.log\n" + done.stdout[-3000:])
    return OUT / f"{runner}.exe"


def main() -> int:
    every = instructions()
    wide = sorted({name.split()[0] for name, _, _ in every if name.startswith("d") and not name.startswith("div")})
    cases = [c for c in every if c[0].split()[0] not in wide]
    runner = build([word for _, word, _ in cases])
    rows = []
    for index, (name, word, _) in enumerate(cases):
        for number, (rs, rt) in enumerate(vectors(seed=index)):
            if defined(name, word, rs, rt):
                # destino/hi/lo comecam com marcas conhecidas, para ver o que nao deveria mudar
                rows.append((index, rs, rt, 0x1111, 0x2222, 0x3333))
    stdin = "".join(f"{i} {a:x} {b:x} {d:x} {h:x} {l:x}\n" for i, a, b, d, h, l in rows)
    done = subprocess.run([str(runner)], input=stdin, capture_output=True, text=True, check=True, timeout=600)
    got = [tuple(int(x, 16) for x in line.split()) for line in done.stdout.split("\n") if line]
    if len(got) != len(rows):
        raise RuntimeError(f"{len(got)} resultados para {len(rows)} vetores")

    reference = load_oracle()
    divergences: dict[str, dict] = {}
    for (index, rs, rt, rd, hi, lo), actual in zip(rows, got):
        name, word, _ = cases[index]
        expected = reference(word, rs, rt, rd, hi, lo)
        if actual != expected:
            entry = divergences.setdefault(name, {"count": 0, "first": {
                "word": f"{word:08x}", "rs": f"{rs:x}", "rt": f"{rt:x}",
                "lifted_rd_hi_lo": [f"{v:x}" for v in actual], "oracle_rd_hi_lo": [f"{v:x}" for v in expected]}})
            entry["count"] += 1
    report = {"oracle": "unicorn 2.1.2 MIPS32", "not_covered": wide + ["operandos de 64 bits"], "encodings": len(cases), "vectors": len(rows),
              "divergent_vectors": sum(e["count"] for e in divergences.values()), "divergences": divergences}
    (ROOT / "logs/differential_ee_integer.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report, indent=2)[:4000])
    return 1 if divergences else 2


if __name__ == "__main__":
    sys.exit(main())
