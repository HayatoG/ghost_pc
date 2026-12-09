"""PCSX2 (modo interpretador) como referencia, usado como caixa-preta: um ELF de teste nosso executa as
instrucoes no EE emulado e os resultados sao lidos da memoria pelo protocolo PINE.

Configuracao (nada e' alterado na instalacao original; ela e' copiada para work/pcsx2):
  GHOST_PCSX2  pasta do PCSX2 (com pcsx2-qt.exe)
  GHOST_BIOS   arquivo de BIOS do usuario
"""
from __future__ import annotations

import os
import shutil
import socket
import struct
import subprocess
import time
from pathlib import Path

CODE, INPUT, OUTPUT, DONE = 0x00100000, 0x00400000, 0x00800000, 0x00F00000
WINDOW = 0x00E00000  # janela de 16 bytes dos testes de memoria
MAGIC = 0x600DF00D
IN_STRIDE, OUT_STRIDE = 40, 24  # rs rt rd hi lo  ->  rd hi lo
PINE_PORT = 28011
PAGE = 0x1000

SETTINGS = """[UI]
SettingsVersion = 1
SetupWizardIncomplete = false
ConfirmShutdown = false
StartFullscreen = false

[Folders]
Bios = {bios_dir}

[Filenames]
BIOS = {bios_name}

[EmuCore]
EnablePINE = true
PINESlot = {port}
EnableFastBoot = true

[EmuCore/CPU/Recompiler]
EnableEE = false
EnableIOP = false
EnableVU0 = false
EnableVU1 = false
EnableEECache = false

[EmuCore/GS]
Renderer = 11
"""


def _i(op: int, rs: int, rt: int, imm: int) -> int:
    return (op << 26) | (rs << 21) | (rt << 16) | (imm & 0xFFFF)


def _li(reg: int, value: int) -> list[int]:
    return [_i(0x0F, 0, reg, value >> 16), _i(0x0D, reg, reg, value)]


def program(groups: list[tuple[int, int]]) -> list[int]:
    """Codigo do ELF: um laco por (palavra, numero de vetores), consumindo INPUT e enchendo OUTPUT."""
    s0, s1, s2, t0 = 16, 17, 18, 8
    code = _li(s0, INPUT) + _li(s1, OUTPUT)
    for word, count in groups:
        code += _li(s2, count)
        loop = len(code)
        code += [_i(0x37, s0, 4, 0), _i(0x37, s0, 5, 8), _i(0x37, s0, 6, 16),   # ld a0/a1/a2
                 _i(0x37, s0, t0, 24), (t0 << 21) | 0x11,                        # ld; mthi
                 _i(0x37, s0, t0, 32), (t0 << 21) | 0x13,                        # ld; mtlo
                 word,
                 _i(0x3F, s1, 6, 0),                                             # sd a2
                 (t0 << 11) | 0x10, _i(0x3F, s1, t0, 8),                         # mfhi; sd
                 (t0 << 11) | 0x12, _i(0x3F, s1, t0, 16),                        # mflo; sd
                 _i(0x09, s0, s0, IN_STRIDE), _i(0x09, s1, s1, OUT_STRIDE), _i(0x09, s2, s2, -1)]
        code += [_i(0x05, s2, 0, loop - (len(code) + 1)), 0]                     # bne s2, zero, loop; nop
    return code + _epilogue()


def _epilogue() -> list[int]:
    return _li(8, DONE) + _li(9, MAGIC) + [_i(0x2B, 8, 9, 0), _i(0x04, 0, 0, -1), 0]  # sw magic; b .


def _por_zero(rd: int) -> int:  # POR rd, $0, $0: zera os 128 bits
    return (0x1C << 26) | (rd << 11) | (0x12 << 6) | 0x29


def memory_program(groups: list[tuple[int, int]]) -> list[int]:
    """Um laco por palavra de load/store. Entrada por vetor: rt, rd, 16 bytes; saida: rd, 16 bytes.
    $4 = meio da janela (base), $5 = fonte de store, $6 = destino de load."""
    s0, s1, s2, s3, t0 = 16, 17, 18, 19, 8
    code = _li(s0, INPUT) + _li(s1, OUTPUT) + _li(s3, WINDOW)
    for word, count in groups:
        code += _li(s2, count)
        loop = len(code)
        code += [_i(0x37, s0, t0, 16), _i(0x3F, s3, t0, 0), _i(0x37, s0, t0, 24), _i(0x3F, s3, t0, 8),
                 _por_zero(5), _por_zero(6),   # metade alta definida (ld nao a altera)
                 _i(0x09, s3, 4, 8), _i(0x37, s0, 5, 0), _i(0x37, s0, 6, 8),
                 word,
                 _i(0x3F, s1, 6, 0), _i(0x37, s3, t0, 0), _i(0x3F, s1, t0, 8),
                 _i(0x37, s3, t0, 8), _i(0x3F, s1, t0, 16),
                 _i(0x09, s0, s0, 32), _i(0x09, s1, s1, OUT_STRIDE), _i(0x09, s2, s2, -1)]
        code += [_i(0x05, s2, 0, loop - (len(code) + 1)), 0]
    return code + _epilogue()


FPU_IN_STRIDE, FPU_OUT_STRIDE = 20, 16  # fs ft fd acc fcr31  ->  fd acc fcr31 (0)


def _fpu_s(funct: int, ft: int, fs: int, fd: int) -> int:
    return (0x11 << 26) | (0x10 << 21) | (ft << 16) | (fs << 11) | (fd << 6) | funct


def fpu_program(groups: list[tuple[int, int]]) -> list[int]:
    """Um laco por palavra COP1: fs=$f1, ft=$f2, fd=$f3. ACC entra por MULA.S x 1.0 e sai por MADD.S + 0*0
    (por isso um ACC sem expoente e' lido como +0)."""
    s0, s1, s2, t0 = 16, 17, 18, 8
    lwc1, swc1 = 0x31, 0x39
    code = _li(s0, INPUT) + _li(s1, OUTPUT)
    code += _li(t0, 0x3F800000) + [(0x11 << 26) | (4 << 21) | (t0 << 16) | (5 << 11),   # mtc1 $f5 = 1.0
                                   (0x11 << 26) | (4 << 21) | (6 << 11)]                # mtc1 $f6 = 0.0
    for word, count in groups:
        code += _li(s2, count)
        loop = len(code)
        code += [_i(lwc1, s0, 1, 0), _i(lwc1, s0, 2, 4), _i(lwc1, s0, 4, 12), _fpu_s(0x1A, 5, 4, 0),
                 _i(lwc1, s0, 3, 8), _i(0x23, s0, t0, 16), (0x11 << 26) | (6 << 21) | (t0 << 16) | (31 << 11), 0,
                 word, 0,
                 (0x11 << 26) | (2 << 21) | (t0 << 16) | (31 << 11), 0,                  # cfc1 t0, $31
                 _i(swc1, s1, 3, 0), _fpu_s(0x1C, 6, 6, 7), _i(swc1, s1, 7, 4),
                 _i(0x2B, s1, t0, 8), _i(0x2B, s1, 0, 12),
                 _i(0x09, s0, s0, FPU_IN_STRIDE), _i(0x09, s1, s1, FPU_OUT_STRIDE), _i(0x09, s2, s2, -1)]
        code += [_i(0x05, s2, 0, loop - (len(code) + 1)), 0]
    return code + _epilogue()


MMI_IN_STRIDE, MMI_OUT_STRIDE = 80, 48  # rs rt rd hi lo (128 bits)  ->  rd hi lo


def mmi_program(groups: list[tuple[int, int]]) -> list[int]:
    """Um laco por palavra MMI: rs=$4, rt=$5, rd=$6 e HI/LO de 128 bits (PMTHI/PMTLO, PMFHI/PMFLO)."""
    s0, s1, s2, t0 = 16, 17, 18, 8
    lq, sq, mmi = 0x1E, 0x1F, 0x1C << 26
    code = _li(s0, INPUT) + _li(s1, OUTPUT)
    for word, count in groups:
        code += _li(s2, count)
        loop = len(code)
        code += [_i(lq, s0, t0, 48), mmi | (t0 << 21) | (8 << 6) | 0x29,      # pmthi
                 _i(lq, s0, t0, 64), mmi | (t0 << 21) | (9 << 6) | 0x29,      # pmtlo
                 _i(lq, s0, 4, 0), _i(lq, s0, 5, 16), _i(lq, s0, 6, 32),
                 word,
                 _i(sq, s1, 6, 0),
                 mmi | (t0 << 11) | (8 << 6) | 0x09, _i(sq, s1, t0, 16),      # pmfhi
                 mmi | (t0 << 11) | (9 << 6) | 0x09, _i(sq, s1, t0, 32),      # pmflo
                 _i(0x09, s0, s0, MMI_IN_STRIDE), _i(0x09, s1, s1, MMI_OUT_STRIDE), _i(0x09, s2, s2, -1)]
        code += [_i(0x05, s2, 0, loop - (len(code) + 1)), 0]
    return code + _epilogue()


VU_IN_STRIDE, VU_OUT_STRIDE = 80, 48  # vf1 vf2 vf3 ACC (128) q i  ->  vf3 ACC (128) q mac clip status


def vu_special(index: int, dest: int, ft: int, fs: int) -> int:
    """Palavra COP2 do grupo estendido (special2): indice de 7 bits repartido entre fd e funct."""
    return (0x12 << 26) | (1 << 25) | (dest << 21) | (ft << 16) | (fs << 11) | ((index >> 2) << 6) | 0x3C | (index & 3)


def vu_upper(funct: int, dest: int, ft: int, fs: int, fd: int) -> int:
    return (0x12 << 26) | (1 << 25) | (dest << 21) | (ft << 16) | (fs << 11) | (fd << 6) | funct


def vu_program(groups: list[tuple[int, int]]) -> list[int]:
    """Um laco por palavra COP2: fontes vf1/vf2, destino vf3. ACC entra por VMULA x 1 e sai por VMADD + 0*0
    (um ACC sem expoente e' lido como +0)."""
    s0, s1, s2, t0 = 16, 17, 18, 8
    lqc2, sqc2 = 0x36, 0x3E

    def transfer(kind: int, rt: int, rd: int) -> int:  # 2 = CFC2, 6 = CTC2
        return (0x12 << 26) | (kind << 21) | (rt << 16) | (rd << 11)

    nop = vu_special(0x2F, 0, 0, 0)
    code = _li(s0, INPUT) + _li(s1, OUTPUT)
    code += [vu_upper(0x13, 0xF, 0, 0, 5),   # vmaxw vf5, vf0, vf0w  -> (1,1,1,1)
             vu_upper(0x2C, 0xF, 0, 0, 7)]   # vsub  vf7, vf0, vf0   -> (0,0,0,0)
    for word, count in groups:
        code += _li(s2, count)
        loop = len(code)
        code += [_i(lqc2, s0, 1, 0), _i(lqc2, s0, 2, 16), _i(lqc2, s0, 4, 48),
                 vu_special(0x2A, 0xF, 5, 4), nop, nop, nop,              # vmula ACC = vf4 * 1
                 _i(lqc2, s0, 3, 32),
                 _i(0x23, s0, t0, 64), transfer(6, t0, 22), _i(0x23, s0, t0, 68), transfer(6, t0, 21),
                 transfer(6, 0, 18), transfer(6, 0, 16), nop, nop, nop,
                 word, vu_special(0x3B, 0, 0, 0), nop, nop, nop, nop,     # vwaitq
                 _i(sqc2, s1, 3, 0),
                 transfer(2, t0, 22), _i(0x2B, s1, t0, 32), transfer(2, t0, 17), _i(0x2B, s1, t0, 36),
                 transfer(2, t0, 18), _i(0x2B, s1, t0, 40), transfer(2, t0, 16), _i(0x2B, s1, t0, 44),
                 vu_upper(0x29, 0xF, 7, 7, 6), nop, nop, nop,             # vmadd vf6 = ACC + 0*0
                 _i(sqc2, s1, 6, 16),
                 _i(0x09, s0, s0, VU_IN_STRIDE), _i(0x09, s1, s1, VU_OUT_STRIDE), _i(0x09, s2, s2, -1)]
        code += [_i(0x05, s2, 0, loop - (len(code) + 1)), 0]
    return code + _epilogue()


def elf(segments: list[tuple[int, bytes]]) -> bytes:
    """ELF32 little-endian MIPS minimo com um PT_LOAD por segmento; entrada no primeiro.
    Cada segmento comeca num multiplo de PAGE no arquivo: desalinhado, o carregador (via host:) perde bytes."""
    header_size, phdr_size = 52, 32
    start = header_size + phdr_size * len(segments)
    headers, body = b"", b""
    for address, data in segments:
        body += bytes(-(start + len(body)) % PAGE)
        headers += struct.pack("<8I", 1, start + len(body), address, address, len(data), len(data), 7, PAGE)
        body += data
    ident = b"\x7fELF\x01\x01\x01" + bytes(9)
    header = ident + struct.pack("<HHIIIIIHHHHHH", 2, 8, 1, segments[0][0], header_size, 0, 0x20924001,
                                 header_size, phdr_size, len(segments), 40, 0, 0)
    return header + headers + body


def _recv(sock: socket.socket, size: int) -> bytes:
    data = b""
    while len(data) < size:
        block = sock.recv(size - len(data))
        if not block:
            raise ConnectionError("PINE fechou a conexao")
        data += block
    return data


def pine_read64(sock: socket.socket, addresses: range) -> bytes:
    """Le uma faixa de memoria do EE em lotes de MsgRead64 (opcode 3)."""
    out = bytearray()
    for start in range(0, len(addresses), 4000):
        batch = addresses[start:start + 4000]
        body = b"".join(struct.pack("<BI", 3, a) for a in batch)
        sock.sendall(struct.pack("<I", len(body) + 4) + body)
        size = struct.unpack("<I", _recv(sock, 4))[0]
        reply = _recv(sock, size - 4)
        if reply[0] != 0 or len(reply) != 1 + 8 * len(batch):
            raise ConnectionError(f"resposta PINE inesperada ({len(reply)} bytes, codigo {reply[0]})")
        out += reply[1:]
    return bytes(out)


def available() -> bool:
    return bool(os.environ.get("GHOST_PCSX2") and os.environ.get("GHOST_BIOS"))


def prepare(root: Path) -> Path:
    """Copia o PCSX2 e a BIOS para work/pcsx2 e grava a configuracao do interpretador."""
    source, bios = Path(os.environ["GHOST_PCSX2"]), Path(os.environ["GHOST_BIOS"])
    local = root / "work/pcsx2"
    if not (local / "pcsx2-qt.exe").is_file():
        shutil.copytree(source, local, ignore=shutil.ignore_patterns("logs", "cache", "memcards", "sstates", "inis"))
    # O PCSX2 grava arquivos ao lado da BIOS (.nvm/.mec): ele recebe uma copia, nunca a pasta do usuario.
    (local / "bios").mkdir(exist_ok=True)
    for part in bios.parent.glob(bios.stem + ".*"):
        if not (local / "bios" / part.name).is_file():
            shutil.copy2(part, local / "bios" / part.name)
    bios = local / "bios" / bios.name
    (local / "inis").mkdir(exist_ok=True)
    (local / "portable.ini").touch()
    (local / "inis/PCSX2.ini").write_text(
        SETTINGS.format(bios_dir=bios.parent, bios_name=bios.name, port=PINE_PORT), encoding="utf-8")
    return local


def run(root: Path, groups: list[tuple[int, int]], inputs: bytes, timeout: float = 300,
        build_program=program, out_stride: int = OUT_STRIDE, extra=()) -> bytes:
    """Executa o ELF no PCSX2 e devolve a area de saida."""
    local = prepare(root)
    words = build_program(groups)
    image = root / "work/ee_oracle.elf"
    image.write_bytes(elf([(CODE, struct.pack(f"<{len(words)}I", *words)), (INPUT, inputs), *extra]))
    total = sum(count for _, count in groups) * out_stride
    with socket.socket() as probe:
        if probe.connect_ex(("127.0.0.1", PINE_PORT)) == 0:
            raise RuntimeError("ja existe um servidor PINE na porta: feche o outro PCSX2")
    emulator = subprocess.Popen([str(local / "pcsx2-qt.exe"), "-batch", "-nogui", "-elf", str(image)], cwd=local)
    try:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if emulator.poll() is not None:
                raise RuntimeError(f"PCSX2 saiu com codigo {emulator.returncode}")
            try:
                with socket.create_connection(("127.0.0.1", PINE_PORT), timeout=10) as sock:
                    while time.monotonic() < deadline:
                        if struct.unpack("<Q", pine_read64(sock, range(DONE, DONE + 8, 8)))[0] == MAGIC:
                            return pine_read64(sock, range(OUTPUT, OUTPUT + (total + 7) // 8 * 8, 8))[:total]
                        time.sleep(1)
            except OSError:
                time.sleep(1)
        raise TimeoutError("o ELF de teste nao terminou no prazo")
    finally:
        emulator.kill()
        emulator.wait()
