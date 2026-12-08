import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import verify_functions as v


class VerifyTest(unittest.TestCase):
    def test_stubs_do_gen_toml(self):
        config = 'x = 1\nstubs = [\n  "scePadInit@0x002A1A78",\n  "sceCdRead@0x00100010",\n]\nskip = ["a@0x5"]\n'
        self.assertEqual(v.stub_addresses(config), [0x100010, 0x2A1A78])
        self.assertEqual(v.stub_addresses("stubs = []\n"), [])

    def test_leitura_de_amostra(self):
        state = bytes(v.STATE_BYTES)
        page = bytes([7]) * v.PAGE
        data = b"GVF1" + struct.pack("<2I", 0x100008, 0x100100) + state + state + struct.pack("<2I", 1, 0)
        data += struct.pack("<I", 3) + page
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "a.gvf"
            path.write_bytes(data)
            sample = v.read_sample(path)
            self.assertEqual((sample["target"], sample["back"], sample["in"], sample["out"]),
                             (0x100008, 0x100100, [(3, page)], []))
            path.write_bytes(data + b"x")
            self.assertRaises(ValueError, v.read_sample, path)

    def test_comparacao_acusa_registrador_e_memoria(self):
        port, oracle = bytearray(v.STATE_BYTES), bytearray(v.STATE_BYTES)
        oracle[3 * 16] = 1                      # r3
        oracle[26 * 16] = 1                     # k0 nao e' comparado
        oracle[1220] = 1                        # MAC nao alterada pela funcao: ignorada
        found = v.compare_state(bytes(v.STATE_BYTES), bytes(port), bytes(oracle))
        self.assertEqual([line.split(":")[0] for line in found], ["r3"])
        size = v.RAM_SIZE + v.SPR_PAGES * v.PAGE
        mine, theirs = bytearray(size), bytearray(size)
        theirs[v.LOW + 4] = 1
        theirs[v.RAM_SIZE] = 2                  # scratchpad
        theirs[0] = 3                           # kernel: fora
        found = v.compare_memory(mine, theirs)
        self.assertEqual([line.split()[1] for line in found], ["00100004:", "70000000:"])

    def test_harness_cabe_no_espaco(self):
        self.assertLess(len(v.loader()) * 4 + 8, v.STUB - v.HARNESS)
        self.assertLess(len(v.saver()) * 4, v.MAILBOX - v.STUB)


if __name__ == "__main__":
    unittest.main()
