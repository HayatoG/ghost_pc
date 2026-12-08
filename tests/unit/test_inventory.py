import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import inventory  # noqa: E402


class CoverageTest(unittest.TestCase):
    def test_gaps_are_split_into_nop_and_code(self):
        # 4 palavras: coberta, nop fora, codigo fora, coberta (faixa que passa do fim e' cortada)
        text = b"\x01\0\0\0" + b"\0\0\0\0" + b"\x02\0\0\0" + b"\x03\0\0\0"
        report = inventory.coverage([(0x100, 0x104), (0x10C, 0x200)], 0x100, text)
        self.assertEqual(report["covered_bytes"], 8)
        self.assertEqual(report["uncovered_nop_bytes"], 4)
        self.assertEqual(report["uncovered_nonzero_bytes"], 4)
        self.assertEqual(report["first_uncovered"], ["0x00000108"])


if __name__ == "__main__":
    unittest.main()
