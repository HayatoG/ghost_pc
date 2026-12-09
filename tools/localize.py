#!/usr/bin/env python3
"""Acha a primeira instrucao em que o port diverge do PCSX2 numa amostra do `verify`.

  python -I tools/localize.py 00029.gvf

1. Compila, em work/localize, copias instrumentadas das funcoes geradas (generated/ nao e' alterado) com
   src/verify/replay_main.cpp, e confere que a reexecucao reproduz o estado e a memoria gravados pelo port.
2. Para o codigo ORIGINAL no PCSX2 em enderecos do traco e faz busca binaria pela primeira diferenca.
Precisa de GHOST_PCSX2, GHOST_BIOS, das capturas em work/verify/capture e do MSVC.
LIMITES: so' para na primeira passagem por cada endereco (num laco, aponta a regiao); SA e MAC nao entram na
comparacao (representacoes diferentes); se o estado nao for monotono, a busca pode apontar uma diferenca posterior.
"""
from __future__ import annotations

import os
import re
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tests/differential"))
import pcsx2_oracle  # noqa: E402
import verify_functions as v  # noqa: E402

OUT = ROOT / "work/localize"
ENTRY = 4 + v.STATE_BYTES


def functions() -> list[tuple[int, int, Path]]:
    """(inicio, fim, arquivo) de cada funcao gerada, pelo cabecalho do arquivo."""
    out = []
    for path in (ROOT / "generated").glob("*.cpp"):
        with path.open(encoding="utf-8", errors="replace") as file:
            head = file.read(2000)
        if found := re.search(r"// Address: 0x([0-9a-f]+) - 0x([0-9a-f]+)", head):
            out.append((int(found[1], 16), int(found[2], 16), path))
    return out


def containing(table: list, address: int) -> Path:
    for start, end, path in table:
        if start <= address < end:
            return path
    raise RuntimeError(f"nenhuma funcao gerada contem {address:08x}")


def compile_replay(paths: list[Path], table: list) -> None:
    ranges = {path: (start, end) for start, end, path in table}
    sources = []
    for path in paths:
        text = path.read_text(encoding="utf-8")
        text = re.sub(r"(?m)^(\s*)ctx->pc = (0x[0-9A-Fa-f]+u);\s*$", r"\1ctx->pc = \2; TRACE(ctx, \2);", text)
        text = "struct R5900Context; void TRACE(const R5900Context *, unsigned int);\n#include <cstdint>\n" + text
        (OUT / path.name).write_text(text, encoding="utf-8")
        sources.append(path.name)
    lines = [f"void {path.stem}(uint8_t *, R5900Context *, PS2Runtime *);" for path in paths]
    lines.append("static const Function kFunctions[] = {")
    lines += [f"    {{0x{ranges[p][0]:x}u, 0x{ranges[p][1]:x}u, {p.stem}}}," for p in paths]
    (OUT / "functions.inc").write_text("\n".join(lines + ["};", ""]), encoding="utf-8")
    vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
    install = subprocess.run([str(vswhere), "-latest", "-products", "*", "-property", "installationPath"],
                             check=True, capture_output=True, text=True).stdout.strip()
    runtime = ROOT / "work/runtime-src"
    includes = " ".join(f'/I"{p}"' for p in (OUT, runtime / "ps2xRuntime/include",
                                             runtime / "ps2xRuntime/src/lib/Kernel", runtime / "ps2xIOP/include"))
    script = OUT / "build.bat"
    script.write_text("\n".join([
        "@echo off",
        f'call "{install}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul || exit /b 1',
        f'cl /nologo /std:c++20 /EHsc /O2 /MD /fp:strict /arch:AVX2 /bigobj {includes} '
        f'"{ROOT / "src/verify/replay_main.cpp"}" {" ".join(sources)} /Fe:replay.exe || exit /b 1',
    ]) + "\n", encoding="utf-8")
    done = subprocess.run(["cmd", "/c", str(script)], cwd=OUT, capture_output=True, text=True,
                          errors="replace", stdin=subprocess.DEVNULL, timeout=900)
    if done.returncode:
        raise RuntimeError("compilacao falhou:\n" + done.stdout[-3000:])


def load_sample(name: str) -> tuple[dict, bytearray, bytearray]:
    """Amostra e as imagens de entrada e saida do port (paginas acumuladas desde a primeira captura)."""
    image = bytearray(v.RAM_SIZE + v.SPR_PAGES * v.PAGE)
    for path in sorted((ROOT / "work/verify/capture").glob("*.gvf")):
        sample = v.read_sample(path)
        for index, data in sample["in"]:
            image[index * v.PAGE:(index + 1) * v.PAGE] = data
        if path.name == name:
            leave = bytearray(image)
            for index, data in sample["out"]:
                leave[index * v.PAGE:(index + 1) * v.PAGE] = data
            return sample, image, leave
    raise RuntimeError(f"amostra {name} nao encontrada")


def replay_port(sample: dict, table: list) -> None:
    """Compila ate' nao faltar funcao e roda a reexecucao completa."""
    paths = [containing(table, sample["target"])]
    # chamadas diretas visiveis no codigo, em profundidade (as por simbolo precisam estar para ligar)
    by_name = {path.stem: path for _, _, path in table}
    for path in paths:
        for name in re.findall(r"(\w+_0x[0-9a-f]+)\(rdram, ctx, runtime\)", path.read_text(encoding="utf-8")):
            if name in by_name and by_name[name] not in paths:
                paths.append(by_name[name])
        for target in re.findall(r"dispatchGuestBranch\(rdram, ctx, 0x([0-9A-Fa-f]+)u", path.read_text(encoding="utf-8")):
            found = containing(table, int(target, 16))
            if found not in paths:
                paths.append(found)
        if len(paths) > 600:
            break
    arguments = [str(OUT / "replay.exe"), f"{sample['target']:x}", f"{sample['back']:x}"]
    for _ in range(40):
        print(f"compilando {len(paths)} funcoes", flush=True)
        compile_replay(paths, table)
        done = subprocess.run(arguments, cwd=OUT, capture_output=True, text=True, timeout=300)
        if done.returncode == 0:
            return
        if done.returncode != 3:
            raise RuntimeError(f"reexecucao falhou ({done.returncode}): {done.stderr[-500:]}")
        paths.append(containing(table, int(done.stdout.split()[-1], 16)))
    raise RuntimeError("funcoes demais por endereco indireto")


def is_branch(word: int) -> bool:
    op, funct, rs = word >> 26, word & 0x3F, (word >> 21) & 31
    return op in (1, 2, 3, 4, 5, 6, 7, 20, 21, 22, 23) or (op == 0 and funct in (8, 9)) or (op in (16, 17, 18) and rs == 8)


def memory_differences(port: bytes, oracle: bytes, skip: set[int]) -> list[str]:
    out = []
    mine, theirs = memoryview(port), memoryview(oracle)
    for page in range(v.LOW // v.PAGE, v.RAM_PAGES + v.SPR_PAGES):
        start = page * v.PAGE
        if mine[start:start + v.PAGE] == theirs[start:start + v.PAGE]:
            continue
        for offset in range(start, start + v.PAGE, 4):
            if offset not in skip and mine[offset:offset + 4] != theirs[offset:offset + 4]:
                address = v.page_address(page) + offset - start
                out.append(f"mem {address:08x}: port {bytes(mine[offset:offset + 4]).hex()} "
                           f"pcsx2 {bytes(theirs[offset:offset + 4]).hex()}")
    return out


def state_differences(entry: bytes, port: bytes, oracle: bytes) -> list[str]:
    return [d for d in v.compare_state(entry, port, oracle) if not d.startswith(("sa:", "mac:", "status:"))]


def main() -> int:
    if len(sys.argv) != 2 or not pcsx2_oracle.available():
        print("uso: python -I tools/localize.py <amostra.gvf>  (com GHOST_PCSX2 e GHOST_BIOS)")
        return 2
    OUT.mkdir(parents=True, exist_ok=True)
    sample, image, leave = load_sample(sys.argv[1])
    (OUT / "mem.bin").write_bytes(image)
    (OUT / "entry.bin").write_bytes(sample["entry"])
    replay_port(sample, functions())
    state, memory = (OUT / "state_out.bin").read_bytes(), (OUT / "mem_out.bin").read_bytes()
    faithful = state_differences(sample["entry"], sample["exit"], state) + memory_differences(
        bytes(v.LOW) + leave[v.LOW:], bytes(v.LOW) + memory[v.LOW:], set())
    if faithful:
        print(f"a reexecucao avulsa NAO reproduz o port ({len(faithful)} diferencas): {faithful[:4]}")
        return 1
    raw = (OUT / "trace.bin").read_bytes()
    trace = [(struct.unpack_from("<I", raw, o)[0], raw[o + 4:o + ENTRY]) for o in range(0, len(raw), ENTRY)]
    clean = bytearray(image)
    clean[:v.LOW] = bytes(v.LOW)
    word = lambda a: struct.unpack_from("<I", clean, a)[0]
    points, seen = [], set()
    for number, (pc, _) in enumerate(trace):
        if pc not in seen and not is_branch(word(pc - 4)) and not is_branch(word(pc)) and pc != sample["target"]:
            points.append(number)
        seen.add(pc)
    print(f"reproducao fiel; {len(trace)} instrucoes, {len(points)} pontos de parada", flush=True)

    arguments = [str(OUT / "replay.exe"), f"{sample['target']:x}", f"{sample['back']:x}"]
    emulator = v.start_emulator()
    try:
        pine = v.connect()
        current = v.read_memory(pine)
        sequence = 0

        def probe(number: int | None) -> list[str]:
            """Diferencas parando antes da entrada `number` do traco (None: no retorno)."""
            nonlocal sequence
            wanted = bytearray(clean)
            skip: set[int] = set()
            if number is not None:
                pc = trace[number][0]
                struct.pack_into("<2I", wanted, pc, v._jump(v.STUB), 0)
                skip = {pc, pc + 4}
            sequence += 1
            output, returned = v.replay(pine, sample, sequence, current, wanted)
            if not returned:
                return ["o PCSX2 nao parou em 20 s"]
            if number is None:
                port_state, port_memory = state, memory
            else:
                subprocess.run(arguments + [str(number)], cwd=OUT, check=True, capture_output=True, timeout=300)
                port_state, port_memory = trace[number][1], (OUT / "mem_stop.bin").read_bytes()
            found = state_differences(sample["entry"], port_state, output) + memory_differences(
                bytes(v.LOW) + port_memory[v.LOW:], current, skip)
            where = "retorno" if number is None else f"#{number} {trace[number][0]:08x}"
            print(f"{where}: {len(found)} diferencas {found[:2]}", flush=True)
            return found

        final = probe(None)
        if not final:
            print("nenhuma diferenca no retorno")
            return 0
        low, high = 0, len(points)  # high == len(points) significa o retorno
        while low < high:
            middle = (low + high) // 2
            if probe(points[middle]):
                high = middle
            else:
                low = middle + 1
        number = points[low] if low < len(points) else len(trace)
        previous = points[low - 1] if low else 0
        print(f"PRIMEIRA diferenca antes da entrada #{number} do traco; ultimo ponto igual: #{previous}")
        for line in (probe(points[low]) if low < len(points) else final)[:16]:
            print("   ", line[:200])
        print("instrucoes entre os dois pontos:")
        between = trace[previous:number]
        for pc, _ in between[:12] + (between[-28:] if len(between) > 40 else between[12:]):
            print(f"    {pc:08x}: {word(pc):08x}")
        return 1
    finally:
        emulator.kill()
        emulator.wait()


if __name__ == "__main__":
    sys.exit(main())
