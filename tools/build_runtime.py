"""Compila o codigo levantado + runtime do lifter, numa copia em work/, com ponto flutuante estrito."""
from __future__ import annotations

import json
import os
import shutil
import subprocess
from pathlib import Path

import patch_lifter
from patch_lifter import replace_exact

FAST_LINE = "/fp:fast # fast math (graphics friendly)"
# Extensoes GCC/Clang que o MSVC nao aceita no lifter fixado: (arquivo, texto, troca, ocorrencias esperadas).
# Sem geracao de codigo no link: com /GL + /LTCG o link.exe estoura a pilha sobre o codigo levantado.
NO_LTCG = ["/GL # whole program opt", "/LTCG # link-time code generation"]
MSVC_FIXES = [
    ("src/lib/gs/gs_cpu_backend.cpp", "__attribute__((always_inline)) inline", "__forceinline", 8),
    ("src/lib/gs/ps2_gs_memory.cpp", "__attribute__((flatten)) ", "", 2),
]
JOBS = 8  # cada cl.exe de um lote grande passa de 1 GB de RAM


def stage(root: Path) -> Path:
    """Copia limpa do lifter fixado + generated/. third_party/ nunca e' alterado."""
    lock = json.loads((root / "docs/lifter.lock.json").read_text(encoding="utf-8"))
    source = root / "work/runtime-src"
    shutil.rmtree(source, ignore_errors=True)
    shutil.copytree(root / lock["path"], source, ignore=shutil.ignore_patterns(".git"))
    runtime = source / "ps2xRuntime"
    replace_exact(runtime / "cmake/ReleaseMode.cmake", FAST_LINE, "/fp:strict")
    patch_lifter.patch_runtime(root, runtime)
    patch_lifter.patch_guest_fp_mode(root, runtime)
    patch_lifter.patch_empty_dma_chain(runtime)
    patch_lifter.patch_verify(root, runtime)
    patch_lifter.patch_frame_dump(root, runtime)
    patch_lifter.patch_pad_script(root, runtime)
    patch_lifter.patch_pad_mode_table(runtime)
    patch_lifter.patch_hle_pools(runtime)
    for line in NO_LTCG:
        replace_exact(runtime / "cmake/ReleaseMode.cmake", line, "")
    for name, old, new, expected in MSVC_FIXES:
        replace_exact(runtime / name, old, new, expected)
    generated = root / "generated"
    if not (generated / "register_functions.cpp").is_file():
        raise RuntimeError("generated/ vazio: rode `make.py gen`")
    for path in generated.iterdir():
        folder = runtime / ("include" if path.suffix == ".h" else "src/runner")
        shutil.copy2(path, folder / path.name)
    return source


def float_flags(database: Path) -> dict:
    """Conta, no compile_commands.json, o modo de ponto flutuante de cada unidade."""
    commands = [entry["command"] for entry in json.loads(database.read_text(encoding="utf-8"))]
    return {"units": len(commands),
            "fp_fast": sum("/fp:fast" in c for c in commands),
            "fp_strict": sum("/fp:strict" in c for c in commands)}


def build(root: Path, log_path: Path) -> tuple[int, dict]:
    source = stage(root)
    out = root / "build/runtime"
    out.mkdir(parents=True, exist_ok=True)
    vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
    install = Path(subprocess.run(
        [str(vswhere), "-latest", "-products", "*", "-property", "installationPath"],
        check=True, capture_output=True, text=True).stdout.strip())
    cmake = install / "Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe"
    script = out / "build.bat"
    script.write_text("\n".join([
        "@echo off",
        f'call "{install / "VC/Auxiliary/Build/vcvars64.bat"}" || exit /b 1',
        f'"{cmake}" -S "{source}" -B "{out}" -G Ninja -DCMAKE_BUILD_TYPE=Release -DPS2X_BUILD_RECOMP=OFF '
        "-DPS2X_ENABLE_LTO=OFF -DPS2X_BUILD_ANALYZER=OFF -DPS2X_BUILD_TEST=OFF -DPS2X_BUILD_STUDIO=OFF || exit /b 1",
        f'"{cmake}" --build "{out}" --target ps2EntryRunner --parallel {JOBS} || exit /b 1',
    ]) + "\n", encoding="utf-8")
    with log_path.open("w", encoding="utf-8", errors="replace") as stream:
        code = subprocess.run(["cmd", "/c", str(script)], stdin=subprocess.DEVNULL,
                              stdout=stream, stderr=subprocess.STDOUT).returncode
    database = out / "compile_commands.json"
    return code, float_flags(database) if database.is_file() else {}
