"""Levanta o ELF para generated/ com o recompilador fixado e mede o resultado (inclusive determinismo)."""
from __future__ import annotations

import hashlib
import json
import logging
import re
import shutil
import subprocess
from pathlib import Path

import sdk_stubs


def set_key(toml: str, key: str, value: str) -> str:
    """Troca exatamente uma linha `key = ...`; falha se a contagem for outra."""
    changed, count = re.subn(rf"(?m)^{key} = .*$", lambda _: f"{key} = '{value}'", toml)
    if count != 1:
        raise ValueError(f"esperava 1 linha '{key}', achei {count}")
    return changed


def tree_digest(folder: Path) -> tuple[str, int]:
    digest = hashlib.sha256()
    files = sorted(p for p in folder.rglob("*") if p.is_file())
    for path in files:
        digest.update(path.relative_to(folder).as_posix().encode() + b"\0")
        digest.update(hashlib.sha256(path.read_bytes()).digest())
    return digest.hexdigest(), len(files)


def bind_sdk(root: Path, config: str) -> str:
    """Roda o analisador do lifter no ELF e acrescenta os stubs de fronteira (ver sdk_stubs)."""
    analyzer = root / "build/lifter/ps2xAnalyzer/ps2_analyzer.exe"
    serial = json.loads((root / "docs/binary-manifest.json").read_text(encoding="utf-8"))["serial"]
    report = root / "work/recomp/analyzer.toml"
    with (root / "logs/analyzer.log").open("w", encoding="utf-8") as stream:
        subprocess.run([str(analyzer), str(root / "work" / serial), str(report)], check=True, cwd=root / "work/recomp",
                       stdin=subprocess.DEVNULL, timeout=1800, stdout=stream, stderr=subprocess.STDOUT)
    lock = json.loads((root / "docs/lifter.lock.json").read_text(encoding="utf-8"))
    implemented = sdk_stubs.runtime_calls(
        (root / lock["path"] / "ps2xRuntime/include/ps2_call_list.h").read_text(encoding="utf-8"))
    starts = sdk_stubs.function_starts((root / "work/recomp/functions.csv").read_text(encoding="utf-8"))
    taken = sdk_stubs.taken_addresses(config)
    extra = sdk_stubs.select(report.read_text(encoding="utf-8", errors="replace"), implemented, starts, taken)
    extra += sdk_stubs.manual(implemented, starts, taken)
    logging.getLogger("make").info("stubs do SDK ligados (analisador e manuais): %d", len(extra))
    return sdk_stubs.merge(config, extra)


def lift(root: Path, log_path: Path) -> tuple[str, int]:
    recompiler = root / "build/lifter/ps2xRecomp/ps2_recomp.exe"
    exported = root / "work/recomp/ghost.toml"
    for needed in (recompiler, exported):
        if not needed.is_file():
            raise RuntimeError(f"falta {needed}: rode `make.py lifter` e `make.py inventory`")
    output = root / "generated"
    shutil.rmtree(output, ignore_errors=True)
    output.mkdir()
    config = set_key(exported.read_text(encoding="utf-8"), "output", output.as_posix())
    effective = root / "work/recomp/gen.toml"
    effective.write_text(bind_sdk(root, config), encoding="utf-8")
    with log_path.open("w", encoding="utf-8") as stream:
        subprocess.run([str(recompiler), str(effective)], check=True, cwd=root / "work/recomp",
                       stdin=subprocess.DEVNULL, timeout=1800, stdout=stream, stderr=subprocess.STDOUT)
    return tree_digest(output)
