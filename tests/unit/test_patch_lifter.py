import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import patch_lifter  # noqa: E402

LOCK = json.loads((ROOT / "docs/lifter.lock.json").read_text(encoding="utf-8"))


@unittest.skipUnless((ROOT / LOCK["path"]).is_dir(), "lifter nao clonado")
class AnchorTest(unittest.TestCase):
    """As ancoras precisam existir exatamente uma vez no lifter fixado."""

    def test_anchors_match_pinned_sources(self):
        upstream = ROOT / LOCK["path"]
        generator = (upstream / "ps2xRecomp/src/lib/code_generator.cpp").read_text(encoding="utf-8")
        runtime = (upstream / "ps2xRuntime/src/lib/ps2_runtime.cpp").read_text(encoding="utf-8")
        macros = (upstream / "ps2xRuntime/include/ps2_runtime_macros.h").read_text(encoding="utf-8")
        memory = (upstream / "ps2xRuntime/src/lib/ps2_memory.cpp").read_text(encoding="utf-8")
        runtime = (upstream / "ps2xRuntime/src/lib/ps2_runtime.cpp").read_text(encoding="utf-8")
        pad = (upstream / "ps2xRuntime/src/lib/Kernel/Stubs/Pad.cpp").read_text(encoding="utf-8")
        for text, anchor in ((pad, patch_lifter.PAD_INCLUDE), (pad, patch_lifter.PAD_ANCHOR),
                             (pad, patch_lifter.PAD_TABLE_ANCHOR),
                             (generator, patch_lifter.HOOK_ANCHOR), (generator, patch_lifter.INCLUDE_ANCHOR),
                             (generator, patch_lifter.VU_ANCHOR),
                             (runtime, patch_lifter.GAME_THREAD), (runtime, patch_lifter.RUNTIME_INCLUDE),
                             (macros, patch_lifter.MACROS_END), (memory, patch_lifter.EMPTY_CHAIN_ANCHOR),
                             *((generator, anchor) for anchor in patch_lifter.VF0_ANCHORS),
                             *((runtime, anchor) for anchor, _ in patch_lifter.VERIFY_HOOKS),
                             (runtime, patch_lifter.VERIFY_DISPATCH), (runtime, patch_lifter.KICK_ANCHOR),
                             (generator, patch_lifter.SPECIAL_ANCHOR)):
            self.assertEqual(text.count(anchor), 1, anchor)


@unittest.skipUnless((ROOT / LOCK["path"]).is_dir(), "lifter nao clonado")
class HlePoolTest(unittest.TestCase):
    def test_pools_leave_the_game_memory(self):
        header = (ROOT / LOCK["path"] / "ps2xRuntime" / patch_lifter.HLE_POOL_HEADER).read_text(encoding="utf-8")
        for name, old, new in patch_lifter.HLE_POOLS:
            self.assertEqual(header.count(patch_lifter.pool_line(name, old)), 1, name)
            # 0x00100000 e' a base do ELF; 0x00011F80 e' a tabela de syscalls do HLE.
            self.assertTrue(0x20000 <= int(new, 16) and int(new, 16) + 0x10000 <= 0x100000, name)
        starts = sorted(int(new, 16) for _, _, new in patch_lifter.HLE_POOLS)
        self.assertTrue(all(b - a >= 0x10000 for a, b in zip(starts, starts[1:])))


class ReplaceTest(unittest.TestCase):
    def test_wrong_count_fails_without_writing(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "a.txt"
            path.write_text("x x", encoding="utf-8")
            with self.assertRaises(ValueError):
                patch_lifter.replace_exact(path, "x", "y")
            self.assertEqual(path.read_text(encoding="utf-8"), "x x")


if __name__ == "__main__":
    unittest.main()
