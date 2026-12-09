#!/usr/bin/env python3
"""Comando unico do projeto: python -I tools/make.py <setup|lifter|inventory|gen|diff|build|run|verify|frame|check> [--source <iso>] [--seconds N] [--samples N] [--pad <roteiro>]

setup  clona/fixa o PS2Recomp e valida o dump
lifter aplica as nossas alteracoes numa copia do PS2Recomp e compila as ferramentas em build/lifter
inventory analisa o ELF do zero (precisa de GHIDRA_INSTALL_DIR) e mede a cobertura de .text
gen    levanta o ELF para generated/ duas vezes e compara
diff   oraculo diferencial (saida 0 completo, 1 divergencia, 2 com lacunas)
build  compila o codigo levantado e o runtime com /fp:strict
run    extrai o disco para work/disc e executa o port por --seconds segundos, com relatorio
verify captura ate' --samples funcoes no port e as reexecuta no PCSX2 (saida 0 igual, 1 divergiu, 2 SKIP)
frame  primeiro quadro do port x framebuffer do PCSX2 (saida 0 igual, 1 diferente, 2 SKIP)
check  testes + gates estaticos + dump (se informado)
Saida: 0 sem falhas (SKIP = nao verificado), 1 com falha. Log em logs/.
"""
from __future__ import annotations

import argparse
import datetime as dt
import json
import logging
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import build_runtime  # noqa: E402
import check_no_drift  # noqa: E402
import compare_frame  # noqa: E402
import dump  # noqa: E402
import generate  # noqa: E402
import inventory  # noqa: E402
import pad_script  # noqa: E402
import patch_lifter  # noqa: E402
import run_game  # noqa: E402
import verify_functions  # noqa: E402

log = logging.getLogger("make")


def find_source(argument: str | None) -> Path | None:
    """--source > GHOST_ISO > source.local (ignorado pelo git)."""
    local = ROOT / "source.local"
    value = argument or os.environ.get("GHOST_ISO")
    if not value and local.is_file():
        value = local.read_text(encoding="utf-8").strip()
    return Path(value) if value else None


def fetch_lifter() -> None:
    lock = json.loads((ROOT / "docs/lifter.lock.json").read_text(encoding="utf-8"))
    path = ROOT / lock["path"]
    if not (path / ".git").exists():
        subprocess.run(["git", "clone", lock["url"], str(path)], check=True)
    subprocess.run(["git", "-C", str(path), "checkout", "--detach", lock["commit"]], check=True)


def build_lifter() -> int:
    """Compila so as ferramentas do lifter (analisador e recompilador), fora de third_party/."""
    vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
    install = Path(subprocess.run(
        [str(vswhere), "-latest", "-products", "*", "-property", "installationPath"],
        check=True, capture_output=True, text=True).stdout.strip())
    vcvars = install / "VC/Auxiliary/Build/vcvars64.bat"
    cmake = install / "Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe"
    source = patch_lifter.stage_lifter(ROOT)
    out = ROOT / "build/lifter"
    out.mkdir(parents=True, exist_ok=True)
    cache = out / "CMakeCache.txt"
    if cache.is_file() and source.as_posix() not in cache.read_text(encoding="utf-8", errors="replace"):
        cache.unlink()  # cache de outra arvore de fontes: o CMake recusaria
        shutil.rmtree(out / "CMakeFiles", ignore_errors=True)
    script = out / "build.bat"
    commands = [
        "@echo off",
        f'call "{vcvars}" || exit /b 1',
        f'"{cmake}" -S "{source}" -B "{out}" -G Ninja -DCMAKE_BUILD_TYPE=Release '
        "-DPS2X_BUILD_RUNTIME=OFF -DPS2X_BUILD_TEST=OFF -DPS2X_BUILD_STUDIO=OFF || exit /b 1",
        f'"{cmake}" --build "{out}" --target ps2_recomp ps2_analyzer || exit /b 1',
    ]
    script.write_text("\n".join(commands) + "\n", encoding="utf-8")
    log_path = ROOT / "logs/build_lifter.log"
    with log_path.open("w", encoding="utf-8") as stream:
        code = subprocess.run(["cmd", "/c", str(script)], stdout=stream, stderr=subprocess.STDOUT).returncode
    log.info("build do lifter: codigo %d, log em %s", code, log_path)
    return code


def verify_dump(source: Path) -> list[str]:
    if not source.is_file():
        return [f"dump nao encontrado: {source}"]
    manifest = json.loads((ROOT / "docs/binary-manifest.json").read_text(encoding="utf-8"))
    return dump.verify(source, manifest)


def unit_tests() -> list[str]:
    done = subprocess.run([sys.executable, "-B", "-m", "unittest", "discover", "-s", "tests/unit"],
                          cwd=ROOT, capture_output=True, text=True)
    log.info("%s", done.stderr.strip())
    return ["testes unitarios falharam"] if done.returncode else []


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("target", choices=["setup", "lifter", "inventory", "gen", "diff", "build", "run", "verify", "frame", "check"])
    parser.add_argument("--source", help="ISO original do jogo")
    parser.add_argument("--seconds", type=float, default=30, help="duracao dos alvos run, verify e frame")
    parser.add_argument("--samples", type=int, default=100, help="funcoes a capturar no alvo verify")
    parser.add_argument("--from-tick", type=int, default=0, help="alvo verify: so' amostra a partir deste tick de vsync")
    parser.add_argument("--pad", type=Path, help="roteiro de botoes por tick de vsync (alvos run e verify)")
    args = parser.parse_args()
    (ROOT / "logs").mkdir(exist_ok=True)
    if args.pad:
        os.environ["GHOST_PAD_SCRIPT"] = str(pad_script.compile_script(args.pad.resolve(), ROOT / "work/pad.txt"))
    else:
        os.environ.pop("GHOST_PAD_SCRIPT", None)
    stamp = dt.datetime.now().strftime("%Y%m%d_%H%M%S")
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s",
                        handlers=[logging.StreamHandler(), logging.FileHandler(
                            ROOT / f"logs/make_{args.target}_{stamp}.log", encoding="utf-8")])
    if args.target == "lifter":
        return 1 if build_lifter() else 0
    if args.target == "diff":
        python = ROOT / "work/venv/Scripts/python.exe"
        if not python.is_file():
            subprocess.run([sys.executable, "-m", "venv", str(ROOT / "work/venv")], check=True)
            subprocess.run([str(python), "-m", "pip", "install", "-q", "-r",
                            str(ROOT / "tests/differential/requirements.txt")], check=True)
        codes = [subprocess.run([str(python), "-I", str(test)]).returncode
                 for test in sorted((ROOT / "tests/differential").glob("test_*.py"))]
        log.info("codigos dos oraculos: %s", codes)
        if any(code not in (0, 2) for code in codes):
            return 1
        return max(codes, default=1)
    if args.target == "build":
        code, flags = build_runtime.build(ROOT, ROOT / f"logs/build_runtime_{stamp}.log")
        log.info("codigo %d, ponto flutuante %s", code, flags)
        return 0 if code == 0 and flags.get("fp_fast") == 0 else 1
    if args.target == "gen":
        first = generate.lift(ROOT, ROOT / f"logs/gen_{stamp}_1.log")
        second = generate.lift(ROOT, ROOT / f"logs/gen_{stamp}_2.log")
        log.info("arquivos %d, digest %s, deterministico: %s", first[1], first[0], first == second)
        return 0 if first == second and first[1] else 1
    source = find_source(args.source)
    if args.target == "inventory":
        if not source or (errors := verify_dump(source)):
            log.error("dump ausente ou invalido: %s", errors if source else "use --source")
            return 1
        report = inventory.run(ROOT, source, ROOT / f"logs/ghidra_{stamp}.log")
        log.info("%s", json.dumps(report))
        return 0
    if args.target == "run":
        if not source or not source.is_file():
            log.error("dump ausente: use --source")
            return 1
        manifest = json.loads((ROOT / "docs/binary-manifest.json").read_text(encoding="utf-8"))
        report = run_game.run(ROOT, source, manifest, args.seconds, ROOT / f"logs/run_{stamp}.log")
        log.info("%s", json.dumps(report))
        return 0
    if args.target == "verify":
        if not source or not source.is_file():
            log.error("dump ausente: use --source")
            return 1
        manifest = json.loads((ROOT / "docs/binary-manifest.json").read_text(encoding="utf-8"))
        log.info("captura: %s", json.dumps(verify_functions.capture(
            source, manifest, args.samples, args.seconds, ROOT / f"logs/run_{stamp}.log", args.from_tick)))
        return verify_functions.main()
    if args.target == "frame":
        if not source or not source.is_file():
            log.error("dump ausente: use --source")
            return 1
        manifest = json.loads((ROOT / "docs/binary-manifest.json").read_text(encoding="utf-8"))
        return compare_frame.run(source, manifest, args.seconds, ROOT / f"logs/run_{stamp}.log")
    if args.target == "setup":
        if not source:
            log.error("informe o dump: --source <iso>")
            return 1
        fetch_lifter()
        (ROOT / "source.local").write_text(f"{source.resolve()}\n", encoding="utf-8")

    has_tests = bool(check_no_drift.sources(ROOT / "tests/differential"))
    gates = [
        ("tests", unit_tests),
        ("tracked", lambda: check_no_drift.tracked(ROOT)),
        ("lifter", lambda: check_no_drift.lifter(ROOT)),
        ("status", lambda: check_no_drift.status_size(ROOT)),
        ("determinism", lambda: check_no_drift.determinism(ROOT)),
        ("oracle", (lambda: check_no_drift.oracle(ROOT)) if has_tests else None),
        ("dump", (lambda: verify_dump(source)) if source else None),
    ]
    failed = 0
    for name, run in gates:
        if run is None:
            log.warning("SKIP %s: nada para verificar", name)
            continue
        errors = run()
        failed += bool(errors)
        for error in errors:
            log.error("FAIL %s: %s", name, error)
        if not errors:
            log.info("OK   %s", name)
    log.info("resultado: %d falha(s)", failed)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
