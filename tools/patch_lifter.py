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
SPECIAL_ANCHOR = """    std::string CodeGenerator::translateSpecialInstruction(const Instruction &inst)
    {
"""
SPECIAL_HOOK = SPECIAL_ANCHOR + """        if (std::string replaced = ghostSpecialOverride(inst); !replaced.empty())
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


# Q8: pontos do runtime que alimentam src/verify/ghost_verify.h. (trecho original, linha acrescentada)
VERIFY_DISPATCH = """    const uint32_t entryPc = ctx->pc;
    targetFn(rdram, ctx, this);
"""
VERIFY_SCOPE = """    const uint32_t entryPc = ctx->pc;
    ghost_verify::Scope<R5900Context> verify(rdram, m_memory.getScratchpad(), *ctx, targetPc, fallthroughPc,
                                           eeScheduler().currentVSyncTick());
    targetFn(rdram, ctx, this);
    verify.finish(*ctx);
"""
_ACCESS = [(f"{kind} PS2Runtime::{name}(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr", tail, "ghost_verify::io(vaddr);")
           for kind, name, tail in (("uint8_t", "Load8", ""), ("uint16_t", "Load16", ""), ("uint32_t", "Load32", ""),
                                    ("uint64_t", "Load64", ""), ("__m128i", "Load128", ""),
                                    ("void", "Store8", ", uint8_t value"), ("void", "Store16", ", uint16_t value"),
                                    ("void", "Store32", ", uint32_t value"), ("void", "Store64", ", uint64_t value"),
                                    ("void", "Store128", ", __m128i value"))]
VERIFY_HOOKS = [(head + tail + ")" + chr(10) + "{" + chr(10), line) for head, tail, line in _ACCESS] + [
    ("void PS2Runtime::handleSyscall(uint8_t *rdram, R5900Context *ctx, uint32_t encodedSyscallId)" + chr(10) + "{" + chr(10),
     'ghost_verify::taint("syscall");'),
    ("void PS2Runtime::executeVU0Microprogram(uint8_t *rdram, R5900Context *ctx, uint32_t address)" + chr(10) + "{" + chr(10),
     'ghost_verify::taint("microprograma VU0");'),
]
KICK_ANCHOR = "    constexpr uint32_t D_PCR = 0x1000E020u;" + chr(10)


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


# LQ/SQ/LQC2/SQC2: o EE ignora os 4 bits baixos do endereco; o runtime fixado lia desalinhado.
QUAD_OFFSET = "    const uint32_t offset = addr & PS2_RAM_MASK;\n"
QUAD_FIXED = "    const uint32_t offset = addr & PS2_RAM_MASK & ~15u; // acesso de 128 bits alinhado\n"
QUAD_READ = "static inline __m128i Ps2FastRead128(const uint8_t *rdram, uint32_t addr)\n{\n"
QUAD_WRITE = "static inline void Ps2FastWrite128(uint8_t *rdram, uint32_t addr, __m128i value)\n{\n"
QUAD_LOAD = "__m128i PS2Runtime::Load128(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr)\n{\n"
QUAD_STORE = "void PS2Runtime::Store128(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr, __m128i value)\n{\n"
QUAD_ALIGN = "    vaddr &= ~15u;\n"


def patch_quad_alignment(runtime: Path) -> None:
    """Alinha em 16 bytes os tres caminhos de acesso de 128 bits."""
    macros = runtime / "include/ps2_runtime_macros.h"
    for anchor in (QUAD_READ, QUAD_WRITE):
        replace_exact(macros, anchor + QUAD_OFFSET, anchor + QUAD_FIXED)
    source = runtime / "src/lib/ps2_runtime.cpp"
    for anchor in (QUAD_LOAD, QUAD_STORE):
        replace_exact(source, anchor, anchor + QUAD_ALIGN)


def patch_runtime(root: Path, runtime: Path) -> None:
    """O C++ emitido pelo lifter alterado chama ghost_mmi:: e ghost_vu0:: pelos macros do runtime."""
    for name in ("ghost_mmi.h", "ghost_vu0.h"):
        shutil.copy2(root / "src/ee" / name, runtime / "include" / name)
    replace_exact(runtime / "include/ps2_runtime_macros.h", MACROS_END,
                  f'#include "ghost_mmi.h"\n#include "ghost_vu0.h"\n\n{MACROS_END}')
    patch_quad_alignment(runtime)


def patch_guest_fp_mode(root: Path, runtime: Path) -> None:
    """A thread do jogo entra em arredondamento para zero antes de executar o guest."""
    shutil.copy2(root / "src/ee/ghost_fp_mode.h", runtime / "include/ghost_fp_mode.h")
    source = runtime / "src/lib/ps2_runtime.cpp"
    replace_exact(source, RUNTIME_INCLUDE, RUNTIME_INCLUDE + '#include "ghost_fp_mode.h"\n')
    replace_exact(source, GAME_THREAD, GAME_THREAD + "        ghost_set_guest_fp_mode();\n")


def patch_empty_dma_chain(runtime: Path) -> None:
    """O runtime so' concluia um DMA em cadeia que tivesse transferido dados."""
    replace_exact(runtime / "src/lib/ps2_memory.cpp", EMPTY_CHAIN_ANCHOR, EMPTY_CHAIN_FIX)


def patch_verify(root: Path, runtime: Path) -> None:
    """Q8: captura de funcoes, desligada sem GHOST_VERIFY_DIR."""
    shutil.copy2(root / "src/verify/ghost_verify.h", runtime / "include/ghost_verify.h")
    source = runtime / "src/lib/ps2_runtime.cpp"
    replace_exact(source, RUNTIME_INCLUDE, RUNTIME_INCLUDE + '#include "ghost_verify.h"' + chr(10))
    replace_exact(source, VERIFY_DISPATCH, VERIFY_SCOPE)
    for anchor, line in VERIFY_HOOKS:
        replace_exact(source, anchor, anchor + "    " + line + chr(10))
    replace_exact(source, KICK_ANCHOR, '    ghost_verify::taint("hardware");' + chr(10) + KICK_ANCHOR)


FRAME_INCLUDE = '#include "runtime/gs/gs_frontend.h"\n'
FRAME_ANCHOR = "            frame = m_backend->Present(request);\n"


def patch_frame_dump(root: Path, runtime: Path) -> None:
    """Q9: grava quadro e VRAM, desligada sem GHOST_FRAME_DUMP."""
    shutil.copy2(root / "src/verify/ghost_frame.h", runtime / "include/ghost_frame.h")
    source = runtime / "src/lib/gs/gs_frontend.cpp"
    replace_exact(source, FRAME_INCLUDE, FRAME_INCLUDE + '#include "ghost_frame.h"' + chr(10))
    replace_exact(source, FRAME_ANCHOR, FRAME_ANCHOR + "            ghost_frame::dump(request, frame, *m_backend);" + chr(10))


PAD_INCLUDE = '#include "Pad.h"\n'
PAD_ANCHOR = "            bool usedBackend = false;\n"
PAD_HOOK = """            if (ghost_pad::scripted())
            {
                state = PadInputState{};
                if (port == 0 && slot == 0)
                    state.buttons = ghost_pad::buttons(runtime->eeScheduler().currentVSyncTick());
                useOverride = true;
            }

"""


def patch_pad_script(root: Path, runtime: Path) -> None:
    """Q10: roteiro de botoes, desligado sem GHOST_PAD_SCRIPT."""
    shutil.copy2(root / "src/verify/ghost_pad.h", runtime / "include/ghost_pad.h")
    source = runtime / "src/lib/Kernel/Stubs/Pad.cpp"
    replace_exact(source, PAD_INCLUDE, PAD_INCLUDE + '#include "ghost_pad.h"' + chr(10))
    replace_exact(source, PAD_ANCHOR, PAD_HOOK + PAD_ANCHOR)


PAD_TABLE_ANCHOR = (
    "        case 4: // PAD_MODETABLE\n"
    "            if (index == -1)\n"
    "            {\n"
    "                setReturnS32(ctx, 1); // one available mode\n"
    "            }\n"
    "            else if (index == 0)\n"
    "            {\n"
    "                setReturnS32(ctx, currentId);\n"
    "            }\n"
    "            else\n"
    "            {\n"
    "                setReturnS32(ctx, 0);\n"
    "            }\n"
)
PAD_TABLE_FIX = (
    "        case 4: // PAD_MODETABLE\n"
    "            // DualShock 2: duas entradas fixas, digital e analogico, em qualquer modo atual.\n"
    "            if (index == -1)\n"
    "                setReturnS32(ctx, 2);\n"
    "            else if (index == 0)\n"
    "                setReturnS32(ctx, kPadTypeDigital);\n"
    "            else if (index == 1)\n"
    "                setReturnS32(ctx, kPadTypeDualShock);\n"
    "            else\n"
    "                setReturnS32(ctx, 0);\n"
)


def patch_pad_mode_table(runtime: Path) -> None:
    """O runtime listava so' o modo atual; o jogo nao achava o analogico (7) e ignorava os botoes.
    Referencia: PCSX2 2.8.2 com o PADMAN do disco informa 2 modos, [4, 7]."""
    replace_exact(runtime / "src/lib/Kernel/Stubs/Pad.cpp", PAD_TABLE_ANCHOR, PAD_TABLE_FIX)


# Areas que o HLE usa dentro da RAM do guest: (nome, endereco original, novo). Os originais ficam na memoria
# do jogo; os novos ficam na area do kernel (abaixo de 0x00100000), que o jogo nao usa.
HLE_POOLS = [("kRpcPacketPoolBase", "0x01F00000", "0x00080000"),
             ("kRpcServerPoolBase", "0x01F10000", "0x00090000"),
             ("kTlsPoolBase", "0x01F20000", "0x000A0000"),
             ("kBootModePoolBase", "0x01F30000", "0x000B0000")]
HLE_POOL_HEADER = "src/lib/Kernel/Syscalls/Helpers/State.h"


def pool_line(name: str, address: str) -> str:
    return f"static constexpr uint32_t {name} = {address};"


def patch_hle_pools(runtime: Path) -> None:
    """O jogo sobrescrevia um descritor RPC falso em 0x01F10280 e o HLE copiava 8 KB para o lixo lido dali."""
    for name, old, new in HLE_POOLS:
        replace_exact(runtime / HLE_POOL_HEADER, pool_line(name, old), pool_line(name, new))


def stage_lifter(root: Path) -> Path:
    source = copy_upstream(root, "lifter-src")
    library = source / "ps2xRecomp/src/lib"
    for name in ("ghost_mmi_override.h", "ghost_vu0_override.h", "ghost_vf0.h", "ghost_special_override.h"):
        shutil.copy2(root / "src/lifter" / name, library / name)
    generator = library / "code_generator.cpp"
    replace_exact(generator, INCLUDE_ANCHOR, INCLUDE_ANCHOR + '#include "ghost_mmi_override.h"\n#include "ghost_vu0_override.h"\n#include "ghost_vf0.h"\n#include "ghost_special_override.h"\n')
    replace_exact(generator, HOOK_ANCHOR, HOOK)
    replace_exact(generator, VU_ANCHOR, VU_HOOK)
    replace_exact(generator, SPECIAL_ANCHOR, SPECIAL_HOOK)
    for anchor in VF0_ANCHORS:
        call = anchor.removeprefix("return ").removesuffix(";")
        replace_exact(generator, anchor, f"return ghostKeepVf0(ghostVu0Flags(inst, {call}));")
    patch_runtime(root, source / "ps2xRuntime")
    return source
