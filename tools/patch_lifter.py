"""Alteracoes nossas sobre o lifter fixado, sempre numa COPIA e ancoradas com contagem exata.
third_party/ fica intocado (gate "lifter" do check)."""
from __future__ import annotations

import json
import shutil
from pathlib import Path

HOOK_ANCHOR = """    std::string CodeGenerator::translateMMIInstruction(const Instruction &inst)
    {
"""
HOOK = HOOK_ANCHOR + """        if (std::string replaced = ghostMmiOverride(inst); !replaced.empty())
            return replaced;
"""
INCLUDE_ANCHOR = '#include "ps2_runtime_calls.h"\n'
MACROS_END = "#endif // PS2_RUNTIME_MACROS_H"


def replace_exact(path: Path, old: str, new: str, expected: int = 1) -> None:
    text = path.read_text(encoding="utf-8")
    if (count := text.count(old)) != expected:
        raise ValueError(f"{path}: esperava {expected} ocorrencia(s) de '{old}', achei {count}")
    path.write_text(text.replace(old, new), encoding="utf-8", newline="\n")


def copy_upstream(root: Path, name: str) -> Path:
    lock = json.loads((root / "docs/lifter.lock.json").read_text(encoding="utf-8"))
    target = root / "work" / name
    shutil.rmtree(target, ignore_errors=True)
    shutil.copytree(root / lock["path"], target, ignore=shutil.ignore_patterns(".git"))
    return target


def patch_runtime(root: Path, runtime: Path) -> None:
    """O C++ emitido pelo lifter alterado chama ghost_mmi:: pelos macros do runtime."""
    shutil.copy2(root / "src/ee/ghost_mmi.h", runtime / "include/ghost_mmi.h")
    replace_exact(runtime / "include/ps2_runtime_macros.h", MACROS_END, f'#include "ghost_mmi.h"\n\n{MACROS_END}')


def stage_lifter(root: Path) -> Path:
    source = copy_upstream(root, "lifter-src")
    library = source / "ps2xRecomp/src/lib"
    shutil.copy2(root / "src/lifter/ghost_mmi_override.h", library / "ghost_mmi_override.h")
    generator = library / "code_generator.cpp"
    replace_exact(generator, INCLUDE_ANCHOR, INCLUDE_ANCHOR + '#include "ghost_mmi_override.h"\n')
    replace_exact(generator, HOOK_ANCHOR, HOOK)
    patch_runtime(root, source / "ps2xRuntime")
    return source
