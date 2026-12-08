"""Q7: captura so' a janela do processo do port (PrintWindow) num PNG. Nunca captura a area de trabalho.

O PNG pode conter arte do jogo: fica em logs/, que nao e' versionado.
"""
from __future__ import annotations

import ctypes
import struct
import time
import zlib
from ctypes import wintypes
from pathlib import Path

PW_CLIENTONLY, PW_RENDERFULLCONTENT = 1, 2


def png(width: int, height: int, bgra: bytes) -> bytes:
    """PNG RGB a partir de linhas BGRA de cima para baixo."""
    rows = bytearray()
    for y in range(height):
        line = bgra[y * width * 4:(y + 1) * width * 4]
        rgb = bytearray(width * 3)
        rgb[0::3], rgb[1::3], rgb[2::3] = line[2::4], line[1::4], line[0::4]
        rows += bytes(1) + rgb

    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(bytes(rows))) + chunk(b"IEND", b"")


def lit_fraction(bgra: bytes) -> float:
    """Fracao de pixels que nao sao pretos."""
    pixels = len(bgra) // 4
    if not pixels:
        return 0.0
    return sum(1 for b, g, r in zip(bgra[0::4], bgra[1::4], bgra[2::4]) if b or g or r) / pixels


def find_window(pid: int) -> int:
    user32 = ctypes.windll.user32
    found: list[int] = []

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def visit(hwnd, _):
        owner = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and user32.IsWindowVisible(hwnd):
            rect = wintypes.RECT()
            user32.GetClientRect(hwnd, ctypes.byref(rect))
            if rect.right >= 320 and rect.bottom >= 200:  # ignora a janela de console
                found.append(hwnd)
        return True

    user32.EnumWindows(visit, 0)
    return found[0] if found else 0


def hide_debug_panel(pid: int) -> None:
    """Envia F1 so' para a janela do port (o painel de depuracao do runtime comeca visivel)."""
    hwnd = find_window(pid)
    if not hwnd:
        return
    post = ctypes.windll.user32.PostMessageW
    post.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
    down = 1 | (0x3B << 16)  # repeticao 1, scancode de F1
    post(hwnd, 0x0100, 0x70, down)  # WM_KEYDOWN VK_F1
    time.sleep(0.3)
    post(hwnd, 0x0101, 0x70, down | 0xC0000000)  # WM_KEYUP
    time.sleep(0.5)


def capture(pid: int, target: Path) -> dict:
    user32, gdi32 = ctypes.windll.user32, ctypes.windll.gdi32
    for dll, name, result in ((user32, "GetDC", wintypes.HDC), (gdi32, "CreateCompatibleDC", wintypes.HDC),
                              (gdi32, "CreateCompatibleBitmap", wintypes.HBITMAP),
                              (gdi32, "SelectObject", wintypes.HGDIOBJ)):
        getattr(dll, name).restype = result
    user32.GetDC.argtypes = [wintypes.HWND]
    user32.ReleaseDC.argtypes = [wintypes.HWND, wintypes.HDC]
    user32.PrintWindow.argtypes = [wintypes.HWND, wintypes.HDC, wintypes.UINT]
    gdi32.CreateCompatibleDC.argtypes = [wintypes.HDC]
    gdi32.CreateCompatibleBitmap.argtypes = [wintypes.HDC, ctypes.c_int, ctypes.c_int]
    gdi32.SelectObject.argtypes = [wintypes.HDC, wintypes.HGDIOBJ]
    gdi32.GetDIBits.argtypes = [wintypes.HDC, wintypes.HBITMAP, wintypes.UINT, wintypes.UINT,
                                ctypes.c_void_p, ctypes.c_void_p, wintypes.UINT]
    gdi32.DeleteObject.argtypes = [wintypes.HGDIOBJ]
    gdi32.DeleteDC.argtypes = [wintypes.HDC]

    hwnd = find_window(pid)
    if not hwnd:
        return {"captured": False, "reason": "janela nao encontrada"}
    rect = wintypes.RECT()
    user32.GetClientRect(hwnd, ctypes.byref(rect))
    width, height = rect.right, rect.bottom
    screen = user32.GetDC(None)
    memory = gdi32.CreateCompatibleDC(screen)
    bitmap = gdi32.CreateCompatibleBitmap(screen, width, height)
    previous = gdi32.SelectObject(memory, bitmap)
    try:
        if not user32.PrintWindow(hwnd, memory, PW_CLIENTONLY | PW_RENDERFULLCONTENT):
            return {"captured": False, "reason": "PrintWindow falhou"}
        gdi32.SelectObject(memory, previous)
        # BITMAPINFOHEADER; altura negativa = linhas de cima para baixo.
        info = ctypes.create_string_buffer(struct.pack("<IiiHHIIiiII", 40, width, -height, 1, 32, 0, 0, 0, 0, 0, 0))
        pixels = ctypes.create_string_buffer(width * height * 4)
        if gdi32.GetDIBits(memory, bitmap, 0, height, pixels, info, 0) != height:
            return {"captured": False, "reason": "GetDIBits falhou"}
        data = pixels.raw
        target.write_bytes(png(width, height, data))
        return {"captured": True, "width": width, "height": height, "lit": round(lit_fraction(data), 4)}
    finally:
        gdi32.DeleteObject(bitmap)
        gdi32.DeleteDC(memory)
        user32.ReleaseDC(None, screen)
