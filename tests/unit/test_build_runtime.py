import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import build_runtime  # noqa: E402


class BuildRuntimeTest(unittest.TestCase):
    def test_replace_exact_refuses_wrong_count(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "f"
            path.write_text("a a", encoding="utf-8")
            with self.assertRaises(ValueError):
                build_runtime.replace_exact(path, "a", "b")
            self.assertEqual(path.read_text(encoding="utf-8"), "a a")

    def test_float_flags_are_counted(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "c.json"
            path.write_text(json.dumps([{"command": "cl /fp:strict a"}, {"command": "cl /fp:fast b"}]), encoding="utf-8")
            self.assertEqual(build_runtime.float_flags(path), {"units": 2, "fp_fast": 1, "fp_strict": 1})


if __name__ == "__main__":
    unittest.main()
