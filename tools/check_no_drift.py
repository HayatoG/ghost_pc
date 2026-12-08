"""Gates estaticos: nada do jogo no git, lifter fixado, STATUS curto, sem relogio/RNG do host em src/,
e testes diferenciais ligados a um oraculo."""
from __future__ import annotations

import json
import re
import subprocess
from pathlib import Path

STATUS_MAX_LINES = 120
FORBIDDEN_SUFFIXES = {".iso", ".bin", ".img", ".elf", ".irx", ".png", ".wav", ".mpg", ".pss",
                      ".vag", ".adx", ".tm2", ".dat"}
FORBIDDEN_DIRS = {"work", "extracted", "generated", "recompiled", "third_party"}
GENERATED_NAME = re.compile(r"(_0x[0-9a-f]+\.(cpp|h|inc)$)|(^ps2_recompiled_)", re.IGNORECASE)
BOOT_ELF_NAME = re.compile(r"^S[CL][A-Z]{2}_\d{3}\.\d{2}$")
# Vale para ganchos de simulacao em src/ (o runtime de apresentacao fica em src/host/).
HOST_NONDETERMINISM = re.compile(
    r"\b(steady_clock|system_clock|high_resolution_clock|QueryPerformanceCounter|GetTickCount"
    r"|rand\s*\(|random_device|mt19937|time\s*\(\s*(NULL|nullptr|0)\s*\))")
ORACLE_REF = re.compile(r"\.oracle\.|oracle_trace|load_oracle")
SOURCE_SUFFIXES = {".c", ".cpp", ".h", ".hpp", ".rs", ".py"}


def forbidden_paths(paths: list[str]) -> list[str]:
    errors = []
    for rel in paths:
        path = Path(rel)
        if (path.suffix.lower() in FORBIDDEN_SUFFIXES or BOOT_ELF_NAME.match(path.name)
                or GENERATED_NAME.search(path.name) or FORBIDDEN_DIRS & set(path.parts[:-1])):
            errors.append(f"arquivo protegido ou gerado no git: {rel}")
    return errors


def tracked(root: Path) -> list[str]:
    out = subprocess.run(
        ["git", "-C", str(root), "ls-files", "-z", "--cached", "--others", "--exclude-standard"],
        check=True, capture_output=True).stdout.decode("utf-8")
    return forbidden_paths([p for p in out.split("\0") if p])


def lifter(root: Path) -> list[str]:
    lock = json.loads((root / "docs/lifter.lock.json").read_text(encoding="utf-8"))
    path = root / lock["path"]
    if not (path / ".git").exists():
        return [f"lifter ausente em {lock['path']}: rode `make.py setup`"]

    def git(*args: str) -> str:
        return subprocess.run(["git", "-C", str(path), *args], check=True,
                              capture_output=True, text=True).stdout.strip()

    errors = []
    if (head := git("rev-parse", "HEAD")) != lock["commit"]:
        errors.append(f"lifter em {head}, fixado {lock['commit']}")
    if git("status", "--porcelain"):
        errors.append("lifter com alteracoes locais (patches so por script conferido)")
    return errors


def status_size(root: Path) -> list[str]:
    count = len((root / "docs/STATUS.md").read_text(encoding="utf-8").splitlines())
    return [f"STATUS.md com {count} linhas (maximo {STATUS_MAX_LINES})"] if count > STATUS_MAX_LINES else []


def sources(folder: Path) -> list[Path]:
    return sorted(p for p in folder.rglob("*") if p.suffix in SOURCE_SUFFIXES)


def determinism(root: Path) -> list[str]:
    errors = []
    for path in sources(root / "src"):
        if "host" in path.relative_to(root / "src").parts:
            continue
        for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
            if HOST_NONDETERMINISM.search(line):
                errors.append(f"{path.relative_to(root)}:{number}: relogio ou RNG do host")
    return errors


def oracle(root: Path) -> list[str]:
    return [f"{p.relative_to(root)}: teste diferencial sem oraculo"
            for p in sources(root / "tests/differential")
            if p.name.startswith("test_") and not ORACLE_REF.search(p.read_text(encoding="utf-8"))]
