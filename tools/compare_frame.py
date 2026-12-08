"""Q9: primeiro quadro 1x do port x referencia do PCSX2 (caixa-preta, GS em software).

Port: quadro apresentado, gravado por src/verify/ghost_frame.h. Referencia: framebuffer lido da VRAM de um
savestate do PCSX2 (PSMCT24, FBP 0, FBW 10, o mesmo DISPFB do port). A tela comparada e' o menu de idioma,
que fica parado ate' haver entrada.
NAO COBERTO: DISPFB da referencia (suposto igual ao do port), alfa, saida de video (CRTC/entrelacado),
qualquer outra tela.
"""
from __future__ import annotations

import json
import os
import socket
import struct
import subprocess
import sys
import time
import zipfile
import zlib
from pathlib import Path

import run_game

ROOT = Path(__file__).resolve().parents[1]
VRAM_BYTES = 4 * 1024 * 1024
# GS.bin do savestate: posicao da VRAM achada casando blocos com a VRAM do port (PCSX2 2.8.2).
STATE_BYTES, STATE_VRAM = 4194813, 425
PINE_SAVE_STATE = 9
BLOCKS = ((0, 1, 4, 5, 16, 17, 20, 21), (2, 3, 6, 7, 18, 19, 22, 23),
          (8, 9, 12, 13, 24, 25, 28, 29), (10, 11, 14, 15, 26, 27, 30, 31))
COLUMNS = ((0, 1, 4, 5, 8, 9, 12, 13), (2, 3, 6, 7, 10, 11, 14, 15))


def address(x: int, y: int, fbw: int) -> int:
    """Byte do pixel (x, y) num framebuffer PSMCT32/24 com FBP 0."""
    page = (y // 32) * fbw + x // 64
    column = COLUMNS[y % 2][x % 8] + (y % 8) // 2 * 16
    return page * 8192 + BLOCKS[(y % 32) // 8][(x % 64) // 8] * 256 + column * 4


def framebuffer(vram: bytes, width: int, height: int, fbw: int = 10) -> bytes:
    """RGB linear."""
    out = bytearray()
    for y in range(height):
        for x in range(width):
            start = address(x, y, fbw)
            out += vram[start:start + 3]
    return bytes(out)


def read_port(path: Path) -> tuple[int, int, bytes]:
    data = path.read_bytes()
    if data[:4] != b"GFD1":
        raise ValueError(f"{path}: formato desconhecido")
    width, height, vram = struct.unpack_from("<3I", data, 60)
    if len(data) != 72 + width * height * 4 + vram:
        raise ValueError(f"{path}: truncado")
    rgba = data[72:72 + width * height * 4]
    return width, height, b"".join(rgba[i:i + 3] for i in range(0, len(rgba), 4))


def read_reference(path: Path, width: int, height: int) -> bytes:
    with zipfile.ZipFile(path) as state:
        gs = state.read("GS.bin")
    if len(gs) != STATE_BYTES:
        raise ValueError(f"GS.bin com {len(gs)} bytes: layout de outra versao do PCSX2")
    return framebuffer(gs[STATE_VRAM:STATE_VRAM + VRAM_BYTES], width, height)


def metrics(port: bytes, reference: bytes, width: int) -> dict:
    """Contagens por pixel. `page_edge` separa as colunas x % 64 == 63 (riscos do U7)."""
    pixels = len(reference) // 3
    different = above8 = edge = total = 0
    for index in range(pixels):
        a, b = port[index * 3:index * 3 + 3], reference[index * 3:index * 3 + 3]
        if a == b:
            continue
        deltas = [abs(p - r) for p, r in zip(a, b)]
        different += 1
        above8 += max(deltas) > 8
        edge += index % width % 64 == 63
        total += sum(deltas)
    return {"pixels": pixels, "different": different, "different_above_8": above8,
            "different_page_edge": edge, "mean_abs_error": round(total / (pixels * 3), 4)}


def write_png(path: Path, width: int, height: int, rgb: bytes) -> None:
    rows = b"".join(b"\0" + rgb[y * width * 3:(y + 1) * width * 3] for y in range(height))

    def chunk(kind: bytes, body: bytes) -> bytes:
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))

    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def capture_reference(source: Path, seconds: float) -> Path:
    """Roda o jogo no PCSX2 e pede um savestate depois de `seconds`."""
    sys.path.insert(0, str(ROOT / "tests/differential"))
    import pcsx2_oracle

    local = pcsx2_oracle.prepare(ROOT)
    ini = local / "inis/PCSX2.ini"
    text = ini.read_text(encoding="utf-8")
    # Aqui so' interessa a imagem: recompiladores ligados, GS em software, sem audio, estado sem compressao.
    for unit in ("EE", "IOP", "VU0", "VU1"):
        text = text.replace(f"Enable{unit} = false", f"Enable{unit} = true")
    text = text.replace("Renderer = 11", "Renderer = 13")
    text = text.replace("[EmuCore]\n", "[EmuCore]\nSavestateCompressionType = 0\n")
    ini.write_text(text + "\n[SPU2/Output]\nBackend = Null\nOutputModule = nullout\n", encoding="utf-8")
    states = local / "sstates"
    for old in states.glob("SLES-53020*.p2s*"):
        old.unlink()
    with socket.socket() as probe:
        if probe.connect_ex(("127.0.0.1", pcsx2_oracle.PINE_PORT)) == 0:
            raise RuntimeError("ja existe um servidor PINE na porta: feche o outro PCSX2")
    emulator = subprocess.Popen([str(local / "pcsx2-qt.exe"), "-batch", "-fastboot", "--", str(source)], cwd=local)
    try:
        time.sleep(seconds)
        with socket.create_connection(("127.0.0.1", pcsx2_oracle.PINE_PORT), timeout=10) as sock:
            sock.sendall(struct.pack("<IBB", 6, PINE_SAVE_STATE, 1))
            sock.recv(64)
        time.sleep(5)
    finally:
        emulator.kill()
        emulator.wait()
    found = list(states.glob("SLES-53020*.p2s"))
    if len(found) != 1:
        raise RuntimeError(f"esperava um savestate, achei {len(found)}")
    return found[0]


def run(source: Path, manifest: dict, seconds: float, log_path: Path) -> int:
    """0 igual, 1 divergiu, 2 SKIP (sem PCSX2/BIOS)."""
    if not (os.environ.get("GHOST_PCSX2") and os.environ.get("GHOST_BIOS")):
        print("SKIP: defina GHOST_PCSX2 e GHOST_BIOS")
        return 2
    folder = ROOT / "work/frame"
    folder.mkdir(parents=True, exist_ok=True)
    dump = folder / "port.gfd"
    dump.unlink(missing_ok=True)
    os.environ["GHOST_FRAME_DUMP"] = str(dump)
    try:
        run_game.run(ROOT, source, manifest, seconds, log_path)
    finally:
        del os.environ["GHOST_FRAME_DUMP"]
    if not dump.is_file():
        raise RuntimeError("o port nao gravou quadro: aumente --seconds ou recompile")
    width, height, port = read_port(dump)
    reference = read_reference(capture_reference(source, seconds), width, height)
    write_png(folder / "port.png", width, height, port)
    write_png(folder / "reference.png", width, height, reference)
    write_png(folder / "difference.png", width, height,
              bytes(min(255, abs(p - r) * 8) for p, r in zip(port, reference)))
    report = {"width": width, "height": height, **metrics(port, reference, width)}
    (ROOT / "logs/frame.json").write_text(json.dumps(report, indent=1), encoding="utf-8")
    print(json.dumps(report))
    return 1 if report["different"] else 0
