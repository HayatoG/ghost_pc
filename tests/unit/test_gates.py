import hashlib
import io
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import check_no_drift  # noqa: E402
import dump  # noqa: E402


def record(name: bytes, lba: int, size: int, flags: int = 0) -> bytes:
    """Registro de diretorio ISO9660 montado a mao pela especificacao (ECMA-119 9.1)."""
    length = 33 + len(name) + (1 - len(name) % 2)
    out = bytearray(length)
    out[0] = length
    struct.pack_into("<I", out, 2, lba)
    struct.pack_into("<I", out, 10, size)
    out[25] = flags
    out[32] = len(name)
    out[33:33 + len(name)] = name
    return bytes(out)


def tiny_iso(content: bytes) -> bytes:
    image = bytearray(20 * 2048)
    image[16 * 2048:16 * 2048 + 6] = b"\x01CD001"
    image[16 * 2048 + 156:16 * 2048 + 156 + 34] = record(b"\0", 18, 2048, 2)
    entry = record(b"A.DAT;1", 19, len(content))
    image[18 * 2048:18 * 2048 + len(entry)] = entry
    image[19 * 2048:19 * 2048 + len(content)] = content
    return bytes(image)


class GatesTest(unittest.TestCase):
    def test_iso_index_finds_file(self):
        self.assertEqual(dump.index(io.BytesIO(tiny_iso(b"abc"))), {"A.DAT": (19, 3)})

    def test_dump_rejects_unknown_content(self):
        with tempfile.TemporaryDirectory() as tmp:
            iso = Path(tmp) / "t"
            iso.write_bytes(tiny_iso(b"abd"))
            manifest = {"files": [{"name": "A.DAT", "size": 3, "sha256": hashlib.sha256(b"abc").hexdigest()}]}
            self.assertIn("sha256 desconhecido", dump.verify(iso, manifest)[0])

    def test_forbidden_paths(self):
        bad = ["a.iso", "SLES_530.20", "generated/x.cpp", "src/f_0x1bf940.cpp"]
        self.assertEqual(len(check_no_drift.forbidden_paths(bad)), len(bad))
        self.assertEqual(check_no_drift.forbidden_paths(["src/host/a.cpp", "docs/STATUS.md"]), [])

    def test_host_clock_in_sim_code_is_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "src/host").mkdir(parents=True)
            line = "auto t = std::chrono::steady_clock::now();\n"
            (root / "src/hook.cpp").write_text(line, encoding="utf-8")
            (root / "src/host/pace.cpp").write_text(line, encoding="utf-8")
            self.assertEqual(len(check_no_drift.determinism(root)), 1)


if __name__ == "__main__":
    unittest.main()
