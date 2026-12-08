import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import compare_frame  # noqa: E402


class CompareFrameTest(unittest.TestCase):
    def test_page_addresses_are_a_permutation(self):
        words = {compare_frame.address(x, y, 10) for y in range(32) for x in range(64)}
        self.assertEqual(words, set(range(0, 8192, 4)))

    def test_metrics_count_pixels_and_page_edges(self):
        reference = bytes(128 * 3)
        port = bytearray(reference)
        port[63 * 3] = 30  # borda de pagina
        port[5 * 3 + 1] = 4
        report = compare_frame.metrics(bytes(port), reference, 128)
        self.assertEqual((report["different"], report["different_above_8"], report["different_page_edge"]), (2, 1, 1))


if __name__ == "__main__":
    unittest.main()
