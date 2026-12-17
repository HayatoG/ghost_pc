#!/usr/bin/env python3
"""Gate de pre-commit do ghost_pc (Tier 2: recompilacao estatica).

Uso: python -I tools/check.py [--dump <dir com os arquivos extraidos>]

Confere:
  manifest   docs/binary-manifest.json igual ao game.toml
  tracked    nada do jogo nem C++ gerado versionado
  status     docs/STATUS.md com no maximo 120 linhas
  oracle     testes em tests/differential/ citam um artefato de oraculo
  dump       tamanho e sha256 dos arquivos do dump (so se a pasta existir)

NAO compila, nao roda o jogo e nao compara imagens: isso e' tools/regress.ps1.
Saida: 0 = nenhuma falha (itens SKIP nao foram verificados), 1 = falha. Log em logs/.
"""
from __future__ import annotations

import argparse
import datetime as dt
import hashlib
import json
import logging
import re
import subprocess
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
STATUS_MAX_LINES = 120
FORBIDDEN_SUFFIXES = {
    ".iso", ".bin", ".img", ".elf", ".irx", ".ico", ".sdt", ".pss", ".pva", ".sbv", ".vag",
    ".adx", ".tm2", ".tim", ".dat", ".png", ".wav", ".mpg",
}
FORBIDDEN_DIRS = {"work", "dump", "generated", "recompiled"}
GENERATED_NAME = re.compile(r"(_0x[0-9a-f]+\.(cpp|h|inc)$)|(^ps2_recompiled_)", re.IGNORECASE)
BOOT_ELF_NAME = re.compile(r"^S[CL][A-Z]{2}_\d{3}\.\d{2}$")
ORACLE_REF = re.compile(r"\.oracle\.|oracle_trace|load_oracle")
log = logging.getLogger("check")


def check_manifest(root: Path) -> list[str]:
    manifest = json.loads((root / "docs/binary-manifest.json").read_text(encoding="utf-8"))
    game = tomllib.loads((root / "game.toml").read_text(encoding="utf-8"))
    errors = []
    pairs = {
        "serial": (manifest.get("serial"), game["game"]["serial"]),
        "boot_elf_sha256": (manifest.get("boot_elf_sha256"), game["dump"]["boot_elf_sha256"]),
        "files": (manifest.get("files"), game["dump"]["file"]),
    }
    for key, (ours, theirs) in pairs.items():
        if ours != theirs:
            errors.append(f"binary-manifest.json: '{key}' diverge do game.toml")
    return errors


def forbidden_paths(paths: list[str]) -> list[str]:
    errors = []
    for rel in paths:
        path = Path(rel)
        if (path.suffix.lower() in FORBIDDEN_SUFFIXES or BOOT_ELF_NAME.match(path.name)
                or GENERATED_NAME.search(path.name) or FORBIDDEN_DIRS & set(path.parts[:-1])):
            errors.append(f"arquivo protegido ou gerado no git: {rel}")
    return errors


def check_tracked(root: Path) -> list[str]:
    # Inclui o que esta no indice e o que seria adicionado por um `git add .`.
    out = subprocess.run(
        ["git", "-C", str(root), "ls-files", "-z", "--cached", "--others", "--exclude-standard"],
        check=True, capture_output=True,
    ).stdout.decode("utf-8")
    return forbidden_paths([p for p in out.split("\0") if p])


def check_status(root: Path) -> list[str]:
    count = len((root / "docs/STATUS.md").read_text(encoding="utf-8").splitlines())
    if count > STATUS_MAX_LINES:
        return [f"docs/STATUS.md tem {count} linhas (maximo {STATUS_MAX_LINES})"]
    return []


def differential_tests(root: Path) -> list[Path]:
    folder = root / "tests/differential"
    return sorted(p for p in folder.rglob("*") if p.suffix in {".py", ".cpp", ".ps1"})


def check_oracle(files: list[Path]) -> list[str]:
    return [f"{p}: teste diferencial sem referencia a oraculo independente"
            for p in files if not ORACLE_REF.search(p.read_text(encoding="utf-8", errors="replace"))]


def sha256_of(path: Path) -> str:
    with path.open("rb") as handle:
        return hashlib.file_digest(handle, "sha256").hexdigest()


def check_dump(root: Path, dump: Path) -> list[str]:
    manifest = json.loads((root / "docs/binary-manifest.json").read_text(encoding="utf-8"))
    errors = []
    for entry in manifest["files"]:
        path = dump / entry["name"]
        if not path.is_file():
            errors.append(f"dump: falta {entry['name']}")
        elif path.stat().st_size != entry["size"]:
            errors.append(f"dump: {entry['name']} com tamanho {path.stat().st_size}, esperado {entry['size']}")
        elif (found := sha256_of(path)) != entry["sha256"]:
            errors.append(f"dump: {entry['name']} com sha256 desconhecido {found}")
    return errors


def setup_logging(root: Path) -> None:
    (root / "logs").mkdir(exist_ok=True)
    stamp = dt.datetime.now().strftime("%Y%m%d_%H%M%S")
    logging.basicConfig(
        level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s",
        handlers=[logging.StreamHandler(),
                  logging.FileHandler(root / f"logs/check_{stamp}.log", encoding="utf-8")],
    )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--dump", type=Path, help="pasta com os arquivos extraidos (padrao: work/)")
    args = parser.parse_args()
    setup_logging(ROOT)

    dump = args.dump or ROOT / "work"
    tests = differential_tests(ROOT)
    checks = [
        ("manifest", lambda: check_manifest(ROOT)),
        ("tracked", lambda: check_tracked(ROOT)),
        ("status", lambda: check_status(ROOT)),
        ("oracle", (lambda: check_oracle(tests)) if tests else None),
        # --dump explicito que nao existe e' falha; sem --dump e sem work/ e' SKIP.
        ("dump", (lambda: check_dump(ROOT, dump)) if args.dump or dump.is_dir() else None),
    ]
    failed = skipped = 0
    for name, run in checks:
        if run is None:
            skipped += 1
            log.warning("SKIP %s: nada para verificar nesta arvore", name)
            continue
        errors = run()
        failed += bool(errors)
        for error in errors:
            log.error("FAIL %s: %s", name, error)
        if not errors:
            log.info("OK   %s", name)
    log.info("resultado: %d falha(s), %d pulado(s)", failed, skipped)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
