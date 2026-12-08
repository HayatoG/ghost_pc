"""Inventario de funcoes do zero: extrai o ELF do dump, analisa num projeto Ghidra novo em work/ com o
script de exportacao do proprio lifter, e mede quanto de .text ficou coberto."""
from __future__ import annotations

import csv
import json
import os
import re
import shutil
import struct
import subprocess
from pathlib import Path

import dump

LANGUAGE = "r5900:LE:32:default"  # extensao ghidra-emotionengine-reloaded


def extract_boot_elf(source: Path, manifest: dict, work: Path) -> Path:
    serial = manifest["serial"]
    work.mkdir(parents=True, exist_ok=True)
    target = work / serial
    with source.open("rb") as iso:
        lba, size = dump.index(iso)[serial]
        with target.open("wb") as out:
            for block in dump.chunks(iso, lba, size):
                out.write(block)
    return target


def section(elf: bytes, wanted: str) -> tuple[int, bytes]:
    """(endereco, conteudo) de uma secao de um ELF32 little-endian."""
    table = struct.unpack_from("<I", elf, 32)[0]
    entry_size, count, names_index = struct.unpack_from("<HHH", elf, 46)
    headers = [struct.unpack_from("<10I", elf, table + i * entry_size) for i in range(count)]
    names = headers[names_index][4]
    for header in headers:
        start = names + header[0]
        if elf[start:elf.index(b"\0", start)].decode("latin-1") == wanted:
            return header[3], elf[header[4]:header[4] + header[5]]
    raise ValueError(f"secao {wanted} ausente")


def coverage(ranges: list[tuple[int, int]], base: int, text: bytes) -> dict:
    """Cobertura de .text por faixas [inicio, fim). Palavras zero fora das faixas sao padding (nop)."""
    covered = bytearray(len(text))
    for start, end in ranges:
        low, high = max(start - base, 0), min(end - base, len(text))
        if high > low:
            covered[low:high] = b"\1" * (high - low)
    gaps = [i for i in range(0, len(text) - 3, 4) if not covered[i]]
    code_gaps = [i for i in gaps if text[i:i + 4] != b"\0\0\0\0"]
    return {"text_bytes": len(text), "covered_bytes": sum(covered),
            "uncovered_nop_bytes": 4 * (len(gaps) - len(code_gaps)),
            "uncovered_nonzero_bytes": 4 * len(code_gaps),
            "first_uncovered": [f"0x{base + i:08X}" for i in code_gaps[:10]]}


def run(root: Path, source: Path, log_path: Path) -> dict:
    ghidra = os.environ.get("GHIDRA_INSTALL_DIR")
    if not ghidra:
        raise RuntimeError("defina GHIDRA_INSTALL_DIR (Ghidra 12.1.x com ghidra-emotionengine-reloaded)")
    manifest = json.loads((root / "docs/binary-manifest.json").read_text(encoding="utf-8"))
    work = root / "work"
    elf = extract_boot_elf(source, manifest, work)
    project = work / "ghidra"
    shutil.rmtree(project, ignore_errors=True)  # sempre do zero
    project.mkdir()
    lock = json.loads((root / "docs/lifter.lock.json").read_text(encoding="utf-8"))
    toml, table = work / "recomp/ghost.toml", work / "recomp/functions.csv"
    toml.parent.mkdir(exist_ok=True)
    # O .bat do Ghidra quebra o argumento no ';': junta os dois scripts numa pasta so.
    scripts = work / "scripts"
    shutil.rmtree(scripts, ignore_errors=True)
    shutil.copytree(root / lock["path"] / "ps2xRecomp/tools/ghidra", scripts)
    shutil.copy2(root / "tools/ghidra/CreateGapFunctions.java", scripts)
    command = [
        str(Path(ghidra) / "support/analyzeHeadless.bat"), str(project), "ghost",
        "-import", str(elf), "-processor", LANGUAGE,
        "-scriptPath", str(scripts),
        "-postScript", "CreateGapFunctions.java",
        "-postScript", "ExportPS2Functions.java", str(toml), str(table),
    ]
    with log_path.open("w", encoding="utf-8") as stream:
        subprocess.run(command, check=True, stdin=subprocess.DEVNULL, timeout=1800,
                       stdout=stream, stderr=subprocess.STDOUT)
    if not table.is_file():  # analyzeHeadless sai com 0 mesmo se o script falhar
        raise RuntimeError(f"exportacao nao gerou {table}; ver {log_path}")
    with table.open(encoding="utf-8") as stream:
        rows = list(csv.DictReader(stream))
    base, text = section(elf.read_bytes(), ".text")
    report = coverage([(int(r["Start"], 16), int(r["End"], 16)) for r in rows], base, text)
    report["csv_records"] = len(rows)
    summary = re.search(r"GAPSUMMARY created=(\d+) uncovered_nonzero_bytes=(\d+)",
                        log_path.read_text(encoding="utf-8", errors="replace"))
    if not summary:
        raise RuntimeError(f"CreateGapFunctions.java nao relatou; ver {log_path}")
    report["gap_functions_created"] = int(summary[1])
    report["outside_function_bodies_nonzero_bytes"] = int(summary[2])
    (work / "recomp/inventory.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    return report
