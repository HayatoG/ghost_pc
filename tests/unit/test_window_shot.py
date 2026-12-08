import struct
import sys
import unittest
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import window_shot


class PngTest(unittest.TestCase):
    def test_png_converte_bgra_em_rgb(self):
        data = window_shot.png(2, 1, bytes([1, 2, 3, 0, 0, 0, 0, 0]))
        self.assertEqual(data[:8], b"\x89PNG\r\n\x1a\n")
        self.assertEqual(struct.unpack(">II", data[16:24]), (2, 1))
        size = struct.unpack(">I", data[33:37])[0]
        self.assertEqual(zlib.decompress(data[41:41 + size]), bytes([0, 3, 2, 1, 0, 0, 0]))

    def test_fracao_acesa(self):
        self.assertEqual(window_shot.lit_fraction(bytes([0, 0, 0, 255, 0, 9, 0, 0])), 0.5)
        self.assertEqual(window_shot.lit_fraction(b""), 0.0)


if __name__ == "__main__":
    unittest.main()
