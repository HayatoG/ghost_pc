import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import pad_script  # noqa: E402


class PadScriptTest(unittest.TestCase):
    def test_bits_follow_libpad_layout(self):
        # SELECT e' o bit 0, START o 3, CROSS o 14, SQUARE o 15.
        self.assertEqual(pad_script.parse("0 1 SELECT\n1 1 START\n2 1 CROSS\n3 1 SQUARE"),
                         [(0, 1, 0x0001), (1, 2, 0x0008), (2, 3, 0x4000), (3, 4, 0x8000)])

    def test_combination_and_comments(self):
        self.assertEqual(pad_script.parse("# x\n100 5 UP+CROSS # y\n\n"), [(100, 105, 0x4010)])

    def test_bad_lines_are_refused(self):
        for text in ("10 0 CROSS", "10 5 X", "10 5", "10 5 CROSS extra", "10 5 CROSS\n12 1 UP"):
            with self.assertRaises(ValueError, msg=text):
                pad_script.parse(text)


if __name__ == "__main__":
    unittest.main()
