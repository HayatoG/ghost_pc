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
VU_ANCHOR = """    std::string CodeGenerator::translateVUInstruction(const Instruction &inst)
    {
"""
VU_HOOK = VU_ANCHOR + """        if (std::string replaced = ghostVu0Override(inst); !replaced.empty())
            return replaced;
"""
EMPTY_CHAIN_ANCHOR = """                    // else if (channelBase == 0x10009000u)
                    // {

                    // }
"""
EMPTY_CHAIN_FIX = """                    else if (!stalled && (channelBase == 0x1000A000u || channelBase == 0x10009000u ||
                                          channelBase == 0x10008000u))
                    {
                        // Uma cadeia sem dados tambem termina e levanta a interrupcao no DMAC.
                        completeDmacChannel(channelBase, channelBase == 0x1000A000u ? 2u
                                                         : channelBase == 0x10009000u ? 1u
                                                                                      : 0u);
                    }
"""
VF0_ANCHORS = ("return InstructionTranslator(*this).translate(inst, {});",
               "return InstructionTranslator(*this).translate(inst, memoryHint);")
INCLUDE_ANCHOR = '#include "ps2_runtime_calls.h"\n'
MACROS_END = "#endif // PS2_RUNTIME_MACROS_H"
GAME_THREAD = 'ThreadNaming::SetCurrentThreadName("GameThread");\n'
RUNTIME_INCLUDE = '#include "ps2_runtime_macros.h"\n'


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
    """O C++ emitido pelo lifter alterado chama ghost_mmi:: e ghost_vu0:: pelos macros do runtime."""
    for name in ("ghost_mmi.h", "ghost_vu0.h"):
        shutil.copy2(root / "src/ee" / name, runtime / "include" / name)
    replace_exact(runtime / "include/ps2_runtime_macros.h", MACROS_END,
                  f'#include "ghost_mmi.h"\n#include "ghost_vu0.h"\n\n{MACROS_END}')


def patch_guest_fp_mode(root: Path, runtime: Path) -> None:
    """A thread do jogo entra em arredondamento para zero antes de executar o guest."""
    shutil.copy2(root / "src/ee/ghost_fp_mode.h", runtime / "include/ghost_fp_mode.h")
    source = runtime / "src/lib/ps2_runtime.cpp"
    replace_exact(source, RUNTIME_INCLUDE, RUNTIME_INCLUDE + '#include "ghost_fp_mode.h"\n')
    replace_exact(source, GAME_THREAD, GAME_THREAD + "        ghost_set_guest_fp_mode();\n")


def patch_empty_dma_chain(runtime: Path) -> None:
    """O runtime so' concluia um DMA em cadeia que tivesse transferido dados."""
    replace_exact(runtime / "src/lib/ps2_memory.cpp", EMPTY_CHAIN_ANCHOR, EMPTY_CHAIN_FIX)


def stage_lifter(root: Path) -> Path:
    source = copy_upstream(root, "lifter-src")
    library = source / "ps2xRecomp/src/lib"
    for name in ("ghost_mmi_override.h", "ghost_vu0_override.h", "ghost_vf0.h"):
        shutil.copy2(root / "src/lifter" / name, library / name)
    generator = library / "code_generator.cpp"
    replace_exact(generator, INCLUDE_ANCHOR, INCLUDE_ANCHOR + '#include "ghost_mmi_override.h"\n#include "ghost_vu0_override.h"\n#include "ghost_vf0.h"\n')
    replace_exact(generator, HOOK_ANCHOR, HOOK)
    replace_exact(generator, VU_ANCHOR, VU_HOOK)
    for anchor in VF0_ANCHORS:
        call = anchor.removeprefix("return ").removesuffix(";")
        replace_exact(generator, anchor, f"return ghostKeepVf0(ghostVu0Flags(inst, {call}));")
    patch_runtime(root, source / "ps2xRuntime")
    return source
