import sys
import tomllib
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import sdk_stubs  # noqa: E402

ANALYZER = '''[general]
stubs = ["sceSifInitRpc@0x1000", "memcpy@0x1100", "sceVu0CopyMatrix@0x1200", "sceCdInit@0x1300",
         "sceCdSync@0x1400", "sceCdSync@0x1500", "sceMcInit@0x1600", "scePadInit@0x1700", "sceSifNope@0x1800"]
'''
CALLS = "X(sceSifInitRpc) X(memcpy) X(sceVu0CopyMatrix) X(sceCdInit) X(sceCdSync) X(sceMcInit) X(scePadInit)"
CONFIG = '[general]\nstubs = [\n  "FlushCache@0x1700",\n]\n'


class SdkStubsTest(unittest.TestCase):
    def test_keeps_only_unambiguous_boundary_functions(self):
        chosen = sdk_stubs.select(ANALYZER, sdk_stubs.runtime_calls(CALLS),
                                  {0x1000, 0x1100, 0x1200, 0x1300, 0x1400, 0x1500, 0x1700, 0x1800},
                                  sdk_stubs.taken_addresses(CONFIG))
        # fora: libc, VU0, nome repetido, endereco que nao inicia funcao, ja' ligado, nao implementado
        self.assertEqual(chosen, ["sceSifInitRpc@0x1000", "sceCdInit@0x1300"])

    def test_manual_entries_must_fit_the_inventory(self):
        name, address = sdk_stubs.MANUAL[0].split("@")
        self.assertEqual(sdk_stubs.manual({name}, {int(address, 16)}, set())[0], sdk_stubs.MANUAL[0])
        with self.assertRaises(ValueError):
            sdk_stubs.manual({name}, set(), set())

    def test_merge_adds_to_the_single_array(self):
        merged = tomllib.loads(sdk_stubs.merge(CONFIG, ["sceCdInit@0x1300"]))
        self.assertEqual(merged["general"]["stubs"], ["sceCdInit@0x1300", "FlushCache@0x1700"])
        with self.assertRaises(ValueError):
            sdk_stubs.merge("[general]\n", ["x@0x1"])


if __name__ == "__main__":
    unittest.main()
