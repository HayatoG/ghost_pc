"""Testes do gate: python -m unittest discover -s tests"""
import hashlib
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import check  # noqa: E402


class CheckTest(unittest.TestCase):
    def test_forbidden_paths_are_reported(self):
        bad = ["a.iso", "x/SLES_530.20", "work/y.cpp", "src/FUN_001bf940_0x1bf940.cpp",
               "include/ps2_recompiled_functions.h"]
        self.assertEqual(len(check.forbidden_paths(bad)), len(bad))

    def test_own_sources_are_allowed(self):
        good = ["patches/ps2xRuntime/src/lib/gs/gs_thread_backend.cpp", "docs/img/a.svg", "game.toml"]
        self.assertEqual(check.forbidden_paths(good), [])

    def test_dump_detects_wrong_content_and_missing_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "docs").mkdir()
            entry = {"name": "A", "size": 3, "sha256": hashlib.sha256(b"abc").hexdigest()}
            manifest = {"files": [entry, {**entry, "name": "B"}]}
            (root / "docs/binary-manifest.json").write_text(json.dumps(manifest), encoding="utf-8")
            (root / "A").write_bytes(b"abd")
            errors = check.check_dump(root, root)
            self.assertIn("sha256 desconhecido", errors[0])
            self.assertIn("falta B", errors[1])

    def test_differential_test_without_oracle_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "test_x.py"
            path.write_text("assert 1 == 1\n", encoding="utf-8")
            self.assertEqual(len(check.check_oracle([path])), 1)


if __name__ == "__main__":
    unittest.main()
