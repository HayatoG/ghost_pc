"""Le o dump original (ISO9660) no lugar, sem extrair, e confere cada arquivo do manifesto."""
from __future__ import annotations

import hashlib
import struct
from pathlib import Path
from typing import BinaryIO, Iterator

SECTOR = 2048
CHUNK = 1 << 20


def _records(iso: BinaryIO, lba: int, size: int) -> Iterator[tuple[str, int, int, bool]]:
    iso.seek(lba * SECTOR)
    data = iso.read(size)
    pos = 0
    while pos < len(data):
        length = data[pos]
        if length == 0:  # registros nao cruzam setores: pula para o proximo
            pos = (pos // SECTOR + 1) * SECTOR
            continue
        extent = struct.unpack_from("<I", data, pos + 2)[0]
        bytes_ = struct.unpack_from("<I", data, pos + 10)[0]
        is_dir = bool(data[pos + 25] & 2)
        name = data[pos + 33:pos + 33 + data[pos + 32]]
        if name not in (b"\0", b"\1"):
            yield name.decode("ascii").split(";")[0], extent, bytes_, is_dir
        pos += length


def index(iso: BinaryIO) -> dict[str, tuple[int, int]]:
    """caminho -> (lba, tamanho) de todos os arquivos."""
    iso.seek(16 * SECTOR)
    volume = iso.read(SECTOR)
    if volume[0:6] != b"\x01CD001":
        raise ValueError("nao e' um ISO9660")
    root_lba, root_size = struct.unpack_from("<I4xI", volume, 156 + 2)
    files: dict[str, tuple[int, int]] = {}
    pending = [("", root_lba, root_size)]
    while pending:
        prefix, lba, size = pending.pop()
        for name, extent, bytes_, is_dir in _records(iso, lba, size):
            if is_dir:
                pending.append((f"{prefix}{name}/", extent, bytes_))
            else:
                files[prefix + name] = (extent, bytes_)
    return files


def chunks(iso: BinaryIO, lba: int, size: int) -> Iterator[bytes]:
    iso.seek(lba * SECTOR)
    while size:
        block = iso.read(min(size, CHUNK))
        if not block:
            raise ValueError("ISO truncada")
        size -= len(block)
        yield block


def verify(source: Path, manifest: dict) -> list[str]:
    errors = []
    with source.open("rb") as iso:
        files = index(iso)
        for entry in manifest["files"]:
            name = entry["name"]
            if name not in files:
                errors.append(f"falta {name}")
                continue
            lba, size = files[name]
            if size != entry["size"]:
                errors.append(f"{name}: tamanho {size}, esperado {entry['size']}")
                continue
            digest = hashlib.sha256()
            for block in chunks(iso, lba, size):
                digest.update(block)
            if digest.hexdigest() != entry["sha256"]:
                errors.append(f"{name}: sha256 desconhecido {digest.hexdigest()}")
    return errors
