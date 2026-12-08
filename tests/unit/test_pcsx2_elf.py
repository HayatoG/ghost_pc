import struct
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "differential"))
import pcsx2_oracle  # noqa: E402


class ElfTest(unittest.TestCase):
    def test_segments_are_page_aligned_in_file(self):
        parts = [(0x100000, b"abcd" * 5), (0x400000, b"xy" * 3000)]
        image = pcsx2_oracle.elf(parts)
        for index, (address, data) in enumerate(parts):
            _, offset, vaddr, _, size, _, _, align = struct.unpack_from("<8I", image, 52 + 32 * index)
            self.assertEqual((vaddr, size, offset % align, vaddr % align), (address, len(data), 0, 0))
            self.assertEqual(image[offset:offset + size], data)


if __name__ == "__main__":
    unittest.main()
