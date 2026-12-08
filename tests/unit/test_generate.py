import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import generate  # noqa: E402


class SetKeyTest(unittest.TestCase):
    def test_replaces_only_exact_single_match(self):
        self.assertEqual(generate.set_key('output = "a"\nx = 1\n', "output", "b"), "output = 'b'\nx = 1\n")
        for bad in ("x = 1\n", 'output = "a"\noutput = "b"\n'):
            with self.assertRaises(ValueError):
                generate.set_key(bad, "output", "c")


if __name__ == "__main__":
    unittest.main()
