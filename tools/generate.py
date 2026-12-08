"""Levanta o ELF para generated/ com o recompilador fixado e mede o resultado (inclusive determinismo)."""
from __future__ import annotations

import hashlib
import re
import shutil
import subprocess
from pathlib import Path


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
    effective.write_text(config, encoding="utf-8")
    with log_path.open("w", encoding="utf-8") as stream:
        subprocess.run([str(recompiler), str(effective)], check=True, cwd=root / "work/recomp",
                       stdin=subprocess.DEVNULL, timeout=1800, stdout=stream, stderr=subprocess.STDOUT)
    return tree_digest(output)
