"""Q8: reexecuta no PCSX2 (interpretador, caixa-preta) o codigo ORIGINAL das funcoes capturadas no port
(src/verify/ghost_verify.h), a partir do mesmo estado de entrada, e compara registradores e memoria.

Um programa nosso (harness) espera ordens pela memoria, carrega o estado, salta para a funcao e grava o
estado de saida. O retorno e' desviado por um J posto no endereco de volta, para que $ra seja o do jogo.
NAO COBERTO: funcoes descartadas na captura (syscall, HLE, hardware, VU0 micro, interrompidas), memoria
abaixo de 0x00100000 (kernel), $k0/$k1, ordem entre threads.
"""
from __future__ import annotations

import json
import os
import re
import socket
import struct
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests/differential"))
sys.path.insert(0, str(ROOT / "tools"))
import pcsx2_oracle  # noqa: E402
import run_game  # noqa: E402

PAGE, RAM_SIZE, RAM_PAGES, SPR_PAGES = 4096, 0x02000000, 0x02000000 // 4096, 4
SPR_ADDRESS, LOW = 0x70000000, 0x00100000
STATE_BYTES = 1312
EIE_OFFSET = 1232  # posicao do vi0 (sempre zero): bit EIE do Status na captura
HARNESS, STUB, MAILBOX = 0x000C0000, 0x000C0800, 0x000D0000
GO, DONE, STATE_IN, STATE_OUT = MAILBOX, MAILBOX + 8, MAILBOX + 0x1000, MAILBOX + 0x2000
AT, K0, K1 = 1, 26, 27
DI, EI, SYNC_P, NOP = 0x42000039, 0x42000038, 0x0000040F, 0


# --- leitura das capturas -------------------------------------------------------------------------------
def read_sample(path: Path) -> dict:
    data = path.read_bytes()
    if data[:4] != b"GVF1":
        raise ValueError(f"{path}: formato desconhecido")
    target, back = struct.unpack_from("<2I", data, 4)
    entry, leave = data[12:12 + STATE_BYTES], data[12 + STATE_BYTES:12 + 2 * STATE_BYTES]
    offset = 12 + 2 * STATE_BYTES
    n_in, n_out = struct.unpack_from("<2I", data, offset)
    offset += 8
    pages = []
    for _ in range(n_in + n_out):
        index = struct.unpack_from("<I", data, offset)[0]
        pages.append((index, data[offset + 4:offset + 4 + PAGE]))
        offset += 4 + PAGE
    if offset != len(data):
        raise ValueError(f"{path}: tamanho inesperado")
    return {"target": target, "back": back, "entry": entry, "exit": leave, "in": pages[:n_in], "out": pages[n_in:]}


# --- captura --------------------------------------------------------------------------------------------
def stub_addresses(config: str) -> list[int]:
    """Enderecos ligados a HLE no gen.toml: chamar um deles descarta a amostra."""
    block = re.search(r"(?ms)^stubs\s*=\s*\[(.*?)\]", config)
    return sorted({int(a, 16) for a in re.findall(r"@0x([0-9A-Fa-f]+)", block.group(1))}) if block else []


def capture(source: Path, manifest: dict, samples: int, seconds: float, log_path: Path, start: int = 0) -> dict:
    """Roda o port gravando ate' `samples` funcoes distintas, a partir do tick `start`, em work/verify/capture."""
    folder = ROOT / "work/verify/capture"
    folder.mkdir(parents=True, exist_ok=True)
    for old in [*folder.glob("*.gvf"), *folder.glob("discarded.txt")]:
        old.unlink()
    addresses = stub_addresses((ROOT / "work/recomp/gen.toml").read_text(encoding="utf-8"))
    if not addresses:
        raise RuntimeError("gen.toml sem stubs: rode `make.py gen`")
    forbid = ROOT / "work/verify/forbid.txt"
    forbid.write_text("".join(f"{a:x}" + chr(10) for a in addresses), encoding="ascii")
    os.environ.update(GHOST_VERIFY_DIR=folder.as_posix(), GHOST_VERIFY_N=str(samples),
                      GHOST_VERIFY_FORBID=forbid.as_posix(), GHOST_VERIFY_FROM=str(start))
    try:
        report = run_game.run(ROOT, source, manifest, seconds, log_path)
    finally:
        for name in ("GHOST_VERIFY_DIR", "GHOST_VERIFY_N", "GHOST_VERIFY_FORBID", "GHOST_VERIFY_FROM"):
            del os.environ[name]
    discarded = folder / "discarded.txt"
    return {"captured": len(list(folder.glob("*.gvf"))),
            "discarded": discarded.read_text(encoding="utf-8").splitlines() if discarded.is_file() else [],
            "missing_function_lines": report["missing_function_lines"]}


# --- harness --------------------------------------------------------------------------------------------
def _i(op: int, base: int, rt: int, offset: int) -> int:
    return (op << 26) | (base << 21) | (rt << 16) | (offset & 0xFFFF)


def _cop2(kind: int, rt: int, rd: int) -> int:  # 2 = CFC2, 6 = CTC2
    return (0x12 << 26) | (kind << 21) | (rt << 16) | (rd << 11)


def _jump(address: int) -> int:
    return (0x02 << 26) | ((address >> 2) & 0x3FFFFFF)


def _fpu(funct: int, ft: int, fs: int, fd: int) -> int:
    return 0x46000000 | (ft << 16) | (fs << 11) | (fd << 6) | funct


def loader() -> list[int]:
    """Espera GO != DONE, carrega STATE_IN e salta (o J final e' remendado a cada amostra)."""
    base = STATE_IN - MAILBOX  # $at aponta para MAILBOX
    high = MAILBOX >> 16
    lw, lq, lwc1, lqc2, ld = 0x23, 0x1E, 0x31, 0x36, 0x37
    code = [_i(0x0F, 0, K0, high), _i(lw, K0, K1, 0), _i(lw, K0, AT, 8), _i(0x04, K1, AT, -4), NOP,
            DI, SYNC_P, _i(0x0F, 0, AT, high)]
    nop_vu = pcsx2_oracle.vu_special(0x2F, 0, 0, 0)
    code += [_i(lqc2, AT, 1, base + 1024),
             pcsx2_oracle.vu_upper(0x13, 0xF, 0, 0, 5),        # vmaxw vf5, vf0, vf0w -> (1,1,1,1)
             pcsx2_oracle.vu_special(0x2A, 0xF, 5, 1), nop_vu, nop_vu, nop_vu]   # vmula ACC = vf1 * vf5
    for index in range(1, 16):
        code += [_i(lw, AT, K0, base + 1232 + index * 4), _cop2(6, K0, index)]
    for offset, register in ((1224, 16), (1228, 18), (1216, 21), (1212, 22), (1296, 20)):
        code += [_i(lw, AT, K0, base + offset), _cop2(6, K0, register)]
    code += [_i(lqc2, AT, n, base + 512 + n * 16) for n in range(1, 32)]
    code += [_i(lwc1, AT, 0, base + 1208), _i(0x0F, 0, K0, 0x3F80), 0x44800000 | (K0 << 16) | (1 << 11),
             NOP, _fpu(0x1A, 1, 0, 0), NOP,                    # mula.s ACC = f0 * 1.0
             _i(lw, AT, K0, base + 1204), 0x44C00000 | (K0 << 16) | (31 << 11)]
    code += [_i(lwc1, AT, n, base + 1040 + n * 4) for n in range(32)]
    for offset, word in ((1168, 0x11), (1176, 0x13), (1184, 0x70000011), (1192, 0x70000013)):
        code += [_i(ld, AT, K0, base + offset), word | (K0 << 21)]
    code += [_i(lw, AT, K0, base + 1200), (K0 << 21) | 0x29]   # mtsa
    code += [_i(lq, AT, n, base + n * 16) for n in range(2, 32)]
    code += [_i(lq, AT, AT, base + 16)]
    return code


def saver() -> list[int]:
    """Grava STATE_OUT, avisa em DONE e volta a esperar. $k0/$k1 nao sao preservados."""
    base = STATE_OUT - MAILBOX  # $k0 aponta para MAILBOX
    sw, sq, swc1, sqc2, sd = 0x2B, 0x1F, 0x39, 0x3E, 0x3F
    code = [DI, SYNC_P, _i(0x0F, 0, K0, MAILBOX >> 16)]
    code += [_i(sq, K0, n, base + n * 16) for n in range(32) if n not in (K0, K1)]
    for offset, word in ((1168, 0x10), (1176, 0x12), (1184, 0x70000010), (1192, 0x70000012)):
        code += [word | (AT << 11), _i(sd, K0, AT, base + offset)]
    code += [(AT << 11) | 0x28, _i(sw, K0, AT, base + 1200), 0x44400000 | (AT << 16) | (31 << 11), NOP,
             _i(sw, K0, AT, base + 1204)]
    code += [_i(swc1, K0, n, base + 1040 + n * 4) for n in range(32)]
    code += [0x44800000, NOP, _fpu(0x1C, 0, 0, 1), NOP, _i(swc1, K0, 1, base + 1208)]  # madd.s f1 = ACC + 0*0
    code += [_i(sqc2, K0, n, base + 512 + n * 16) for n in range(32)]
    for offset, register in ((1212, 22), (1216, 21), (1220, 17), (1224, 16), (1228, 18), (1296, 20)):
        code += [_cop2(2, AT, register), NOP, _i(sw, K0, AT, base + offset)]
    for index in range(16):
        code += [_cop2(2, AT, index), NOP, _i(sw, K0, AT, base + 1232 + index * 4)]
    nop_vu = pcsx2_oracle.vu_special(0x2F, 0, 0, 0)
    code += [pcsx2_oracle.vu_upper(0x2C, 0xF, 0, 0, 2),        # vsub vf2 = 0
             nop_vu, nop_vu, nop_vu,
             pcsx2_oracle.vu_upper(0x29, 0xF, 2, 2, 1),        # vmadd vf1 = ACC + 0*0
             nop_vu, nop_vu, nop_vu, _i(sqc2, K0, 1, base + 1024)]
    code += [_i(0x23, K0, K1, 0), _i(sw, K0, K1, 8), SYNC_P, EI, _jump(HARNESS), NOP]
    return code


# --- PINE -----------------------------------------------------------------------------------------------
class Pine:
    BATCH = 4000

    def __init__(self, sock: socket.socket):
        self.sock = sock

    def _exchange(self, body: bytes) -> bytes:
        self.sock.sendall(struct.pack("<I", len(body) + 4) + body)
        size = struct.unpack("<I", pcsx2_oracle._recv(self.sock, 4))[0]
        reply = pcsx2_oracle._recv(self.sock, size - 4)
        if reply[0] != 0:
            raise ConnectionError(f"PINE respondeu erro {reply[0]}")
        return reply[1:]

    def write(self, address: int, data: bytes) -> None:
        """Grava data (multiplo de 8 bytes)."""
        for start in range(0, len(data), self.BATCH * 8):
            block = data[start:start + self.BATCH * 8]
            self._exchange(b"".join(struct.pack("<BI", 7, address + start + o) + block[o:o + 8]
                                    for o in range(0, len(block), 8)))

    def read(self, address: int, size: int, cache: dict = {}) -> bytes:
        out = bytearray()
        for start in range(0, size, self.BATCH * 8):
            first, count = address + start, min(self.BATCH, (size - start) // 8)
            if (first, count) not in cache:
                cache[(first, count)] = b"".join(struct.pack("<BI", 3, first + o * 8) for o in range(count))
            out += self._exchange(cache[(first, count)])
        return bytes(out)


def page_address(index: int) -> int:
    return index * PAGE if index < RAM_PAGES else SPR_ADDRESS + (index - RAM_PAGES) * PAGE


def read_memory(pine: Pine) -> bytearray:
    """Imagem no formato das capturas: RAM (zeros abaixo de LOW) + scratchpad."""
    return bytearray(LOW) + pine.read(LOW, RAM_SIZE - LOW) + pine.read(SPR_ADDRESS, SPR_PAGES * PAGE)


def sync_memory(pine: Pine, current: bytearray, wanted: bytearray) -> None:
    now, new = memoryview(current), memoryview(wanted)
    for index in range(LOW // PAGE, RAM_PAGES + SPR_PAGES):
        start = index * PAGE
        if now[start:start + PAGE] == new[start:start + PAGE]:
            continue
        changed = [o for o in range(0, PAGE, 8) if now[start + o:start + o + 8] != new[start + o:start + o + 8]]
        for first in range(0, len(changed), Pine.BATCH):
            pine._exchange(b"".join(struct.pack("<BI", 7, page_address(index) + o) + bytes(new[start + o:start + o + 8])
                                    for o in changed[first:first + Pine.BATCH]))
    current[:] = wanted


# --- comparacao -----------------------------------------------------------------------------------------
def compare_state(entry: bytes, port: bytes, oracle: bytes) -> list[str]:
    differences = []

    def check(name: str, offset: int, size: int, mask: int | None = None) -> None:
        mine = int.from_bytes(port[offset:offset + size], "little")
        theirs = int.from_bytes(oracle[offset:offset + size], "little")
        if mask is not None:
            mine, theirs = mine & mask, theirs & mask
        if mine != theirs:
            differences.append(f"{name}: port {mine:0{size * 2}x} pcsx2 {theirs:0{size * 2}x}")

    for n in range(1, 32):
        if n not in (K0, K1):
            check(f"r{n}", n * 16, 16)
    for name, offset, size in (("hi", 1168, 8), ("lo", 1176, 8), ("hi1", 1184, 8), ("lo1", 1192, 8),
                               ("sa", 1200, 4), ("f_acc", 1208, 4), ("q", 1212, 4), ("clip", 1228, 4),
                               ("vu_acc", 1024, 16)):
        check(name, offset, size)
    check("R", 1296, 4, 0x7FFFFF)
    check("fcr31.c", 1204, 4, 0x00800000)
    for n in range(32):
        check(f"f{n}", 1040 + n * 4, 4)
    for n in range(1, 32):
        check(f"vf{n}", 512 + n * 16, 16)
    for n in range(1, 16):
        check(f"vi{n}", 1232 + n * 4, 2)
    # MAC nao pode ser escrita no PCSX2: so' se compara quando a funcao a alterou no port.
    for name, offset, mask in (("mac", 1220, 0xFFFF), ("status", 1224, 0x3CF)):
        if port[offset:offset + 4] != entry[offset:offset + 4]:
            check(name, offset, 4, mask)
    return differences


def compare_memory(port: bytearray, oracle: bytearray) -> list[str]:
    differences, count = [], 0
    mine, theirs = memoryview(port), memoryview(oracle)
    for index in range(LOW // PAGE, RAM_PAGES + SPR_PAGES):
        start = index * PAGE
        if mine[start:start + PAGE] == theirs[start:start + PAGE]:
            continue
        for o in range(0, PAGE, 4):
            if mine[start + o:start + o + 4] != theirs[start + o:start + o + 4]:
                count += 1
                if len(differences) < 8:
                    differences.append(f"mem {page_address(index) + o:08x}: port {bytes(mine[start + o:start + o + 4]).hex()}"
                                       f" pcsx2 {bytes(theirs[start + o:start + o + 4]).hex()}")
    if count > len(differences):
        differences.append(f"... {count} palavras diferentes")
    return differences


# --- execucao -------------------------------------------------------------------------------------------
def start_emulator() -> subprocess.Popen:
    local = pcsx2_oracle.prepare(ROOT)
    code, stub = loader(), saver()
    if len(code) * 4 + 8 > STUB - HARNESS:
        raise RuntimeError("harness maior que o espaco reservado")
    image = ROOT / "work/verify/harness.elf"
    code += [NOP, NOP]  # J remendado + delay slot (EI)
    image.write_bytes(pcsx2_oracle.elf([
        (HARNESS, struct.pack(f"<{len(code)}I", *code)),
        (STUB, struct.pack(f"<{len(stub)}I", *stub)),
        (MAILBOX, bytes(16))]))
    with socket.socket() as probe:
        if probe.connect_ex(("127.0.0.1", pcsx2_oracle.PINE_PORT)) == 0:
            raise RuntimeError("ja existe um servidor PINE na porta: feche o outro PCSX2")
    return subprocess.Popen([str(local / "pcsx2-qt.exe"), "-batch", "-nogui", "-elf", str(image)], cwd=local)


def connect(timeout: float = 60) -> Pine:
    """Conecta e espera o harness estar carregado."""
    expected = struct.pack("<2I", *loader()[:2])
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            sock = socket.create_connection(("127.0.0.1", pcsx2_oracle.PINE_PORT), timeout=60)
            pine = Pine(sock)
            while time.monotonic() < deadline:
                if pine.read(HARNESS, 8) == expected:
                    time.sleep(2)
                    return pine
                time.sleep(0.5)
        except OSError:
            time.sleep(1)
    raise TimeoutError("o harness nao carregou no PCSX2")


def replay(pine: Pine, sample: dict, sequence: int, current: bytearray, wanted: bytearray) -> tuple[bytes, bool]:
    """Roda a funcao; devolve o estado de saida e se ela voltou. current fica com a memoria do PCSX2."""
    sync_memory(pine, current, wanted)
    back = sample["back"] & 0x1FFFFFFF
    pine_site = back & ~7
    original = bytes(current[pine_site:pine_site + 16])
    patched = bytearray(original)
    struct.pack_into("<2I", patched, back - pine_site, _jump(STUB), NOP)
    pine.write(pine_site, bytes(patched))
    jump_at = HARNESS + len(loader()) * 4
    site = jump_at & ~7
    words = bytearray(pine.read(site, 16))
    # delay slot: EI ou DI conforme o bit EIE capturado, que as rotinas do jogo leem
    eie = struct.unpack_from("<I", sample["entry"], EIE_OFFSET)[0] & 0x10000
    struct.pack_into("<2I", words, jump_at - site, _jump(sample["target"]), EI if eie else DI)
    pine.write(site, bytes(words))
    pine.write(STATE_IN, sample["entry"])
    pine.write(STATE_OUT, bytes(STATE_BYTES))
    pine.write(GO, struct.pack("<2I", sequence, 0))
    deadline = time.monotonic() + 20
    returned = False
    while time.monotonic() < deadline and not returned:
        returned = struct.unpack("<I", pine.read(DONE, 8)[:4])[0] == sequence
    output = pine.read(STATE_OUT, STATE_BYTES)
    current[:] = read_memory(pine)
    current[pine_site:pine_site + 16] = original
    pine.write(pine_site, original)
    return output, returned


MAX_STUCK = 40  # funcoes que nao voltam antes de desistir


def verify(folder: Path) -> dict:
    files = sorted(folder.glob("*.gvf"))
    if not files:
        raise RuntimeError(f"nenhuma captura em {folder}")
    port_entry = bytearray(RAM_SIZE + SPR_PAGES * PAGE)
    emulator = start_emulator()
    results = []
    stuck = 0
    try:
        pine = connect()
        current = read_memory(pine)
        for number, path in enumerate(files, 1):
            sample = read_sample(path)
            for index, data in sample["in"]:
                port_entry[index * PAGE:(index + 1) * PAGE] = data
            port_exit = bytearray(port_entry)
            for index, data in sample["out"]:
                port_exit[index * PAGE:(index + 1) * PAGE] = data
            port_entry[:LOW], port_exit[:LOW] = bytes(LOW), bytes(LOW)
            output, returned = replay(pine, sample, number, current, port_entry)
            differences = compare_state(sample["entry"], sample["exit"], output) + compare_memory(port_exit, current) \
                if returned else ["a funcao nao voltou no PCSX2 em 20 s"]
            results.append({"sample": path.name, "function": f"{sample['target']:08x}",
                            "return": f"{sample['back']:08x}", "differences": differences})
            print(f"{number}/{len(files)} {sample['target']:08x} {'ok' if not differences else differences[0]}", flush=True)
            if not returned:
                # O harness ficou preso: um PCSX2 novo para as seguintes.
                stuck += 1
                if stuck > MAX_STUCK:
                    break
                emulator.kill()
                emulator.wait()
                time.sleep(3)
                emulator = start_emulator()
                pine = connect()
                current = read_memory(pine)
    finally:
        emulator.kill()
        emulator.wait()
    divergent = sum(1 for r in results if r["differences"])
    return {"oracle": "PCSX2 interpretador", "captured": len(files), "replayed": len(results),
            "divergent": divergent, "samples": results}


def main() -> int:
    if not pcsx2_oracle.available():
        print("SKIP: defina GHOST_PCSX2 e GHOST_BIOS")
        return 2
    report = verify(ROOT / "work/verify/capture")
    (ROOT / "logs/verify_functions.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"capturadas={report['captured']} reexecutadas={report['replayed']} divergentes={report['divergent']}")
    return 1 if report["divergent"] or report["replayed"] != report["captured"] else 0


if __name__ == "__main__":
    sys.exit(main())
